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

// Touch hit-test zones (screen is 480x320 landscape).
static constexpr int16_t kPettingZoneMaxY = 120;    // 摸头: y <= 120
static constexpr int16_t kPokingZoneMaxY = 220;     // 戳脸: 120 < y <= 220
static constexpr int16_t kSwipeDownStartMaxY = 60;  // 下滑起点: y < 60
static constexpr int16_t kSwipeDownDistance = 90;   // 下滑距离阈值
static constexpr uint32_t kPettingRevertMs = 1500;  // 摸头松手回弹延时
static constexpr int kGazeMaxOffsetPx = 14;          // 视线跟随最大水平偏移

static const lv_image_dsc_t* MapEmotionToSprite(const char* emotion) {
    if (emotion == nullptr) {
        return &minyue_idle;
    }
    if (strcmp(emotion, "happy") == 0 || strcmp(emotion, "laughing") == 0 ||
        strcmp(emotion, "loving") == 0 || strcmp(emotion, "embarrassed") == 0 ||
        strcmp(emotion, "shy") == 0 || strcmp(emotion, "funny") == 0 ||
        strcmp(emotion, "winking") == 0 || strcmp(emotion, "cool") == 0 ||
        strcmp(emotion, "relaxed") == 0 || strcmp(emotion, "delicious") == 0 ||
        strcmp(emotion, "kissy") == 0 || strcmp(emotion, "confident") == 0 ||
        strcmp(emotion, "silly") == 0) {
        return &minyue_petting;
    }
    if (strcmp(emotion, "thinking") == 0 || strcmp(emotion, "confused") == 0 ||
        strcmp(emotion, "surprised") == 0 || strcmp(emotion, "shocked") == 0) {
        return &minyue_thinking;
    }
    if (strcmp(emotion, "talking") == 0 || strcmp(emotion, "speaking") == 0) {
        return &minyue_speaking;
    }
    // neutral / sleepy / sad / angry / crying / unknown -> idle
    return &minyue_idle;
}

MinyueDisplay::MinyueDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                             int width, int height, int offset_x, int offset_y, bool mirror_x,
                             bool mirror_y, bool swap_xy)
    : SpiLcdDisplay(panel_io, panel, width, height, offset_x, offset_y, mirror_x, mirror_y,
                    swap_xy) {}

MinyueDisplay::~MinyueDisplay() {
    if (petting_revert_timer_ != nullptr) {
        lv_timer_delete(petting_revert_timer_);
        petting_revert_timer_ = nullptr;
    }
}

