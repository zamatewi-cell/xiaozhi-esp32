#ifndef MINYUE_DISPLAY_H
#define MINYUE_DISPLAY_H

#include "display/lcd_display.h"

#include <functional>

// Minyue (Whale-chan) desktop-pet display for the GEC ESP32-S3 board.
//
// Renders the 4-state DeepSeek mascot sprites (idle / petting / thinking /
// speaking) in place of the stock emoji box, and adds:
//  - sine-wave breathing animation (module 2)
//  - touch petting / poking hit-test + pull-down control center (module 2)
//  - RMS lip-sync driven by the audio codec output path (module 3)
class MinyueDisplay : public SpiLcdDisplay {
public:
    MinyueDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel, int width,
                  int height, int offset_x, int offset_y, bool mirror_x, bool mirror_y,
                  bool swap_xy);
    virtual ~MinyueDisplay();

    virtual void SetEmotion(const char* emotion) override;
    virtual void SetupUI() override;

    // Lip-sync entry point. Called (via Application::Schedule) when the
    // playback RMS crosses the speaking threshold.
    void SetSpeaking(bool speaking);

    // Environment text provider for the control center (wired to DHT11 in
    // module 4 by the board). Writes e.g. "Temp: 25C  Humi: 60%".
    void SetEnvironmentProvider(std::function<void(char* buf, size_t len)> provider) {
        env_provider_ = std::move(provider);
    }

    // Module 6: face gaze tracking. nx in [-1, 1] (face position relative to
    // frame center); mapped to a small horizontal offset of the sprite.
    void SetGaze(float nx);

private:
    lv_obj_t* bg_image_ = nullptr;
    lv_obj_t* minyue_image_ = nullptr;
    lv_anim_t breathing_anim_;

    // Dynamic sequence player
    const lv_image_dsc_t* const* current_anim_frames_ = nullptr;
    size_t current_frame_count_ = 0;
    size_t current_frame_idx_ = 0;
    lv_timer_t* anim_timer_ = nullptr;
    static void OnAnimTimer(lv_timer_t* timer);

    // Base emotion shown when the mouth is not moving.
    const void* base_sprite_ = nullptr;   // lv_image_dsc_t const*
    bool speaking_ = false;

    void StartBreathing();
    void ShowSprite(const void* sprite);
    void SwitchAnimation(const lv_image_dsc_t* const* frames, size_t count);

    // Touch interaction (module 2)
    static void OnTouchEvent(lv_event_t* e);
    void HandlePress(lv_point_t& point);
    void HandleRelease();
    void ShowControlCenter(bool show);

    lv_obj_t* control_center_ = nullptr;
    lv_timer_t* petting_revert_timer_ = nullptr;
    bool touch_active_ = false;
    int16_t touch_start_y_ = 0;
    std::function<void(char* buf, size_t len)> env_provider_ = nullptr;
};

#endif  // MINYUE_DISPLAY_H
