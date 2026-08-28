#include "application.h"
#include "audio/codecs/box_audio_codec.h"
#include "button.h"
#include "config.h"
#include "dht11_sensor.h"
#include "display/emote_display.h"
#include "display/lcd_display.h"
#include "esp32_camera.h"
#include "i2c_device.h"
#include "mcp_server.h"
#include "minyue_display.h"
#include "press_to_talk_mcp_tool.h"
#include "wifi_board.h"

#include <driver/i2c_master.h>
#include <driver/ledc.h>
#include <driver/spi_common.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_touch_ft5x06.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <esp_timer.h>
#include <lvgl.h>
#include <cmath>
#include <functional>
#include "esp_lcd_st7796.h"

#if CONFIG_MINYUE_FACE_GAZE
#include "esp_camera.h"
#include "human_face_detect_mnp01.hpp"
#include "human_face_detect_msr01.hpp"
#endif

#define TAG "gec-esp32s3-board"

class Pca9557 : public I2cDevice {
public:
    Pca9557(i2c_master_bus_handle_t i2c_bus, uint8_t addr) : I2cDevice(i2c_bus, addr) {
        WriteReg(0x01, 0x03);
        WriteReg(0x03, 0xf8);
    }

    void SetOutputState(uint8_t bit, uint8_t level) {
        uint8_t data = ReadReg(0x01);
        data = (data & ~(1 << bit)) | (level << bit);
        WriteReg(0x01, data);
    }
};

class CustomAudioCodec : public BoxAudioCodec {
private:
    Pca9557* pca9557_;

    // Module 3: RMS lip-sync. Thresholds per implementation plan (hysteresis
    // avoids mouth flickering around the boundary).
    static constexpr int kRmsSpeakOn = 1500;
    static constexpr int kRmsSpeakOff = 1200;
    bool lip_speaking_ = false;
    std::function<void(bool)> lip_sync_callback_ = nullptr;

    void UpdateLipSync(const std::vector<int16_t>& data) {
        if (data.empty() || !lip_sync_callback_) {
            return;
        }
        int64_t acc = 0;
        for (int16_t sample : data) {
            acc += static_cast<int32_t>(sample) * sample;
        }
        int rms = static_cast<int>(std::sqrt(static_cast<double>(acc) / data.size()));
        bool speaking = lip_speaking_ ? (rms > kRmsSpeakOff) : (rms > kRmsSpeakOn);
        if (speaking != lip_speaking_) {
            lip_speaking_ = speaking;
            lip_sync_callback_(speaking);
        }
    }

public:
    CustomAudioCodec(i2c_master_bus_handle_t i2c_bus, Pca9557* pca9557)
        : BoxAudioCodec(i2c_bus, AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
                        AUDIO_I2S_GPIO_MCLK, AUDIO_I2S_GPIO_BCLK, AUDIO_I2S_GPIO_WS,
                        AUDIO_I2S_GPIO_DOUT, AUDIO_I2S_GPIO_DIN, GPIO_NUM_NC,
                        AUDIO_CODEC_ES8311_ADDR, AUDIO_CODEC_ES7210_ADDR, AUDIO_INPUT_REFERENCE,
                        35.0f,  // 调大麦克风物理增益至35dB
                        2,      // Physical MIC3 is the playback reference input
                        0.0f),
          pca9557_(pca9557) {}

    // Called from the audio output task; must not touch LVGL directly.
    void SetLipSyncCallback(std::function<void(bool)> callback) {
        lip_sync_callback_ = std::move(callback);
    }

    virtual void OutputData(std::vector<int16_t>& data) override {
        UpdateLipSync(data);
        BoxAudioCodec::OutputData(data);
    }

    virtual void EnableOutput(bool enable) override {
        BoxAudioCodec::EnableOutput(enable);
        if (enable) {
            pca9557_->SetOutputState(1, 1);
        } else {
            pca9557_->SetOutputState(1, 0);
            // Playback stopped: close the mouth.
            if (lip_speaking_) {
                lip_speaking_ = false;
                if (lip_sync_callback_) {
                    lip_sync_callback_(false);
                }
            }
        }
    }
};

