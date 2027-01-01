/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "stackchan_display.h"
#include <esp_log.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_lvgl_port.h>
#include <esp_psram.h>
#include <vector>
#include <cstring>
#include <string_view>
#include <src/misc/cache/lv_cache.h>
#include <settings.h>
#include <lvgl.h>
#include <lvgl_theme.h>
#include <stackchan/stackchan.h>
#include <assets/assets.h>
#include <assets/lang_config.h>
#include <esp_random.h>
#include <hal/hal.h>

using namespace stackchan;
using namespace stackchan::avatar;

#define TAG "StackChanAvatarDisplay"

extern const char ogg_wake_cat_start[] asm("_binary_wake_cat_ogg_start");
extern const char ogg_wake_cat_end[] asm("_binary_wake_cat_ogg_end");
static const std::string_view OGG_WAKE_CAT{
    ogg_wake_cat_start,
    static_cast<size_t>(ogg_wake_cat_end - ogg_wake_cat_start)};

static constexpr int32_t kMouthPatchX      = 128;
static constexpr int32_t kMouthPatchY      = 180;
static constexpr uint64_t kWakeMicDelayUs  = 1600ULL * 1000ULL;  // 1.40s wake_cat.ogg + 200ms echo guard

LV_FONT_DECLARE(BUILTIN_TEXT_FONT);
LV_FONT_DECLARE(BUILTIN_ICON_FONT);
LV_FONT_DECLARE(font_material_symbols_30_4);

// Have to register themes, so the asset apply can update the text font
void StackChanAvatarDisplay::InitializeLcdThemes()
{
    auto text_font       = std::make_shared<LvglBuiltInFont>(&BUILTIN_TEXT_FONT);
    auto icon_font       = std::make_shared<LvglBuiltInFont>(&BUILTIN_ICON_FONT);
    auto large_icon_font = std::make_shared<LvglBuiltInFont>(&font_material_symbols_30_4);

    // light theme
    auto light_theme = new LvglTheme("light");
    light_theme->set_background_color(lv_color_hex(0xFFFFFF));        // rgb(255, 255, 255)
    light_theme->set_text_color(lv_color_hex(0x000000));              // rgb(0, 0, 0)
    light_theme->set_chat_background_color(lv_color_hex(0xE0E0E0));   // rgb(224, 224, 224)
    light_theme->set_user_bubble_color(lv_color_hex(0x00FF00));       // rgb(0, 128, 0)
    light_theme->set_assistant_bubble_color(lv_color_hex(0xDDDDDD));  // rgb(221, 221, 221)
    light_theme->set_system_bubble_color(lv_color_hex(0xFFFFFF));     // rgb(255, 255, 255)
    light_theme->set_system_text_color(lv_color_hex(0x000000));       // rgb(0, 0, 0)
    light_theme->set_border_color(lv_color_hex(0x000000));            // rgb(0, 0, 0)
    light_theme->set_low_battery_color(lv_color_hex(0x000000));       // rgb(0, 0, 0)
    light_theme->set_text_font(text_font);
    light_theme->set_icon_font(icon_font);
    light_theme->set_large_icon_font(large_icon_font);

    // dark theme
    auto dark_theme = new LvglTheme("dark");
    dark_theme->set_background_color(lv_color_hex(0x000000));        // rgb(0, 0, 0)
    dark_theme->set_text_color(lv_color_hex(0xFFFFFF));              // rgb(255, 255, 255)
    dark_theme->set_chat_background_color(lv_color_hex(0x1F1F1F));   // rgb(31, 31, 31)
    dark_theme->set_user_bubble_color(lv_color_hex(0x00FF00));       // rgb(0, 128, 0)
    dark_theme->set_assistant_bubble_color(lv_color_hex(0x222222));  // rgb(34, 34, 34)
    dark_theme->set_system_bubble_color(lv_color_hex(0x000000));     // rgb(0, 0, 0)
    dark_theme->set_system_text_color(lv_color_hex(0xFFFFFF));       // rgb(255, 255, 255)
    dark_theme->set_border_color(lv_color_hex(0xFFFFFF));            // rgb(255, 255, 255)
    dark_theme->set_low_battery_color(lv_color_hex(0xFF0000));       // rgb(255, 0, 0)
    dark_theme->set_text_font(text_font);
    dark_theme->set_icon_font(icon_font);
    dark_theme->set_large_icon_font(large_icon_font);

    auto& theme_manager = LvglThemeManager::GetInstance();
    theme_manager.RegisterTheme("light", light_theme);
    theme_manager.RegisterTheme("dark", dark_theme);
}

