#include "minyue_display.h"

#include "audio/audio_codec.h"
#include "board.h"
#include "minyue_sprites.h"

#include <esp_log.h>
#include <esp_wifi.h>
#include <cstring>

#define TAG "MinyueDisplay"

// Breathing animation: offset_y = A * sin(2*pi*tick / T), A = 3px, T = 2500ms.
static constexpr int kBreathingAmplitudePx = 3;
static constexpr uint32_t kBreathingHalfPeriodMs = 1250;

// Touch hit-test zones (screen is 480x320 landscape, character sits at Y=75..255).
static constexpr int16_t kPettingZoneMaxY = 150;    // 摸头区域: y <= 150 (头部上半区)
static constexpr int16_t kSwipeDownStartMaxY = 60;  // 下滑起点: y < 60
static constexpr int16_t kSwipeDownDistance = 90;   // 下滑距离阈值
static constexpr uint32_t kPettingRevertMs = 2500;  // 摸头松手回弹延时 (2500ms)
static constexpr uint32_t kPokingRevertMs = 2000;   // 戳脸受惊回弹延时 (2000ms)
static constexpr int kGazeMaxOffsetPx = 14;          // 视线跟随最大水平偏移

static const lv_image_dsc_t* MapEmotionToGif(const char* emotion) {
    if (emotion == nullptr) {
        return &minyue_idle_gif;
    }
    if (strcmp(emotion, "happy") == 0 || strcmp(emotion, "laughing") == 0 ||
        strcmp(emotion, "loving") == 0 || strcmp(emotion, "embarrassed") == 0 ||
        strcmp(emotion, "shy") == 0 || strcmp(emotion, "funny") == 0 ||
        strcmp(emotion, "winking") == 0 || strcmp(emotion, "cool") == 0 ||
        strcmp(emotion, "relaxed") == 0 || strcmp(emotion, "delicious") == 0 ||
        strcmp(emotion, "kissy") == 0 || strcmp(emotion, "confident") == 0 ||
        strcmp(emotion, "silly") == 0) {
        return &minyue_petting_gif;
    }
    if (strcmp(emotion, "thinking") == 0 || strcmp(emotion, "confused") == 0 ||
        strcmp(emotion, "surprised") == 0 || strcmp(emotion, "shocked") == 0) {
        return &minyue_thinking_gif;
    }
    if (strcmp(emotion, "talking") == 0 || strcmp(emotion, "speaking") == 0) {
        return &minyue_speaking_gif;
    }
    return &minyue_idle_gif;
}

MinyueDisplay::MinyueDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                             int width, int height, int offset_x, int offset_y, bool mirror_x,
                             bool mirror_y, bool swap_xy)
    : SpiLcdDisplay(panel_io, panel, width, height, offset_x, offset_y, mirror_x, mirror_y,
                    swap_xy) {}

MinyueDisplay::~MinyueDisplay() {
    if (gif_player_) {
        gif_player_->Stop();
        gif_player_.reset();
    }
    if (petting_revert_timer_ != nullptr) {
        lv_timer_delete(petting_revert_timer_);
        petting_revert_timer_ = nullptr;
    }
}

void MinyueDisplay::PlayGif(const lv_image_dsc_t* gif_dsc) {
    if (gif_dsc == nullptr || current_gif_dsc_ == gif_dsc || minyue_image_ == nullptr) {
        return;
    }
    current_gif_dsc_ = gif_dsc;

    if (gif_player_) {
        gif_player_->Stop();
        gif_player_.reset();
    }

    gif_player_ = std::make_unique<LvglGif>(gif_dsc);
    gif_player_->SetFrameCallback([this]() {
        if (minyue_image_ != nullptr) {
            lv_obj_invalidate(minyue_image_);
        }
    });

    lv_image_set_src(minyue_image_, gif_player_->image_dsc());
    gif_player_->Start();
}

