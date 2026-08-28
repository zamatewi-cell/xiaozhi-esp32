#ifndef MINYUE_DISPLAY_H
#define MINYUE_DISPLAY_H

#include "display/lcd_display.h"

#include "gif/lvgl_gif.h"

#include <functional>
#include <memory>

// Minyue (Whale-chan) desktop-pet display for the GEC ESP32-S3 board.
class MinyueDisplay : public SpiLcdDisplay {
public:
    MinyueDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel, int width,
                  int height, int offset_x, int offset_y, bool mirror_x, bool mirror_y,
                  bool swap_xy);
    virtual ~MinyueDisplay();

    virtual void SetEmotion(const char* emotion) override;
    virtual void SetupUI() override;

    // Lip-sync entry point
    void SetSpeaking(bool speaking);

    void SetEnvironmentProvider(std::function<void(char* buf, size_t len)> provider) {
        env_provider_ = std::move(provider);
    }

    void SetGaze(float nx);

private:
    lv_obj_t* bg_image_ = nullptr;
    lv_obj_t* minyue_image_ = nullptr;

    // 12-fps GIF Animation Player
    std::unique_ptr<LvglGif> gif_player_;
    const lv_image_dsc_t* current_gif_dsc_ = nullptr;
    const lv_image_dsc_t* base_gif_dsc_ = nullptr;
    bool speaking_ = false;

    void PlayGif(const lv_image_dsc_t* gif_dsc);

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