StackChanAvatarDisplay::StackChanAvatarDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                                               int width, int height, int offset_x, int offset_y, bool mirror_x,
                                               bool mirror_y, bool swap_xy)
    : LvglDisplay(), panel_io_(panel_io), panel_(panel)
{
    width_  = width;
    height_ = height;

    // Initialize LCD themes
    InitializeLcdThemes();

    // Load theme from settings
    Settings settings("display", false);
    std::string theme_name = settings.GetString("theme", "light");
    current_theme_         = LvglThemeManager::GetInstance().GetTheme(theme_name);

    // Draw white screen
    std::vector<uint16_t> buffer(width_, 0xFFFF);
    for (int y = 0; y < height_; y++) {
        esp_lcd_panel_draw_bitmap(panel_, 0, y, width_, y + 1, buffer.data());
    }

    // Set the display to on
    ESP_LOGI(TAG, "Turning display on");
    {
        esp_err_t __err = esp_lcd_panel_disp_on_off(panel_, true);
        if (__err == ESP_ERR_NOT_SUPPORTED) {
            ESP_LOGW(TAG, "Panel does not support disp_on_off; assuming ON");
        } else {
            ESP_ERROR_CHECK(__err);
        }
    }

    ESP_LOGI(TAG, "Initialize LVGL library");
    lv_init();

#if CONFIG_SPIRAM
    // lv image cache, currently only PNG is supported
    size_t psram_size_mb = esp_psram_get_size() / 1024 / 1024;
    if (psram_size_mb >= 8) {
        lv_image_cache_resize(2 * 1024 * 1024, true);
        ESP_LOGI(TAG, "Use 2MB of PSRAM for image cache");
    } else if (psram_size_mb >= 2) {
        lv_image_cache_resize(512 * 1024, true);
        ESP_LOGI(TAG, "Use 512KB of PSRAM for image cache");
    }
#endif

    ESP_LOGI(TAG, "Initialize LVGL port");
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    // Keep LVGL below audio decode priority on Core 1 so UI redraws never starve Opus playback
    port_cfg.task_priority = 2;
#if CONFIG_SOC_CPU_CORES_NUM > 1
    port_cfg.task_affinity = 1;
#endif
    lvgl_port_init(&port_cfg);

    ESP_LOGI(TAG, "Adding LCD display");
    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle      = panel_io_,
        .panel_handle   = panel_,
        .control_handle = nullptr,
        .buffer_size    = static_cast<uint32_t>(width_ * 20),
        .double_buffer  = false,
        .trans_size     = 0,
        .hres           = static_cast<uint32_t>(width_),
        .vres           = static_cast<uint32_t>(height_),
        .monochrome     = false,
        .rotation =
            {
                .swap_xy  = swap_xy,
                .mirror_x = mirror_x,
                .mirror_y = mirror_y,
            },
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags =
            {
                .buff_dma     = 1,
                .buff_spiram  = 0,
                .sw_rotate    = 0,
                .swap_bytes   = 1,
                .full_refresh = 0,
                .direct_mode  = 0,
            },
    };

    display_ = lvgl_port_add_disp(&display_cfg);
    if (display_ == nullptr) {
        ESP_LOGE(TAG, "Failed to add display");
        return;
    }

    if (offset_x != 0 || offset_y != 0) {
        lv_display_set_offset(display_, offset_x, offset_y);
    }

    // Create a timer to hide the preview image
    esp_timer_create_args_t preview_timer_args = {
        .callback =
            [](void* arg) {
                StackChanAvatarDisplay* display = static_cast<StackChanAvatarDisplay*>(arg);
                display->SetPreviewImage(nullptr);
            },
        .arg                   = this,
        .dispatch_method       = ESP_TIMER_TASK,
        .name                  = "preview_timer",
        .skip_unhandled_events = false,
    };
    esp_timer_create(&preview_timer_args, &preview_timer_);

    esp_timer_create_args_t wake_timer_args = {
        .callback =
            [](void* arg) {
                auto* self = static_cast<StackChanAvatarDisplay*>(arg);
                if (self != nullptr) {
                    self->OnWakeTimerFired();
                }
            },
        .arg                   = this,
        .dispatch_method       = ESP_TIMER_TASK,
        .name                  = "wake_cat_timer",
        .skip_unhandled_events = true,
    };
    esp_timer_create(&wake_timer_args, &wake_timer_);

    // Create boot logo label if not warm boot
    if (GetHAL().getWarmRebootTarget() < 0) {
        ESP_LOGI(TAG, "Create boot logo label");
        Lock();
        {
            uitk::lvgl_cpp::ScreenActive screen;
            screen.setBgColor(lv_color_hex(0x000000));
        }
        GetHAL().bootLogo = std::make_unique<BootLogo>();
        Unlock();
    }

    // Robot will be created later in SetupXiaoZhiUI()
}

StackChanAvatarDisplay::~StackChanAvatarDisplay()
{
    ESP_LOGI(TAG, "Destroying StackChanAvatarDisplay");

    if (preview_timer_ != nullptr) {
        esp_timer_stop(preview_timer_);
        esp_timer_delete(preview_timer_);
    }
    if (wake_timer_ != nullptr) {
        esp_timer_stop(wake_timer_);
        esp_timer_delete(wake_timer_);
        wake_timer_ = nullptr;
    }

    {
        DisplayLockGuard lock(this);
        if (face_anim_timer_ != nullptr) {
            lv_timer_delete(face_anim_timer_);
            face_anim_timer_ = nullptr;
        }
        if (end_btn_ != nullptr) {
            lv_obj_del(end_btn_);
            end_btn_ = nullptr;
        }
        if (thinking_dot_2_ != nullptr) {
            lv_obj_del(thinking_dot_2_);
            thinking_dot_2_ = nullptr;
        }
        if (thinking_dot_1_ != nullptr) {
            lv_obj_del(thinking_dot_1_);
            thinking_dot_1_ = nullptr;
        }
        if (thinking_badge_ != nullptr) {
            lv_obj_del(thinking_badge_);
            thinking_badge_ = nullptr;
        }
        if (status_pill_ != nullptr) {
            lv_obj_del(status_pill_);
            status_pill_ = nullptr;
        }
        if (mouth_patch_img_ != nullptr) {
            lv_obj_del(mouth_patch_img_);
            mouth_patch_img_ = nullptr;
        }
        if (photo_face_img_ != nullptr) {
            lv_obj_del(photo_face_img_);
            photo_face_img_ = nullptr;
        }
        if (preview_image_ != nullptr) {
            lv_obj_del(preview_image_);
            preview_image_ = nullptr;
        }
        if (mouth_patch_ram_buf_ != nullptr) {
            heap_caps_free(mouth_patch_ram_buf_);
            mouth_patch_ram_buf_ = nullptr;
        }
    }

    auto& stackchan = GetStackChan();
    if (stackchan.hasAvatar()) {
        stackchan.resetAvatar();
    }
}

bool StackChanAvatarDisplay::Lock(int timeout_ms)
{
    return lvgl_port_lock(timeout_ms);
}

void StackChanAvatarDisplay::Unlock()
{
    lvgl_port_unlock();
}

lv_disp_t* StackChanAvatarDisplay::GetLvglDisplay()
{
    return display_;
}

#include <hal/board/hal_bridge.h>

void StackChanAvatarDisplay::SetupUI()
{
    // Prevent duplicate calls - if already called, return early
    if (setup_ui_called_) {
        ESP_LOGW(TAG, "SetupUI() called multiple times, skipping duplicate call");
        return;
    }

    Display::SetupUI();  // Mark SetupUI as called

    auto& stackchan = GetStackChan();

    if (stackchan.hasAvatar()) {
        ESP_LOGW(TAG, "Avatar already created");
        return;
    }

    DisplayLockGuard lock(this);

    ESP_LOGI(TAG, "Creating Stack-chan Avatar...");

    auto avatar = std::make_unique<DefaultAvatar>();
    avatar->init(lv_screen_active());
    // Full-screen avatar click disabled so only the dedicated corner button toggles chat cleanly

    stackchan.attachAvatar(std::move(avatar));
    stackchan.addModifier(std::make_unique<BreathModifier>());
    blink_modifier_id_ = stackchan.addModifier(std::make_unique<BlinkModifier>());
    stackchan.addModifier(std::make_unique<HeadPetModifier>());
    stackchan.addModifier(std::make_unique<ImuEventModifier>());

    preview_image_ = lv_image_create(lv_screen_active());
    lv_obj_set_size(preview_image_, 320, 240);
    lv_obj_align(preview_image_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);

    InitPhotoFaceOverlayUnlocked();

    // GetHAL().startStackChanAutoUpdate(24);

    auto config        = hal_bridge::get_xiaozhi_config();
    idle_motion_level_ = config.idleRandomMovementLevel;

    ESP_LOGI(TAG, "Avatar created and started");
}