void MinyueDisplay::SetupUI() {
    SpiLcdDisplay::SetupUI();

    DisplayLockGuard lock(this);

    auto screen = lv_screen_active();

    // 1. 将系统默认的白色/纯色背景容器设为完全透明，让全屏壁纸透出来
    lv_obj_set_style_bg_opa(screen, LV_OPA_TRANSP, 0);
    if (container_ != nullptr) {
        lv_obj_set_style_bg_opa(container_, LV_OPA_TRANSP, 0);
    }
    if (content_ != nullptr) {
        lv_obj_set_style_bg_opa(content_, LV_OPA_TRANSP, 0);
    }
    if (emoji_box_ != nullptr) {
        lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
    }
    if (emoji_label_ != nullptr) {
        lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
    }
    if (emoji_image_ != nullptr) {
        lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
    }

    // 2. 设置底层 480x320 全屏海景书房壁纸
    bg_image_ = lv_image_create(screen);
    lv_image_set_src(bg_image_, &minyue_bg);
    lv_obj_set_pos(bg_image_, 0, 0);
    lv_obj_move_background(bg_image_);

    // 3. 前景桌面垫位置放置 10-fps 细腻 GIF 动态桌宠 (200x180，位于 Y=75 避免遮挡底栏)
    minyue_image_ = lv_image_create(screen);
    lv_obj_set_pos(minyue_image_, MINYUE_BOX_X, MINYUE_BOX_Y);
    base_gif_dsc_ = &minyue_idle_gif;
    PlayGif(base_gif_dsc_);

    // 4. 保证顶部状态栏 (Wi-Fi/电量) 与底部提示栏浮于最上层，清晰可见且不被遮挡
    if (top_bar_ != nullptr) {
        lv_obj_move_foreground(top_bar_);
    }
    if (status_bar_ != nullptr) {
        lv_obj_move_foreground(status_bar_);
    }
    if (bottom_bar_ != nullptr) {
        lv_obj_move_foreground(bottom_bar_);
    }

    // 5. 开启全屏与组件触摸监听
    lv_obj_add_flag(screen, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(bg_image_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(minyue_image_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(screen, OnTouchEvent, LV_EVENT_ALL, this);
    lv_obj_add_event_cb(minyue_image_, OnTouchEvent, LV_EVENT_ALL, this);
}

void MinyueDisplay::SetEmotion(const char* emotion) {
    DisplayLockGuard lock(this);
    if (minyue_image_ == nullptr) {
        return;
    }
    lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(minyue_image_, LV_OBJ_FLAG_HIDDEN);

    base_gif_dsc_ = MapEmotionToGif(emotion);
    if (!speaking_) {
        PlayGif(base_gif_dsc_);
    }
}

void MinyueDisplay::SetSpeaking(bool speaking) {
    DisplayLockGuard lock(this);
    if (speaking_ == speaking || minyue_image_ == nullptr) {
        return;
    }
    speaking_ = speaking;
    PlayGif(speaking ? &minyue_speaking_gif : base_gif_dsc_);
}

void MinyueDisplay::SetGaze(float nx) {
    DisplayLockGuard lock(this);
    if (minyue_image_ == nullptr) {
        return;
    }
    if (nx > 1.0f) nx = 1.0f;
    if (nx < -1.0f) nx = -1.0f;
    lv_obj_set_x(minyue_image_, static_cast<int32_t>(nx * kGazeMaxOffsetPx));
}

void MinyueDisplay::OnTouchEvent(lv_event_t* e) {
    auto* self = static_cast<MinyueDisplay*>(lv_event_get_user_data(e));
    lv_point_t point;
    lv_indev_t* indev = lv_indev_active();
    if (indev == nullptr) {
        return;
    }
    lv_indev_get_point(indev, &point);

    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED:
            self->touch_active_ = true;
            self->touch_start_y_ = point.y;
            self->HandlePress(point);
            break;
        case LV_EVENT_PRESSING:
            if (self->touch_active_ && self->touch_start_y_ < kSwipeDownStartMaxY &&
                point.y - self->touch_start_y_ > kSwipeDownDistance) {
                self->ShowControlCenter(true);
                self->touch_active_ = false;  // 手势已消费，等待 RELEASED
            }
            break;
        case LV_EVENT_RELEASED:
            self->HandleRelease();
            self->touch_active_ = false;
            break;
        default:
            break;
    }
}

void MinyueDisplay::HandlePress(lv_point_t& point) {
    ESP_LOGI(TAG, "Touch point detected: x=%d, y=%d", point.x, point.y);

    // 控制中心展开时，点击收起
    if (control_center_ != nullptr && lv_obj_get_y(control_center_) >= 0) {
        ShowControlCenter(false);
        return;
    }

    if (point.y <= kPettingZoneMaxY) {
        // 摸摸头 -> 播放抚摸大笑 10-fps 细腻 GIF
        ESP_LOGI(TAG, "Petting interaction triggered (y=%d <= %d)", point.y, kPettingZoneMaxY);
        PlayGif(&minyue_petting_gif);

        if (petting_revert_timer_ != nullptr) {
            lv_timer_delete(petting_revert_timer_);
        }
        petting_revert_timer_ = lv_timer_create(
            [](lv_timer_t* timer) {
                auto* self = static_cast<MinyueDisplay*>(lv_timer_get_user_data(timer));
                if (!self->speaking_) {
                    self->PlayGif(self->base_gif_dsc_);
                }
                self->petting_revert_timer_ = nullptr;
            },
            kPettingRevertMs, this);
        lv_timer_set_repeat_count(petting_revert_timer_, 1);
    } else {
        // 戳脸互动 -> 播放思考蚊香眼吐泡泡 GIF
        ESP_LOGI(TAG, "Poking interaction triggered (y=%d > %d)", point.y, kPettingZoneMaxY);
        PlayGif(&minyue_thinking_gif);

        if (petting_revert_timer_ != nullptr) {
            lv_timer_delete(petting_revert_timer_);
        }
        petting_revert_timer_ = lv_timer_create(
            [](lv_timer_t* timer) {
                auto* self = static_cast<MinyueDisplay*>(lv_timer_get_user_data(timer));
                if (!self->speaking_) {
                    self->PlayGif(self->base_gif_dsc_);
                }
                self->petting_revert_timer_ = nullptr;
            },
            kPokingRevertMs, this);
        lv_timer_set_repeat_count(petting_revert_timer_, 1);
    }
}

void MinyueDisplay::HandleRelease() {
    // 摸头回弹由 petting_revert_timer_ 统一处理
}

void MinyueDisplay::ShowControlCenter(bool show) {
    if (control_center_ == nullptr) {
        return;
    }
    ESP_LOGI(TAG, "Control center: %s", show ? "show" : "hide");

    if (show) {
        // 刷新内容: 温湿度 / WiFi / 音量
        auto& board = Board::GetInstance();
        int volume = 0;
        auto codec = board.GetAudioCodec();
        if (codec != nullptr) {
            volume = codec->output_volume();
        }

        char wifi_info[64] = "WiFi: --";
        wifi_ap_record_t ap_info;
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            snprintf(wifi_info, sizeof(wifi_info), "WiFi: %s (%ddBm)",
                     reinterpret_cast<const char*>(ap_info.ssid), ap_info.rssi);
        }

        char env_info[64] = "Env: --";
        if (env_provider_) {
            env_provider_(env_info, sizeof(env_info));
        }

        auto* label = lv_obj_get_child(control_center_, 0);
        if (label == nullptr) {
            label = lv_label_create(control_center_);
            lv_obj_set_style_text_color(label, lv_color_white(), 0);
            lv_obj_align(label, LV_ALIGN_TOP_LEFT, 16, 16);
        }
        char text[192];
        snprintf(text, sizeof(text), "%s\n%s\nVolume: %d%%", env_info, wifi_info, volume);
        lv_label_set_text(label, text);
    }

    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, control_center_);
    lv_anim_set_values(&anim, lv_obj_get_y(control_center_), show ? 0 : -150);
    lv_anim_set_duration(&anim, 250);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&anim, [](void* obj, int32_t value) {
        lv_obj_set_y(static_cast<lv_obj_t*>(obj), value);
    });
    lv_anim_start(&anim);
}
