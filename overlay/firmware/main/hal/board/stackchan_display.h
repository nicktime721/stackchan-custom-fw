/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <display/lvgl_display/lvgl_display.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_timer.h>
#include <array>
#include <cstdint>
#include <memory>

class StackChanAvatarDisplay : public LvglDisplay {
private:
    enum class FaceId : uint8_t {
        Neutral = 0,
        Blink,
        Speaking,
        Happy,
        Thinking,
        Sad,
        Cool,
        Angry,
        Wink,
        Count,
    };

    enum class ChatUiState : uint8_t {
        Connecting = 0,
        Standby,
        Listening,
        Thinking,
        Speaking,
    };

    enum class FaceEmotion : uint8_t {
        Neutral = 0,
        Happy,
        Sad,
        Thinking,
        Sleepy,
        Cool,
        Angry,
        Wink,
    };

    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_       = nullptr;
    int speaking_modifier_id_           = -1;
    int idle_motion_modifier_id_        = -1;
    int idle_expression_modifier_id_    = -1;
    int blink_modifier_id_              = -1;
    bool is_sleeping_                   = false;
    uint8_t idle_motion_level_          = 2;

    lv_obj_t* preview_image_                         = nullptr;
    esp_timer_handle_t preview_timer_                = nullptr;
    std::unique_ptr<LvglImage> preview_image_cached_ = nullptr;

    // Custom full-screen 320x240 photo avatar + PSRAM mouth patch + corner status overlay
    std::array<lv_image_dsc_t, static_cast<size_t>(FaceId::Count)> face_imgs_{};
    lv_image_dsc_t mouth_patch_dsc_{};
    uint8_t* mouth_patch_ram_buf_       = nullptr;
    bool mouth_patch_loaded_            = false;
    bool photo_face_loaded_             = false;
    FaceId active_face_                 = FaceId::Neutral;
    ChatUiState chat_ui_state_          = ChatUiState::Connecting;
    FaceEmotion face_emotion_           = FaceEmotion::Neutral;
    const lv_font_t* ui_font_           = nullptr;

    lv_obj_t* photo_face_img_           = nullptr;
    lv_obj_t* mouth_patch_img_          = nullptr;
    lv_obj_t* status_pill_              = nullptr;
    lv_obj_t* status_dot_               = nullptr;
    lv_obj_t* status_label_             = nullptr;
    lv_obj_t* thinking_badge_           = nullptr;
    lv_obj_t* thinking_dot_1_           = nullptr;
    lv_obj_t* thinking_dot_2_           = nullptr;
    lv_obj_t* end_btn_                  = nullptr;
    lv_obj_t* end_label_                = nullptr;
    lv_timer_t* face_anim_timer_        = nullptr;
    esp_timer_handle_t wake_timer_      = nullptr;

    uint32_t next_blink_ms_             = 0;
    uint32_t blink_end_ms_              = 0;
    bool is_blinking_                   = false;
    uint8_t pending_extra_blinks_       = 0;
    uint32_t next_speak_toggle_ms_      = 0;
    bool speak_mouth_open_              = false;
    bool wake_greeting_active_          = false;
    uint32_t wake_greeting_start_ms_    = 0;
    bool pending_end_chat_              = false;
    uint32_t last_ui_click_ms_          = 0;
    uint32_t last_emotion_motion_ms_    = 0;

    void CreateIdleMotionModifier();
    void InitPhotoFaceOverlayUnlocked();
    bool EnsurePhotoFaceLoadedUnlocked();
    void SetPhotoFaceUnlocked(FaceId face);
    void SetMouthPatchVisibleUnlocked(bool visible);
    void UpdateCornerUiUnlocked();
    void UpdatePhotoFaceFrameUnlocked(uint32_t now_ms);
    void TriggerEmotionMotionUnlocked(FaceEmotion emotion);
    void TriggerWakeGreetingUnlocked();
    void CancelWakeGreetingUnlocked();
    void OnWakeTimerFired();
    void OnPhotoFaceAnimTick();
    static void PhotoFaceAnimTimerCb(lv_timer_t* timer);
    static void EndButtonClickCb(lv_event_t* e);

protected:
    virtual bool Lock(int timeout_ms = 0) override;
    virtual void Unlock() override;

public:
    StackChanAvatarDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel, int width, int height,
                           int offset_x, int offset_y, bool mirror_x, bool mirror_y, bool swap_xy);
    virtual ~StackChanAvatarDisplay();

    void InitializeLcdThemes();

    // Override Display methods to control Robot
    virtual void SetEmotion(const char* emotion) override;
    virtual void SetChatMessage(const char* role, const char* content) override;
    virtual void ClearChatMessages() override;
    virtual void SetPreviewImage(std::unique_ptr<LvglImage> image) override;
    virtual void UpdateStatusBar(bool update_all = false) override;
    virtual void SetupUI() override;
    virtual void SetTheme(Theme* theme) override;
    virtual void SetStatus(const char* status) override;
    virtual void ShowNotification(const char* notification, int duration_ms = 3000) override;

    void LvglLock();
    void LvglUnlock();
    lv_disp_t* GetLvglDisplay();
};