class GecEsp32s3Board : public WifiBoard {
private:
    i2c_master_bus_handle_t i2c_bus_;
    Button boot_button_;
    Button user_button_;
    Display* display_;
    Pca9557* pca9557_;
    Esp32Camera* camera_;
    PressToTalkMcpTool* press_to_talk_tool_ = nullptr;
    Dht11Sensor dht11_{DHT11_GPIO};
    int64_t dht11_last_read_us_ = 0;
    int cached_temperature_c_ = -127;
    int cached_humidity_pct_ = -1;

    void InitializeI2c() {
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = (i2c_port_t)1,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags =
                {
                    .enable_internal_pullup = 1,
                },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &i2c_bus_));
        pca9557_ = new Pca9557(i2c_bus_, 0x19);
    }

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = GPIO_NUM_40;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = GPIO_NUM_41;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeButtons() {
        auto configure_chat_button = [this](Button& button, bool allow_wifi_config) {
            button.OnClick([this, allow_wifi_config]() {
                auto& app = Application::GetInstance();
                if (allow_wifi_config && app.GetDeviceState() == kDeviceStateStarting) {
                    EnterWifiConfigMode();
                    return;
                }
                if (!press_to_talk_tool_ || !press_to_talk_tool_->IsPressToTalkEnabled()) {
                    app.ToggleChatState();
                }
            });

            button.OnPressDown([this]() {
                if (press_to_talk_tool_ && press_to_talk_tool_->IsPressToTalkEnabled()) {
                    Application::GetInstance().StartListening();
                }
            });
            button.OnPressUp([this]() {
                if (press_to_talk_tool_ && press_to_talk_tool_->IsPressToTalkEnabled()) {
                    Application::GetInstance().StopListening();
                }
            });
        };

        configure_chat_button(boot_button_, true);
        configure_chat_button(user_button_, false);

#if CONFIG_USE_DEVICE_AEC
        boot_button_.OnDoubleClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateIdle) {
                app.SetAecMode(app.GetAecMode() == kAecOff ? kAecOnDeviceSide : kAecOff);
            }
        });
#endif
    }

    void InitializeSt7796Display() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;

        ESP_LOGD(TAG, "Install panel IO");
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = GPIO_NUM_NC;
        io_config.dc_gpio_num = GPIO_NUM_39;
        io_config.spi_mode = 0;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io));

        ESP_LOGD(TAG, "Install ST7796 LCD driver");
        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = GPIO_NUM_NC;
        panel_config.rgb_endian = LCD_RGB_ENDIAN_BGR;
        panel_config.bits_per_pixel = 16;
        ESP_ERROR_CHECK(esp_lcd_new_panel_st7796(panel_io, &panel_config, &panel));

        esp_lcd_panel_reset(panel);
        pca9557_->SetOutputState(0, 0);

        esp_lcd_panel_init(panel);
        esp_lcd_panel_invert_color(panel, true);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
        esp_lcd_panel_disp_on_off(panel, true);

#if CONFIG_USE_EMOTE_MESSAGE_STYLE
        display_ = new emote::EmoteDisplay(panel, panel_io, DISPLAY_WIDTH, DISPLAY_HEIGHT);