void StackChanAvatarDisplay::LvglLock()
{
    if (!Lock(30000)) {
        ESP_LOGE("Display", "Failed to lock display");
    }
}

void StackChanAvatarDisplay::LvglUnlock()
{
    Unlock();
}

void StackChanAvatarDisplay::CreateIdleMotionModifier()
{
    auto& stackchan = GetStackChan();

    switch (idle_motion_level_) {
        case 0:
            idle_motion_modifier_id_ = -1;
            return;
        case 1:
            idle_motion_modifier_id_ = stackchan.addModifier(std::make_unique<IdleMotionModifier>(8000, 12000));
            return;
        case 3:
            idle_motion_modifier_id_ = stackchan.addModifier(std::make_unique<IdleMotionModifier>(2000, 4000));
            return;
        case 2:
        default:
            idle_motion_modifier_id_ = stackchan.addModifier(std::make_unique<IdleMotionModifier>());
            return;
    }
}

void StackChanAvatarDisplay::SetEmotion(const char* emotion)
{
    auto& stackchan = GetStackChan();

    if (!stackchan.hasAvatar() || !emotion) {
        return;
    }

    DisplayLockGuard lock(this);

    // ESP_LOGE(TAG, "SetEmotion: %s", emotion);

    auto& avatar = stackchan.avatar();

    // Map emotion string to stackchan::Emotion + 9-face catgirl avatar
    if (strcmp(emotion, "neutral") == 0) {
        avatar.setEmotion(Emotion::Neutral);
        face_emotion_ = FaceEmotion::Neutral;
    } else if (strcmp(emotion, "happy") == 0 || strcmp(emotion, "laughing") == 0 ||
               strcmp(emotion, "loving") == 0 || strcmp(emotion, "excited") == 0 ||
               strcmp(emotion, "kissy") == 0) {
        avatar.setEmotion(Emotion::Happy);
        face_emotion_ = FaceEmotion::Happy;
    } else if (strcmp(emotion, "cool") == 0 || strcmp(emotion, "confident") == 0 ||
               strcmp(emotion, "delicious") == 0 || strcmp(emotion, "silly") == 0) {
        avatar.setEmotion(Emotion::Happy);
        face_emotion_ = FaceEmotion::Cool;
    } else if (strcmp(emotion, "angry") == 0 || strcmp(emotion, "mad") == 0 ||
               strcmp(emotion, "annoyed") == 0) {
        avatar.setEmotion(Emotion::Angry);
        face_emotion_ = FaceEmotion::Angry;
    } else if (strcmp(emotion, "wink") == 0 || strcmp(emotion, "winking") == 0 ||
               strcmp(emotion, "funny") == 0 || strcmp(emotion, "playful") == 0 ||
               strcmp(emotion, "embarrassed") == 0) {
        avatar.setEmotion(Emotion::Happy);
        face_emotion_ = FaceEmotion::Wink;
    } else if (strcmp(emotion, "sad") == 0 || strcmp(emotion, "crying") == 0) {
        avatar.setEmotion(Emotion::Sad);
        face_emotion_ = FaceEmotion::Sad;
    } else if (strcmp(emotion, "sleepy") == 0) {
        avatar.setEmotion(Emotion::Sleepy);
        face_emotion_ = FaceEmotion::Sleepy;
        if (!photo_face_loaded_) {
            avatar.setSpeech("Zzz…");
        }
        is_sleeping_ = true;

        // Stop idle motion
        ESP_LOGW(TAG, "Stop idle motion");
        if (idle_motion_modifier_id_ >= 0) {
            stackchan.removeModifier(idle_motion_modifier_id_);
            idle_motion_modifier_id_ = -1;
            stackchan.removeModifier(idle_expression_modifier_id_);
            idle_expression_modifier_id_ = -1;
        }

        // Return to default pose
        auto& motion = GetStackChan().motion();
        motion.pitchServo().moveWithSpeed(0, 80);

    } else if (strcmp(emotion, "doubtful") == 0 || strcmp(emotion, "thinking") == 0 ||
               strcmp(emotion, "confused") == 0 || strcmp(emotion, "surprised") == 0 ||
               strcmp(emotion, "shocked") == 0) {
        avatar.setEmotion(Emotion::Doubt);
        face_emotion_ = FaceEmotion::Thinking;
    } else {
        ESP_LOGW(TAG, "Unknown emotion: %s, using NEUTRAL", emotion);
        avatar.setEmotion(Emotion::Neutral);
        face_emotion_ = FaceEmotion::Neutral;
    }

    UpdatePhotoFaceFrameUnlocked(GetHAL().millis());
    TriggerEmotionMotionUnlocked(face_emotion_);

    // Resync blink modifier base eye weights
    auto blink_modifier = static_cast<BlinkModifier*>(stackchan.getModifier(blink_modifier_id_));
    if (blink_modifier) {
        blink_modifier->resyncEyeWeights();
    }
}

