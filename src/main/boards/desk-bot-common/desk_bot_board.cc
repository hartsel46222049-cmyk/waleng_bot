#include "application.h"
#include "button.h"
#include "calibration_server.h"
#include "codecs/dummy_audio_codec.h"
#include "config.h"
#include "head_controller.h"
#include "wifi_board.h"

#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>

#define TAG "DeskBot"

// Desk "head" robot shared by the ESP32-C3 and ESP32-S3 variants: two SG90
// servos (pan + tilt), two IR follow sensors, a touch pad and an OLED face.
// Pins and target come from each variant's config.h. The basic version has no
// microphone or speaker yet, so a dummy codec keeps the app running.
//
// BOOT button:
//   click        -> enter Wi-Fi config (while starting) / toggle chat
//   double-click -> toggle zero mode (servos hold still at center)
//   long press   -> reboot into the JT_CAT calibration hotspot
class DeskBotBoard : public WifiBoard {
private:
    Button boot_button_;
    HeadController* head_ = nullptr;
    bool calibration_mode_ = false;

    void InitializeButtons() {
        // In calibration mode, leave the button unbound. The long-press that
        // rebooted us here is often still held, and the release would otherwise
        // fall through to OnClick -> EnterWifiConfigMode while the device state
        // is still "starting", disturbing the JT_CAT hotspot. Power-cycle to
        // leave calibration.
        if (calibration_mode_) {
            return;
        }
        boot_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
            app.ToggleChatState();
        });
        // Double-click: toggle zero mode (hold still at center for assembly).
        boot_button_.OnDoubleClick([this]() {
            if (head_ != nullptr) {
                head_->ToggleZeroMode();
            }
        });
        // Long press: reboot into the on-demand calibration hotspot (JT_CAT).
        boot_button_.OnLongPress([]() {
            CalibrationServer::RequestAndReboot();
        });
    }

public:
    DeskBotBoard() : boot_button_(BOOT_BUTTON_GPIO) {
        // Servo current spikes can brown out the board; make that visible.
        esp_reset_reason_t reason = esp_reset_reason();
        static const char* const kReasons[] = {
            "unknown", "power-on", "external pin", "software", "panic", "interrupt watchdog",
            "task watchdog", "other watchdog", "deep sleep", "BROWNOUT (power dip)", "SDIO",
        };
        static const char* reason_text =
            reason < sizeof(kReasons) / sizeof(kReasons[0]) ? kReasons[reason] : "other";
        static int reason_code = reason;
        ESP_LOGW(TAG, "Reset reason: %s (%d)", reason_text, reason_code);
        // Repeat it a few seconds later: early boot lines are often lost while
        // the USB serial port re-enumerates after a reset.
        esp_timer_create_args_t args = {};
        args.callback = [](void*) {
            ESP_LOGW(TAG, "Reset reason (repeat): %s (%d)", reason_text, reason_code);
        };
        args.name = "reset_reason";
        esp_timer_handle_t timer = nullptr;
        if (esp_timer_create(&args, &timer) == ESP_OK) {
            esp_timer_start_once(timer, 3 * 1000 * 1000);
        }

        calibration_mode_ = CalibrationServer::ConsumeRequest();
        InitializeButtons();
        if (calibration_mode_) {
            ESP_LOGW(TAG, "Booting into calibration mode (hold BOOT again, or power-cycle, to exit)");
        } else {
            head_ = new HeadController();
        }
    }

    // In calibration mode, take over Wi-Fi ourselves (soft-AP + web page) and
    // never start the normal Wi-Fi manager, so the two can't conflict.
    virtual void StartNetwork() override {
        if (calibration_mode_) {
            static CalibrationServer server;
            server.Start();
            return;
        }
        WifiBoard::StartNetwork();
    }

    virtual AudioCodec* GetAudioCodec() override {
        // Placeholder until a microphone/speaker is added.
        static DummyAudioCodec audio_codec(AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE);
        return &audio_codec;
    }
};

DECLARE_BOARD(DeskBotBoard);