void MinyueDisplay::SetupUI() {
    SpiLcdDisplay::SetupUI();

    DisplayLockGuard lock(this);

    // Replace the stock emoji content with the Minyue sprite.
    lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);

    minyue_image_ = lv_image_create(emoji_box_);
    base_sprite_ = &minyue_idle;
    lv_image_set_src(minyue_image_, base_sprite_);
    lv_obj_center(minyue_image_);

    StartBreathing();

    // Control center drawer (hidden above the top edge).
    control_center_ = lv_obj_create(lv_screen_active());
    lv_obj_set_size(control_center_, LV_HOR_RES, 150);
    lv_obj_set_style_radius(control_center_, 0, 0);
    lv_obj_set_style_bg_opa(control_center_, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(control_center_, lv_color_hex(0x1a1a2e), 0);
    lv_obj_set_style_border_width(control_center_, 0, 0);
    lv_obj_set_style_text_color(control_center_, lv_color_white(), 0);
    lv_obj_align(control_center_, LV_ALIGN_TOP_MID, 0, -150);

    // Touch interaction on the whole screen.
    lv_obj_add_flag(lv_screen_active(), LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(lv_screen_active(), OnTouchEvent, LV_EVENT_PRESSED, this);
    lv_obj_add_event_cb(lv_screen_active(), OnTouchEvent, LV_EVENT_PRESSING, this);
    lv_obj_add_event_cb(lv_screen_active(), OnTouchEvent, LV_EVENT_RELEASED, this);
}

void MinyueDisplay::StartBreathing() {
    lv_anim_init(&breathing_anim_);
    lv_anim_set_var(&breathing_anim_, minyue_image_);
    lv_anim_set_values(&breathing_anim_, -kBreathingAmplitudePx, kBreathingAmplitudePx);
    lv_anim_set_duration(&breathing_anim_, kBreathingHalfPeriodMs);
    lv_anim_set_playback_duration(&breathing_anim_, kBreathingHalfPeriodMs);
    lv_anim_set_repeat_count(&breathing_anim_, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&breathing_anim_, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&breathing_anim_, [](void* obj, int32_t value) {
        lv_obj_set_y(static_cast<lv_obj_t*>(obj), value);
    });
    lv_anim_start(&breathing_anim_);
}

void MinyueDisplay::ShowSprite(const void* sprite) {
    if (minyue_image_ != nullptr && sprite != nullptr) {
        lv_image_set_src(minyue_image_, sprite);
    }
}

void MinyueDisplay::SetEmotion(const char* emotion) {
    DisplayLockGuard lock(this);
    if (minyue_image_ == nullptr) {
        return;
    }
    if (gif_controller_) {
        gif_controller_->Stop();
        gif_controller_.reset();
    }
    lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(minyue_image_, LV_OBJ_FLAG_HIDDEN);

    base_sprite_ = MapEmotionToSprite(emotion);
    if (!speaking_) {
        ShowSprite(base_sprite_);
    }
}

void MinyueDisplay::SetSpeaking(bool speaking) {
    DisplayLockGuard lock(this);
    if (speaking_ == speaking || minyue_image_ == nullptr) {
        return;
    }
    speaking_ = speaking;
    ShowSprite(speaking ? static_cast<const void*>(&minyue_speaking) : base_sprite_);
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
    // 控制中心展开时，点击其上部分收起
    if (control_center_ != nullptr && lv_obj_get_y(control_center_) >= 0) {
        ShowControlCenter(false);
        return;
    }

    if (point.y <= kPettingZoneMaxY) {
        // 摸摸头 -> 害羞大笑
        ESP_LOGI(TAG, "Petting zone touched (y=%d)", point.y);
        ShowSprite(&minyue_petting);
        if (petting_revert_timer_ != nullptr) {
            lv_timer_delete(petting_revert_timer_);
        }
        petting_revert_timer_ = lv_timer_create(
            [](lv_timer_t* timer) {
                auto* self = static_cast<MinyueDisplay*>(lv_timer_get_user_data(timer));
                if (!self->speaking_) {
                    self->ShowSprite(self->base_sprite_);
                }
                self->petting_revert_timer_ = nullptr;
            },
            kPettingRevertMs, this);
        lv_timer_set_repeat_count(petting_revert_timer_, 1);
    } else if (point.y <= kPokingZoneMaxY) {
        // 戳眼睛 -> 受惊(晕圈眼)闪避
        ESP_LOGI(TAG, "Poking zone touched (y=%d)", point.y);
        ShowSprite(&minyue_thinking);
        lv_anim_delete(minyue_image_, nullptr);
        lv_anim_t dodge;
        lv_anim_init(&dodge);
        lv_anim_set_var(&dodge, minyue_image_);
        lv_anim_set_values(&dodge, 0, 16);
        lv_anim_set_duration(&dodge, 120);
        lv_anim_set_playback_duration(&dodge, 120);
        lv_anim_set_repeat_count(&dodge, 2);
        lv_anim_set_path_cb(&dodge, lv_anim_path_ease_in_out);
        lv_anim_set_exec_cb(&dodge, [](void* obj, int32_t value) {
            lv_obj_set_x(static_cast<lv_obj_t*>(obj), value);
        });
        lv_anim_set_completed_cb(&dodge, [](lv_anim_t* anim) {
            lv_obj_set_x(static_cast<lv_obj_t*>(anim->var), 0);
        });
        lv_anim_start(&dodge);
        if (petting_revert_timer_ != nullptr) {
            lv_timer_delete(petting_revert_timer_);
        }
        petting_revert_timer_ = lv_timer_create(
            [](lv_timer_t* timer) {
                auto* self = static_cast<MinyueDisplay*>(lv_timer_get_user_data(timer));
                if (!self->speaking_) {
                    self->ShowSprite(self->base_sprite_);
                }
                self->petting_revert_timer_ = nullptr;
            },
            1000, this);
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