void StackChanAvatarDisplay::SetChatMessage(const char* role, const char* content)
{
    if (!setup_ui_called_) {
        ESP_LOGW(TAG, "SetChatMessage('%s', '%s') called before SetupUI() - message will be lost!", role, content);
    }

    auto& stackchan = GetStackChan();
    if (!stackchan.hasAvatar()) {
        return;
    }

    // ESP_LOGE(TAG, "SetChatMessage: role=%s, content=%s", role ? role : "null", content ? content : "null");

    DisplayLockGuard lock(this);

    if (role && strcmp(role, "user") == 0 && content && content[0] != '\0') {
        if (chat_ui_state_ == ChatUiState::Listening) {
            chat_ui_state_ = ChatUiState::Thinking;
            UpdateCornerUiUnlocked();
            UpdatePhotoFaceFrameUnlocked(GetHAL().millis());
        }
    } else if (role && strcmp(role, "assistant") == 0 && content && content[0] != '\0') {
        // tts sentence_start fires right as real audio packets begin arriving
        if (chat_ui_state_ == ChatUiState::Thinking || chat_ui_state_ == ChatUiState::Listening) {
            chat_ui_state_        = ChatUiState::Speaking;
            speak_mouth_open_     = true;
            next_speak_toggle_ms_ = GetHAL().millis() + 210;
            // Enable subtle head motion only once real speech audio starts
            if (speaking_modifier_id_ < 0) {
                speaking_modifier_id_ = stackchan.addModifier(std::make_unique<SpeakingModifier>(0, 200, true));
            }
            UpdateCornerUiUnlocked();
            UpdatePhotoFaceFrameUnlocked(GetHAL().millis());
        }
    }

    if (photo_face_loaded_) {
        // Keep full-screen photo avatar unobstructed by text bubbles
        return;
    }

    if (role && strcmp(role, "system") == 0) {
        stackchan.avatar().setSpeech(content);
    } else if (role && strcmp(role, "assistant") == 0) {
        stackchan.avatar().setSpeech(content);
    }
}

void StackChanAvatarDisplay::ClearChatMessages()
{
    auto& stackchan = GetStackChan();
    if (!stackchan.hasAvatar()) {
        return;
    }

    DisplayLockGuard lock(this);

    stackchan.avatar().clearSpeech();

    ESP_LOGI(TAG, "Chat messages cleared");
}

void StackChanAvatarDisplay::SetPreviewImage(std::unique_ptr<LvglImage> image)
{
    DisplayLockGuard lock(this);
    if (preview_image_ == nullptr) {
        return;
    }

    if (image == nullptr) {
        esp_timer_stop(preview_timer_);
        lv_obj_add_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);
        preview_image_cached_.reset();
        return;
    }

    preview_image_cached_ = std::move(image);
    auto img_dsc          = preview_image_cached_->image_dsc();
    // Set image source and show preview image
    lv_image_set_src(preview_image_, img_dsc);
    if (img_dsc->header.w > 0 && img_dsc->header.h > 0) {
        // Scale to fit width
        lv_image_set_scale(preview_image_, 256 * width_ / img_dsc->header.w);
    }

    lv_obj_remove_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(preview_image_);
    esp_timer_stop(preview_timer_);
    ESP_ERROR_CHECK(esp_timer_start_once(preview_timer_, 6000 * 1000));
}

void StackChanAvatarDisplay::UpdateStatusBar(bool update_all)
{
}

void StackChanAvatarDisplay::SetTheme(Theme* theme)
{
    ESP_LOGI(TAG, "SetTheme: %s", theme->name().c_str());

    auto& stackchan = GetStackChan();
    if (!stackchan.hasAvatar()) {
        ESP_LOGE(TAG, "Avatar is invalid");
        return;
    }

    DisplayLockGuard lock(this);

    auto lvgl_theme = static_cast<LvglTheme*>(theme);
    auto text_font  = lvgl_theme->text_font()->font();

    stackchan.avatar().setSpeechTextFont((void*)text_font);
    ui_font_ = text_font;
    if (status_label_ != nullptr && ui_font_ != nullptr) {
        lv_obj_set_style_text_font(status_label_, ui_font_, 0);
    }
    if (end_label_ != nullptr && ui_font_ != nullptr) {
        lv_obj_set_style_text_font(end_label_, ui_font_, 0);
    }
    EnsurePhotoFaceLoadedUnlocked();
    UpdateCornerUiUnlocked();
    UpdatePhotoFaceFrameUnlocked(GetHAL().millis());
}

#include <hal/board/hal_bridge.h>
static bool _is_xiaozhi_ready = false;
static bool _is_xiaozhi_idle  = false;
bool hal_bridge::is_xiaozhi_ready()
{
    return _is_xiaozhi_ready;
}
bool hal_bridge::is_xiaozhi_idle()
{
    return _is_xiaozhi_idle;
}

void StackChanAvatarDisplay::SetStatus(const char* status)
{
    // ESP_LOGE(TAG, "SetStatus: %s", status);

    auto& stackchan = GetStackChan();
    if (!stackchan.hasAvatar()) {
        ESP_LOGE(TAG, "Avatar is invalid");
        return;
    }

    auto& avatar = stackchan.avatar();
    auto& motion = stackchan.motion();

    DisplayLockGuard lock(this);

    bool is_idle      = false;
    bool is_listening = false;

    bool need_close_after_abort = false;

    if (strcmp(status, Lang::Strings::LISTENING) == 0) {
        CancelWakeGreetingUnlocked();
        if (speaking_modifier_id_ >= 0) {
            stackchan.removeModifier(speaking_modifier_id_);
            avatar.mouth().setWeight(0);
            speaking_modifier_id_ = -1;
        }

        if (pending_end_chat_) {
            // User tapped "结束" during Speaking/Thinking/Connecting; now in Listening, close channel cleanly.
            pending_end_chat_      = false;
            need_close_after_abort = true;
        }

        chat_ui_state_ = ChatUiState::Listening;
        face_emotion_  = FaceEmotion::Neutral;
        is_sleeping_   = false;
        GetHAL().setRgbColor(0, 0, 50, 0);
        GetHAL().refreshRgb();

    } else if (strcmp(status, Lang::Strings::STANDBY) == 0) {
        _is_xiaozhi_ready = true;
        pending_end_chat_ = false;
        CancelWakeGreetingUnlocked();

        if (speaking_modifier_id_ >= 0) {
            stackchan.removeModifier(speaking_modifier_id_);
            avatar.mouth().setWeight(0);
            speaking_modifier_id_ = -1;
        }

        is_idle        = true;
        chat_ui_state_ = ChatUiState::Standby;
        if (!is_sleeping_) {
            face_emotion_ = FaceEmotion::Neutral;
        }

        GetHAL().setRgbColor(0, 0, 0, 0);
        GetHAL().refreshRgb();

    } else if (strcmp(status, Lang::Strings::SPEAKING) == 0) {
        CancelWakeGreetingUnlocked();
        // Server sends tts start before LLM/MCP/TTS audio actually arrives;
        // stay in Thinking (and hold off SpeakingModifier head motion) until
        // sentence_start (SetChatMessage("assistant", ...)) delivers audio.
        if (chat_ui_state_ != ChatUiState::Speaking) {
            chat_ui_state_ = ChatUiState::Thinking;
        }
        is_sleeping_ = false;

        GetHAL().setRgbColor(0, 0, 0, 50);
        GetHAL().refreshRgb();
    } else {
        if (!photo_face_loaded_) {
            avatar.setSpeech(status);
        }
    }

    if (is_idle) {
        // Start idle motion
        ESP_LOGW(TAG, "Start idle motion");
        if (idle_motion_modifier_id_ < 0) {
            if (idle_motion_level_ > 0) {
                CreateIdleMotionModifier();
            }
            idle_expression_modifier_id_ = stackchan.addModifier(std::make_unique<IdleExpressionModifier>());
        }

        _is_xiaozhi_idle = true;
    } else {
        // Stop idle motion
        ESP_LOGW(TAG, "Stop idle motion");
        if (idle_motion_modifier_id_ >= 0) {
            stackchan.removeModifier(idle_motion_modifier_id_);
            idle_motion_modifier_id_ = -1;
            stackchan.removeModifier(idle_expression_modifier_id_);
            idle_expression_modifier_id_ = -1;
        }

        // if (!is_listening) {
        //     // Return to default pose
        //     motion.pitchServo().moveWithSpeed(200, 350);
        //     motion.yawServo().moveWithSpeed(0, 350);
        // }

        _is_xiaozhi_idle = false;
    }

    // Clear sleep state
    if (is_sleeping_) {
        avatar.setSpeech("");
    }

    EnsurePhotoFaceLoadedUnlocked();
    UpdateCornerUiUnlocked();
    UpdatePhotoFaceFrameUnlocked(GetHAL().millis());

    if (need_close_after_abort && hal_bridge::is_xiaozhi_ready()) {
        hal_bridge::toggle_xiaozhi_chat_state();
    }
}