#else
        display_ = new MinyueDisplay(panel_io, panel, DISPLAY_WIDTH, DISPLAY_HEIGHT,
                                     DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y, DISPLAY_MIRROR_X,
                                     DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
#endif
    }

    void InitializeTouch() {
        // 粤嵌开发板电容触摸安全初始化：仅在硬件就绪时注册，防止 I2C 偶发通信超时导致 lvgl_port 触发 abort 崩溃
        esp_lcd_touch_handle_t tp = nullptr;
        esp_lcd_touch_config_t tp_cfg = {
            .x_max = DISPLAY_HEIGHT,
            .y_max = DISPLAY_WIDTH,
            .rst_gpio_num = GPIO_NUM_NC,
            .int_gpio_num = GPIO_NUM_NC,
            .levels =
                {
                    .reset = 0,
                    .interrupt = 0,
                },
            .flags =
                {
                    .swap_xy = 1,
                    .mirror_x = 1,
                    .mirror_y = 0,
                },
        };

        esp_lcd_panel_io_handle_t tp_io_handle = NULL;
        esp_lcd_panel_io_i2c_config_t tp_io_config = {};
        tp_io_config.dev_addr = ESP_LCD_TOUCH_IO_I2C_FT5x06_ADDRESS;
        tp_io_config.scl_speed_hz = 100000; // 使用 100kHz 提升 I2C 总线抗干扰与稳定性
        tp_io_config.control_phase_bytes = 1;
        tp_io_config.dc_bit_offset = 0;
        tp_io_config.lcd_cmd_bits = 8;
        tp_io_config.flags.disable_control_phase = 1;
        if (esp_lcd_new_panel_io_i2c(i2c_bus_, &tp_io_config, &tp_io_handle) == ESP_OK) {
            if (esp_lcd_touch_new_i2c_ft5x06(tp_io_handle, &tp_cfg, &tp) == ESP_OK && tp != nullptr) {
                ESP_LOGI(TAG, "Touch controller FT5x06/FT6336 initialized successfully");

                // Register touch input to LVGL (display must already exist).
                const lvgl_port_touch_cfg_t touch_cfg = {
                    .disp = lv_display_get_default(),
                    .handle = tp,
                };
                if (touch_cfg.disp != nullptr) {
                    lvgl_port_add_touch(&touch_cfg);
                } else {
                    ESP_LOGE(TAG, "Touch display is not initialized");
                }
            }
        }
    }

    void InitializeCamera() {
        pca9557_->SetOutputState(2, 0);

        camera_config_t config = {};
        config.ledc_channel = LEDC_CHANNEL_2;
        config.ledc_timer = LEDC_TIMER_2;
        config.pin_d0 = CAMERA_PIN_D0;
        config.pin_d1 = CAMERA_PIN_D1;
        config.pin_d2 = CAMERA_PIN_D2;
        config.pin_d3 = CAMERA_PIN_D3;
        config.pin_d4 = CAMERA_PIN_D4;
        config.pin_d5 = CAMERA_PIN_D5;
        config.pin_d6 = CAMERA_PIN_D6;
        config.pin_d7 = CAMERA_PIN_D7;
        config.pin_xclk = CAMERA_PIN_XCLK;
        config.pin_pclk = CAMERA_PIN_PCLK;
        config.pin_vsync = CAMERA_PIN_VSYNC;
        config.pin_href = CAMERA_PIN_HREF;
        config.pin_sccb_sda = -1;
        config.pin_sccb_scl = CAMERA_PIN_SIOC;
        config.pin_pwdn = CAMERA_PIN_PWDN;
        config.pin_reset = CAMERA_PIN_RESET;
        config.xclk_freq_hz = XCLK_FREQ_HZ;
        config.pixel_format = PIXFORMAT_RGB565;
        config.frame_size = FRAMESIZE_QVGA;
        config.jpeg_quality = 12;
        config.fb_count = 1;
        config.fb_location = CAMERA_FB_IN_PSRAM;
        config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
        config.sccb_i2c_port = 1;

        camera_ = new Esp32Camera(config);
    }

    void InitializeTools() {
        press_to_talk_tool_ = new PressToTalkMcpTool();
        press_to_talk_tool_->Initialize();
    }

    // 读取 DHT11（1 秒采样间隔限制，失败时返回上次缓存值）
    bool ReadEnvironment(int& temperature_c, int& humidity_pct) {
        int64_t now = esp_timer_get_time();
        if (now - dht11_last_read_us_ > 1000 * 1000) {
            dht11_last_read_us_ = now;
            int t, h;
            if (dht11_.Read(t, h)) {
                cached_temperature_c_ = t;
                cached_humidity_pct_ = h;
            }
        }
        if (cached_humidity_pct_ < 0) {
            return false;
        }
        temperature_c = cached_temperature_c_;
        humidity_pct = cached_humidity_pct_;
        return true;
    }

    // LED6 小夜灯：LEDC PWM（TIMER_3/CHANNEL_3，避开背光 TIMER_0 与摄像头 TIMER_2）
    void SetLed6(bool on, int brightness) {
        static bool ledc_ready = false;
        if (!ledc_ready) {
            ledc_timer_config_t timer_cfg = {};
            timer_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
            timer_cfg.duty_resolution = LEDC_TIMER_8_BIT;
            timer_cfg.timer_num = LEDC_TIMER_3;
            timer_cfg.freq_hz = 5000;
            timer_cfg.clk_cfg = LEDC_AUTO_CLK;
            ESP_ERROR_CHECK(ledc_timer_config(&timer_cfg));

            ledc_channel_config_t channel_cfg = {};
            channel_cfg.gpio_num = LED6_GPIO;
            channel_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
            channel_cfg.channel = LEDC_CHANNEL_3;
            channel_cfg.intr_type = LEDC_INTR_DISABLE;
            channel_cfg.timer_sel = LEDC_TIMER_3;
            channel_cfg.duty = 0;
            channel_cfg.hpoint = 0;
            ESP_ERROR_CHECK(ledc_channel_config(&channel_cfg));
            ledc_ready = true;
        }
        if (brightness < 0) brightness = 0;
        if (brightness > 100) brightness = 100;
        // LED6 为低电平点亮（原理图/课程笔记：GPIO 高电平 = 熄灭），占空比需反相。
        uint32_t duty = on ? (255 - brightness * 255 / 100) : 255;
        ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_3, duty));
        ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_3));
    }

    // 模块 4：注册 MCP 硬件控制工具集
    void InitializeMinyueMcpTools() {
        auto& mcp_server = McpServer::GetInstance();

        mcp_server.AddTool(
            "self.set_led_light",
            "Turn the onboard LED6 night light on or off and set its brightness.\n"
            "Args:\n"
            "  state: true to turn on, false to turn off.\n"
            "  brightness: 0-100, optional, default 100.",
            PropertyList({Property("state", kPropertyTypeBoolean),
                          Property("brightness", kPropertyTypeInteger, 100, 0, 100)}),
            [this](const PropertyList& properties) -> ReturnValue {
                bool state = properties["state"].value<bool>();
                int brightness = properties["brightness"].value<int>();
                SetLed6(state, brightness);
                return state ? "{\"led\": \"on\"}" : "{\"led\": \"off\"}";
            });

        mcp_server.AddTool(
            "self.get_environment_data",
            "Read the desktop temperature and humidity from the DHT11 sensor.",
            PropertyList(),
            [this](const PropertyList& properties) -> ReturnValue {
                int t, h;
                if (!ReadEnvironment(t, h)) {
                    return std::string("{\"error\": \"DHT11 read failed\"}");
                }
                char json[80];
                snprintf(json, sizeof(json), "{\"temperature\": %d, \"humidity\": %d}", t, h);
                return std::string(json);
            });

        mcp_server.AddTool(
            "self.set_pet_emotion",
            "Change the on-screen expression of the Minyue desktop pet.\n"
            "Args:\n"
            "  emotion: one of \"happy\", \"thinking\", \"shy\", \"confused\", \"neutral\".",
            PropertyList({Property("emotion", kPropertyTypeString)}),
            [this](const PropertyList& properties) -> ReturnValue {
                std::string emotion = properties["emotion"].value<std::string>();
                Application::GetInstance().Schedule([emotion]() {
                    Board::GetInstance().GetDisplay()->SetEmotion(emotion.c_str());
                });
                return true;
            });

        mcp_server.AddTool(
            "self.set_screen_brightness",
            "Set the LCD screen backlight brightness.\n"
            "Args:\n"
            "  level: 0-100.",
            PropertyList({Property("level", kPropertyTypeInteger, 0, 100)}),
            [this](const PropertyList& properties) -> ReturnValue {
                int level = properties["level"].value<int>();
                GetBacklight()->SetBrightness(level);
                return true;
            });
    }