void StackChanAvatarDisplay::ShowNotification(const char* notification, int duration_ms)
{
}

void StackChanAvatarDisplay::InitPhotoFaceOverlayUnlocked()
{
    lv_obj_t* scr = lv_screen_active();
    ui_font_      = &BUILTIN_TEXT_FONT;

    // Layer 0: Full-screen 320x240 photo face (non-clickable so only the dedicated corner button toggles chat)
    photo_face_img_ = lv_image_create(scr);
    lv_obj_set_size(photo_face_img_, width_, height_);
    lv_obj_align(photo_face_img_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_remove_flag(photo_face_img_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(photo_face_img_, LV_OBJ_FLAG_HIDDEN);

    // Layer 0.5: Tiny PSRAM-cached mouth patch (64x40) for zero-stutter lip-sync
    mouth_patch_img_ = lv_image_create(scr);
    lv_obj_set_pos(mouth_patch_img_, kMouthPatchX, kMouthPatchY);
    lv_obj_remove_flag(mouth_patch_img_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(mouth_patch_img_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(mouth_patch_img_, LV_OBJ_FLAG_HIDDEN);

    // Layer 1 (Top-Left): Dark translucent status pill (dot + Chinese label)
    status_pill_ = lv_obj_create(scr);
    lv_obj_set_size(status_pill_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(status_pill_, LV_ALIGN_TOP_LEFT, 8, 8);
    lv_obj_remove_flag(status_pill_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(status_pill_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(status_pill_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status_pill_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0x141824), 0);
    lv_obj_set_style_bg_opa(status_pill_, 185, 0);
    lv_obj_set_style_border_width(status_pill_, 0, 0);
    lv_obj_set_style_radius(status_pill_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_left(status_pill_, 10, 0);
    lv_obj_set_style_pad_right(status_pill_, 12, 0);
    lv_obj_set_style_pad_top(status_pill_, 4, 0);
    lv_obj_set_style_pad_bottom(status_pill_, 4, 0);
    lv_obj_set_style_pad_column(status_pill_, 6, 0);
    lv_obj_add_flag(status_pill_, LV_OBJ_FLAG_HIDDEN);

    status_dot_ = lv_obj_create(status_pill_);
    lv_obj_set_size(status_dot_, 8, 8);
    lv_obj_remove_flag(status_dot_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_border_width(status_dot_, 0, 0);
    lv_obj_set_style_radius(status_dot_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(status_dot_, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_bg_opa(status_dot_, LV_OPA_COVER, 0);

    status_label_ = lv_label_create(status_pill_);
    lv_label_set_text(status_label_, "摸鱼ing");
    lv_obj_set_style_text_color(status_label_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(status_label_, ui_font_, 0);

    // Layer 1 (Top-Right): Comic thought cloud shown only during Thinking state
    thinking_badge_ = lv_obj_create(scr);
    lv_obj_set_size(thinking_badge_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(thinking_badge_, LV_ALIGN_TOP_RIGHT, -10, 8);
    lv_obj_remove_flag(thinking_badge_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(thinking_badge_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(thinking_badge_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(thinking_badge_, 235, 0);
    lv_obj_set_style_border_width(thinking_badge_, 0, 0);
    lv_obj_set_style_radius(thinking_badge_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_left(thinking_badge_, 10, 0);
    lv_obj_set_style_pad_right(thinking_badge_, 10, 0);
    lv_obj_set_style_pad_top(thinking_badge_, 3, 0);
    lv_obj_set_style_pad_bottom(thinking_badge_, 3, 0);
    lv_obj_add_flag(thinking_badge_, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* think_lbl = lv_label_create(thinking_badge_);
    lv_label_set_text(think_lbl, "... ?");
    lv_obj_set_style_text_color(think_lbl, lv_color_hex(0x2B2F42), 0);
    lv_obj_set_style_text_font(think_lbl, &lv_font_montserrat_16, 0);

    thinking_dot_1_ = lv_obj_create(scr);
    lv_obj_set_size(thinking_dot_1_, 9, 9);
    lv_obj_align(thinking_dot_1_, LV_ALIGN_TOP_RIGHT, -46, 36);
    lv_obj_remove_flag(thinking_dot_1_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(thinking_dot_1_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(thinking_dot_1_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(thinking_dot_1_, 230, 0);
    lv_obj_set_style_border_width(thinking_dot_1_, 0, 0);
    lv_obj_set_style_radius(thinking_dot_1_, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_flag(thinking_dot_1_, LV_OBJ_FLAG_HIDDEN);

    thinking_dot_2_ = lv_obj_create(scr);
    lv_obj_set_size(thinking_dot_2_, 6, 6);
    lv_obj_align(thinking_dot_2_, LV_ALIGN_TOP_RIGHT, -55, 45);
    lv_obj_remove_flag(thinking_dot_2_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(thinking_dot_2_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(thinking_dot_2_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(thinking_dot_2_, 215, 0);
    lv_obj_set_style_border_width(thinking_dot_2_, 0, 0);
    lv_obj_set_style_radius(thinking_dot_2_, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_flag(thinking_dot_2_, LV_OBJ_FLAG_HIDDEN);

    // Layer 1 (Bottom-Left): Dedicated "叫醒喵" / "结束" button with fixed min-width & generous touch area
    end_btn_ = lv_obj_create(scr);
    lv_obj_set_size(end_btn_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(end_btn_, 88, 0);
    lv_obj_align(end_btn_, LV_ALIGN_BOTTOM_LEFT, 10, -10);
    lv_obj_remove_flag(end_btn_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(end_btn_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(end_btn_, 18);
    lv_obj_set_style_bg_color(end_btn_, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_bg_opa(end_btn_, 210, 0);
    lv_obj_set_style_bg_opa(end_btn_, 255, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(end_btn_, 0, 0);
    lv_obj_set_style_radius(end_btn_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_left(end_btn_, 14, 0);
    lv_obj_set_style_pad_right(end_btn_, 14, 0);
    lv_obj_set_style_pad_top(end_btn_, 7, 0);
    lv_obj_set_style_pad_bottom(end_btn_, 7, 0);
    lv_obj_add_event_cb(end_btn_, EndButtonClickCb, LV_EVENT_CLICKED, this);
    lv_obj_add_flag(end_btn_, LV_OBJ_FLAG_HIDDEN);

    end_label_ = lv_label_create(end_btn_);
    lv_label_set_text(end_label_, "叫醒喵");
    lv_obj_center(end_label_);
    lv_obj_set_style_text_color(end_label_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(end_label_, ui_font_, 0);

    EnsurePhotoFaceLoadedUnlocked();
    UpdateCornerUiUnlocked();

    next_blink_ms_   = GetHAL().millis() + 2600 + (esp_random() % 2200);
    face_anim_timer_ = lv_timer_create(PhotoFaceAnimTimerCb, 60, this);
}

bool StackChanAvatarDisplay::EnsurePhotoFaceLoadedUnlocked()
{
    if (photo_face_loaded_) {
        return true;
    }
    if (photo_face_img_ == nullptr) {
        return false;
    }

    auto neutral = assets::get_image("face_neutral.bin");
    if (neutral.data == nullptr) {
        return false;
    }

    static constexpr const char* kFaceFiles[static_cast<size_t>(FaceId::Count)] = {
        "face_neutral.bin",
        "face_blink.bin",
        "face_speaking.bin",
        "face_happy.bin",
        "face_thinking.bin",
        "face_sad.bin",
        "face_cool.bin",
        "face_angry.bin",
        "face_wink.bin",
    };

    face_imgs_[static_cast<size_t>(FaceId::Neutral)] = neutral;
    for (size_t i = 1; i < static_cast<size_t>(FaceId::Count); ++i) {
        auto img      = assets::get_image(kFaceFiles[i]);
        face_imgs_[i] = (img.data != nullptr) ? img : neutral;
    }

    // Copy tiny 64x40 mouth patch into PSRAM once so speaking lip-sync does zero SPI Flash reads
    auto mouth = assets::get_image("face_mouth_open.bin");
    if (mouth.data != nullptr && mouth.data_size > 0 && mouth_patch_img_ != nullptr) {
        mouth_patch_dsc_ = mouth;
        uint8_t* buf     = static_cast<uint8_t*>(
            heap_caps_malloc(mouth.data_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (buf == nullptr) {
            buf = static_cast<uint8_t*>(heap_caps_malloc(mouth.data_size, MALLOC_CAP_8BIT));
        }
        if (buf != nullptr) {
            std::memcpy(buf, mouth.data, mouth.data_size);
            mouth_patch_ram_buf_   = buf;
            mouth_patch_dsc_.data  = buf;
        }
        lv_image_set_src(mouth_patch_img_, &mouth_patch_dsc_);
        lv_obj_set_size(mouth_patch_img_, mouth_patch_dsc_.header.w, mouth_patch_dsc_.header.h);
        lv_obj_add_flag(mouth_patch_img_, LV_OBJ_FLAG_HIDDEN);
        mouth_patch_loaded_ = true;
        ESP_LOGI(TAG, "Mouth patch cached (%u bytes, %s)", static_cast<unsigned>(mouth.data_size),
                 mouth_patch_ram_buf_ ? "RAM" : "flash");
    }

    photo_face_loaded_ = true;
    active_face_       = FaceId::Neutral;
    lv_image_set_src(photo_face_img_, &face_imgs_[static_cast<size_t>(FaceId::Neutral)]);
    lv_obj_remove_flag(photo_face_img_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(status_pill_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(end_btn_, LV_OBJ_FLAG_HIDDEN);

    // Ensure clean stacking order: photo face -> mouth patch -> corner pills -> preview image
    lv_obj_move_foreground(photo_face_img_);
    if (mouth_patch_img_ != nullptr) {
        lv_obj_move_foreground(mouth_patch_img_);
    }
    lv_obj_move_foreground(status_pill_);
    lv_obj_move_foreground(thinking_badge_);
    lv_obj_move_foreground(thinking_dot_1_);
    lv_obj_move_foreground(thinking_dot_2_);
    lv_obj_move_foreground(end_btn_);
    if (preview_image_ != nullptr) {
        lv_obj_move_foreground(preview_image_);
    }

    ESP_LOGI(TAG, "Custom 320x240 9-face photo avatar loaded successfully");
    return true;
}

void StackChanAvatarDisplay::SetPhotoFaceUnlocked(FaceId face)
{
    if (!photo_face_loaded_ || photo_face_img_ == nullptr) {
        return;
    }
    if (active_face_ == face) {
        return;
    }
    active_face_ = face;
    lv_image_set_src(photo_face_img_, &face_imgs_[static_cast<size_t>(face)]);
}

void StackChanAvatarDisplay::SetMouthPatchVisibleUnlocked(bool visible)
{
    if (!mouth_patch_loaded_ || mouth_patch_img_ == nullptr) {
        return;
    }
    const bool currently_hidden = lv_obj_has_flag(mouth_patch_img_, LV_OBJ_FLAG_HIDDEN);
    if (visible && currently_hidden) {
        lv_obj_remove_flag(mouth_patch_img_, LV_OBJ_FLAG_HIDDEN);
    } else if (!visible && !currently_hidden) {
        lv_obj_add_flag(mouth_patch_img_, LV_OBJ_FLAG_HIDDEN);
    }
}

void StackChanAvatarDisplay::UpdateCornerUiUnlocked()
{
    if (!photo_face_loaded_ || status_pill_ == nullptr) {
        return;
    }

    uint32_t dot_hex = 0x38BDF8;
    const char* text = "摸鱼ing";
    bool show_think  = false;

    if (wake_greeting_active_) {
        dot_hex = 0x3B82F6;
        text    = "说话中";
    } else {
        switch (chat_ui_state_) {
            case ChatUiState::Listening:
                dot_hex = 0xFF4D4F;
                text    = "我在听";
                break;
            case ChatUiState::Thinking:
                dot_hex    = 0xFAAD14;
                text       = "思考中";
                show_think = true;
                break;
            case ChatUiState::Speaking:
                dot_hex = 0x3B82F6;
                text    = "说话中";
                break;
            case ChatUiState::Standby:
                dot_hex = 0x38BDF8;
                text    = "摸鱼ing";
                break;
            case ChatUiState::Connecting:
            default:
                dot_hex = 0x94A3B8;
                text    = "连接中";
                break;
        }
    }

    lv_obj_set_style_bg_color(status_dot_, lv_color_hex(dot_hex), 0);
    lv_label_set_text(status_label_, text);

    if (end_btn_ != nullptr && end_label_ != nullptr) {
        if (chat_ui_state_ == ChatUiState::Connecting) {
            lv_obj_add_flag(end_btn_, LV_OBJ_FLAG_HIDDEN);
        } else if (chat_ui_state_ == ChatUiState::Standby && !wake_greeting_active_) {
            lv_obj_remove_flag(end_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(end_label_, "叫醒喵");
            lv_obj_set_style_bg_color(end_btn_, lv_color_hex(0x2563EB), 0);
            lv_obj_set_style_bg_opa(end_btn_, 220, 0);
        } else {
            lv_obj_remove_flag(end_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(end_label_, "结束");
            lv_obj_set_style_bg_color(end_btn_, lv_color_hex(0x1E293B), 0);
            lv_obj_set_style_bg_opa(end_btn_, 200, 0);
        }
    }

    if (show_think) {
        lv_obj_remove_flag(thinking_badge_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(thinking_dot_1_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(thinking_dot_2_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(thinking_badge_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(thinking_dot_1_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(thinking_dot_2_, LV_OBJ_FLAG_HIDDEN);
    }
}

void StackChanAvatarDisplay::UpdatePhotoFaceFrameUnlocked(uint32_t now_ms)
{
    if (!photo_face_loaded_) {
        return;
    }

    if (is_sleeping_ || face_emotion_ == FaceEmotion::Sleepy) {
        SetMouthPatchVisibleUnlocked(false);
        SetPhotoFaceUnlocked(FaceId::Blink);
        return;
    }

    // Local 0.1s wake greeting ("叫本喵什么事") uses lightweight mouth patch
    if (wake_greeting_active_) {
        SetPhotoFaceUnlocked(FaceId::Neutral);
        if (now_ms >= next_speak_toggle_ms_) {
            speak_mouth_open_     = !speak_mouth_open_;
            next_speak_toggle_ms_ = now_ms + 190 + (esp_random() % 70);
        }
        if (mouth_patch_loaded_) {
            SetMouthPatchVisibleUnlocked(speak_mouth_open_);
        } else {
            SetPhotoFaceUnlocked(speak_mouth_open_ ? FaceId::Speaking : FaceId::Neutral);
        }
        return;
    }

    if (chat_ui_state_ == ChatUiState::Thinking) {
        SetMouthPatchVisibleUnlocked(false);
        SetPhotoFaceUnlocked(FaceId::Thinking);
        return;
    }

    auto resolve_emotion_face = [this]() -> FaceId {
        switch (face_emotion_) {
            case FaceEmotion::Happy:
                return FaceId::Happy;
            case FaceEmotion::Sad:
                return FaceId::Sad;
            case FaceEmotion::Cool:
                return FaceId::Cool;
            case FaceEmotion::Angry:
                return FaceId::Angry;
            case FaceEmotion::Wink:
                return FaceId::Wink;
            case FaceEmotion::Thinking:
                return FaceId::Thinking;
            default:
                return FaceId::Neutral;
        }
    };

    if (chat_ui_state_ == ChatUiState::Speaking) {
        const FaceId emo_face = resolve_emotion_face();
        if (emo_face != FaceId::Neutral) {
            SetMouthPatchVisibleUnlocked(false);
            SetPhotoFaceUnlocked(emo_face);
            return;
        }
        // Neutral/weather speaking: keep 320x240 neutral face static and toggle 5KB PSRAM mouth patch only
        if (now_ms >= next_speak_toggle_ms_) {
            speak_mouth_open_     = !speak_mouth_open_;
            next_speak_toggle_ms_ = now_ms + 200 + (esp_random() % 80);
        }
        if (mouth_patch_loaded_) {
            SetPhotoFaceUnlocked(FaceId::Neutral);
            SetMouthPatchVisibleUnlocked(speak_mouth_open_);
        } else {
            SetPhotoFaceUnlocked(speak_mouth_open_ ? FaceId::Speaking : FaceId::Neutral);
        }
        return;
    }

    // Standby / Listening: hide speaking mouth patch; show explicit emotion or natural blink
    SetMouthPatchVisibleUnlocked(false);
    const FaceId emo_face = resolve_emotion_face();
    if (emo_face != FaceId::Neutral) {
        SetPhotoFaceUnlocked(emo_face);
        return;
    }

    if (is_blinking_) {
        if (now_ms >= blink_end_ms_) {
            is_blinking_ = false;
            if (pending_extra_blinks_ > 0) {
                --pending_extra_blinks_;
                next_blink_ms_ = now_ms + 95;
            } else {
                next_blink_ms_ = now_ms + 2600 + (esp_random() % 2600);
            }
            SetPhotoFaceUnlocked(FaceId::Neutral);
        } else {
            SetPhotoFaceUnlocked(FaceId::Blink);
        }
    } else if (now_ms >= next_blink_ms_) {
        is_blinking_  = true;
        blink_end_ms_ = now_ms + 135;
        if (pending_extra_blinks_ == 0 && (esp_random() % 100) < 22) {
            pending_extra_blinks_ = 1;
        }
        SetPhotoFaceUnlocked(FaceId::Blink);
    } else {
        SetPhotoFaceUnlocked(FaceId::Neutral);
    }
}

void StackChanAvatarDisplay::TriggerEmotionMotionUnlocked(FaceEmotion emotion)
{
    if (emotion == FaceEmotion::Neutral || emotion == FaceEmotion::Sleepy) {
        return;
    }
    const uint32_t now = GetHAL().millis();
    if (last_emotion_motion_ms_ != 0 && now - last_emotion_motion_ms_ < 1500) {
        return;
    }

    auto& motion = GetStackChan().motion();
    if (motion.isMoving() || motion.isModifyLocked()) {
        return;
    }

    last_emotion_motion_ms_ = now;
    switch (emotion) {
        case FaceEmotion::Happy:
            motion.moveWithSpeed((esp_random() % 2) ? 90 : -90, 160, 220);
            break;
        case FaceEmotion::Cool:
            // Smug chin-up + slight side glance
            motion.moveWithSpeed(110, 200, 200);
            break;
        case FaceEmotion::Angry:
            // Tsundere hmph turn-away
            motion.moveWithSpeed(-160, 70, 260);
            break;
        case FaceEmotion::Wink:
            // Playful cheeky tilt
            motion.moveWithSpeed(140, 120, 220);
            break;
        case FaceEmotion::Sad:
            // Droopy head down
            motion.moveWithSpeed(0, -30, 140);
            break;
        case FaceEmotion::Thinking:
            // Curious slight angle
            motion.moveWithSpeed(-100, 110, 170);
            break;
        default:
            break;
    }
}

void StackChanAvatarDisplay::TriggerWakeGreetingUnlocked()
{
    if (wake_greeting_active_ || chat_ui_state_ != ChatUiState::Standby) {
        return;
    }
    const uint32_t now      = GetHAL().millis();
    wake_greeting_active_   = true;
    wake_greeting_start_ms_ = now;
    pending_end_chat_       = false;
    face_emotion_           = FaceEmotion::Neutral;
    speak_mouth_open_       = true;
    next_speak_toggle_ms_   = now + 190;

    // Stop idle sway so wake nod is clean
    auto& stackchan = GetStackChan();
    if (idle_motion_modifier_id_ >= 0) {
        stackchan.removeModifier(idle_motion_modifier_id_);
        idle_motion_modifier_id_ = -1;
        stackchan.removeModifier(idle_expression_modifier_id_);
        idle_expression_modifier_id_ = -1;
    }
    auto& motion = stackchan.motion();
    if (!motion.isMoving() && !motion.isModifyLocked()) {
        motion.moveWithSpeed(0, 170, 260);
    }

    UpdateCornerUiUnlocked();
    UpdatePhotoFaceFrameUnlocked(now);

    hal_bridge::app_play_sound(OGG_WAKE_CAT);
    if (wake_timer_ != nullptr) {
        esp_timer_stop(wake_timer_);
        esp_timer_start_once(wake_timer_, kWakeMicDelayUs);
    } else {
        wake_greeting_active_ = false;
        hal_bridge::toggle_xiaozhi_chat_state();
    }
}

void StackChanAvatarDisplay::CancelWakeGreetingUnlocked()
{
    if (wake_timer_ != nullptr) {
        esp_timer_stop(wake_timer_);
    }
    if (wake_greeting_active_) {
        wake_greeting_active_ = false;
        SetMouthPatchVisibleUnlocked(false);
    }
}

void StackChanAvatarDisplay::OnWakeTimerFired()
{
    bool should_open_mic = false;
    {
        DisplayLockGuard lock(this);
        if (wake_greeting_active_ && chat_ui_state_ == ChatUiState::Standby) {
            wake_greeting_active_ = false;
            SetMouthPatchVisibleUnlocked(false);
            should_open_mic = true;
        }
    }
    if (should_open_mic && hal_bridge::is_xiaozhi_ready()) {
        hal_bridge::toggle_xiaozhi_chat_state();
    }
}

void StackChanAvatarDisplay::OnPhotoFaceAnimTick()
{
    if (!photo_face_loaded_) {
        if (EnsurePhotoFaceLoadedUnlocked()) {
            UpdateCornerUiUnlocked();
        } else {
            return;
        }
    }
    UpdatePhotoFaceFrameUnlocked(GetHAL().millis());
}

void StackChanAvatarDisplay::PhotoFaceAnimTimerCb(lv_timer_t* timer)
{
    auto* self = static_cast<StackChanAvatarDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->OnPhotoFaceAnimTick();
    }
}

void StackChanAvatarDisplay::EndButtonClickCb(lv_event_t* e)
{
    auto* self = static_cast<StackChanAvatarDisplay*>(lv_event_get_user_data(e));
    if (self == nullptr) {
        return;
    }
    const uint32_t now = GetHAL().millis();
    if (self->last_ui_click_ms_ != 0 && now - self->last_ui_click_ms_ < 700) {
        return;
    }
    if (!hal_bridge::is_xiaozhi_ready() || self->chat_ui_state_ == ChatUiState::Connecting) {
        return;
    }

    if (self->chat_ui_state_ == ChatUiState::Standby && !self->wake_greeting_active_) {
        self->last_ui_click_ms_ = now;
        self->TriggerWakeGreetingUnlocked();
        return;
    }

    if (self->wake_greeting_active_) {
        // Guard first 500ms against capacitive touch bounce accidentally cancelling wake greeting
        if (now - self->wake_greeting_start_ms_ < 500) {
            return;
        }
        self->last_ui_click_ms_ = now;
        self->pending_end_chat_ = false;
        self->CancelWakeGreetingUnlocked();
        self->UpdateCornerUiUnlocked();
        self->UpdatePhotoFaceFrameUnlocked(now);
        return;
    }

    self->last_ui_click_ms_ = now;
    if (self->chat_ui_state_ == ChatUiState::Listening) {
        // Listening -> ToggleChatState immediately closes audio channel & returns to Standby
        self->pending_end_chat_ = false;
        hal_bridge::toggle_xiaozhi_chat_state();
    } else {
        // Speaking / Thinking -> first ToggleChatState aborts TTS into Listening;
        // pending_end_chat_ then closes the audio channel immediately on SetStatus(LISTENING)
        self->pending_end_chat_ = true;
        hal_bridge::toggle_xiaozhi_chat_state();
    }
}