#if CONFIG_MINYUE_FACE_GAZE
    // 模块 6：人脸视线跟随。设备空闲时以 5fps 跑人脸检测，
    // 把人脸水平位置映射为桌宠视线的微幅平移。
    void StartFaceGazeTask() {
        xTaskCreatePinnedToCore(
            [](void* arg) {
                auto* self = static_cast<GecEsp32s3Board*>(arg);
                HumanFaceDetectMSR01 detector(0.3F, 0.3F, 10, 0.3F);
                HumanFaceDetectMNP01 detector2(0.4F, 0.3F, 10);
                float smoothed_nx = 0.0f;
                while (true) {
                    vTaskDelay(pdMS_TO_TICKS(200));  // 5 fps
                    if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle) {
                        continue;  // 对话/配网期间让出摄像头
                    }
                    camera_fb_t* fb = esp_camera_fb_get();
                    if (fb == nullptr) {
                        continue;
                    }
                    auto& candidates = detector.infer(reinterpret_cast<uint16_t*>(fb->buf),
                                                      {(int)fb->height, (int)fb->width, 3});
                    auto& results = detector2.infer(reinterpret_cast<uint16_t*>(fb->buf),
                                                    {(int)fb->height, (int)fb->width, 3},
                                                    candidates);
                    float nx = 0.0f;
                    if (!results.empty()) {
                        const auto& box = results.front().box;  // [x1, y1, x2, y2]
                        float center_x = (box[0] + box[2]) * 0.5f;
                        nx = center_x / fb->width * 2.0f - 1.0f;
                    }
                    smoothed_nx = smoothed_nx * 0.6f + nx * 0.4f;
                    esp_camera_fb_return(fb);

                    float gaze = smoothed_nx;
                    Application::GetInstance().Schedule([self, gaze]() {
                        static_cast<MinyueDisplay*>(self->display_)->SetGaze(gaze);
                    });
                }
            },
            "face_gaze", 1024 * 10, this, 2, nullptr, 1);
    }
#endif  // CONFIG_MINYUE_FACE_GAZE

public:
    GecEsp32s3Board() : boot_button_(BOOT_BUTTON_GPIO), user_button_(USER_BUTTON_GPIO) {
        InitializeI2c();
        InitializeSpi();
        InitializeSt7796Display();
        InitializeTouch();
        InitializeButtons();
        InitializeCamera();
        InitializeTools();
        InitializeMinyueMcpTools();

#if CONFIG_MINYUE_FACE_GAZE
        StartFaceGazeTask();
#endif

#if !CONFIG_USE_EMOTE_MESSAGE_STYLE
        // 控制中心温湿度数据源（模块 2 UI + 模块 4 传感器）
        static_cast<MinyueDisplay*>(display_)->SetEnvironmentProvider(
            [this](char* buf, size_t len) {
                int t, h;
                if (ReadEnvironment(t, h)) {
                    snprintf(buf, len, "Temp: %dC  Humi: %d%%", t, h);
                } else {
                    snprintf(buf, len, "Env: sensor n/a");
                }
            });
#endif

        GetBacklight()->RestoreBrightness();
    }

    virtual AudioCodec* GetAudioCodec() override {
        static CustomAudioCodec audio_codec(i2c_bus_, pca9557_);
#if !CONFIG_USE_EMOTE_MESSAGE_STYLE
        // 模块 3：RMS 口型同步。回调运行在音频输出任务，
        // 必须经 Schedule 切回主任务再操作 LVGL。
        audio_codec.SetLipSyncCallback([this](bool speaking) {
            auto* minyue_display = static_cast<MinyueDisplay*>(display_);
            Application::GetInstance().Schedule(
                [minyue_display, speaking]() { minyue_display->SetSpeaking(speaking); });
        });
#endif
        return &audio_codec;
    }

    virtual Display* GetDisplay() override { return display_; }

    virtual Camera* GetCamera() override { return camera_; }

    virtual Backlight* GetBacklight() override {
        static PwmBacklight backlight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
        return &backlight;
    }
};

DECLARE_BOARD(GecEsp32s3Board);
