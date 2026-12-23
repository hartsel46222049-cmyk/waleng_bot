#ifndef _HEAD_CONTROLLER_H_
#define _HEAD_CONTROLLER_H_

#include "angle_servo.h"
#include "face.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <atomic>

// Owns the pan/tilt servos, the two IR sensors and the touch pad, and runs the
// head behavior on its own task. Ported from the original "waleng_robot"
// firmware: the head FOLLOWS a nearby hand rather than dodging it.
//   - right sensor blocked -> turns toward the right and keeps tracking
//   - left sensor blocked   -> turns toward the left and keeps tracking
//   - touch, or one side only -> looks up while held
//   - all clear              -> eases smoothly back to center and level
// Following is a non-blocking per-loop step so it reacts continuously while a
// hand is held. MCP gesture commands (nod/shake/etc.) still run as eased
// animations for when voice is added.
class HeadController {
public:
    HeadController();

    enum class Command {
        kLookLeft,
        kLookRight,
        kLookUp,
        kLookDown,
        kCenter,
        kNod,
        kShake,
        kLookAround,
        kHappy,
        kSetAngle,
        kToggleZeroMode,
    };

    // Thread-safe: may be called from any task (e.g. an MCP tool callback).
    // `pan`/`tilt` are only used by kSetAngle.
    bool Post(Command command, int pan = 0, int tilt = 0);
    void SetAutoFollow(bool enabled) { auto_follow_ = enabled; }
    void ToggleZeroMode() { Post(Command::kToggleZeroMode); }

private:
    struct Request {
        Command command;
        int pan;
        int tilt;
    };

    // A debounced active-low or active-high digital sensor (IR module, touch pad).
    struct DigitalSensor {
        gpio_num_t gpio = GPIO_NUM_NC;
        int active_level = 0;
        TickType_t debounce = 0;
        TickType_t active_since = 0;
        bool raw_active = false;

        bool Update(TickType_t now);
    };

    enum class Ease {
        kInOut,    // Slow start, slow stop
        kOutBack,  // Fast start, slight overshoot, springs back (cute settle)
    };

    static void TaskEntry(void* arg);
    void Loop();
    void HandleRequest(const Request& request);

    // Animates both axes from the current pose to (pan, tilt) degrees over
    // `duration_ms`. Targets are clamped to the configured range. Blocks the
    // head task only.
    void MoveTo(float pan, float tilt, int duration_ms, Ease ease = Ease::kInOut);
    void Pause(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

    // One non-blocking follow step toward the pose implied by the sensors.
    void FollowStep(bool left, bool right, bool touch);

    // Relaxes (Release()s) the servos once the head has held a turned/raised pose
    // for a while with no further motion, so a servo is never left stalled against
    // an end stop. Keeps holding near center (no droop there).
    void MaybeRelease(TickType_t now);

    // Picks the eye expression from the current pose and inputs (redraws only
    // when it changes).
    void UpdateFace(bool left, bool right, bool touch);

    // Gesture moves (driven by MCP tools / boot greeting)
    void ReturnToCenter();
    void Nod();
    void Shake();
    void LookAround();
    void CuriousTilt();
    void Happy();
    void IdleAction();
    void ScheduleNextIdle(TickType_t now);

    // Added behaviors: boot greeting, sleep clock, and richer reactions.
    void BootGreeting();       // Wake-up animation shown once at power-up
    void WakeUp();             // Leave sleep: blink + small stretch
    void GoToSleep();          // Yawn, go slack, start showing the clock
    void UpdateScreensaver(TickType_t now);  // Animated sleep screen (bouncing face)
    void SurprisedReact();     // Both hands detected: startled lean-back + dodge

    void RegisterMcpTools();

    AngleServo pan_;
    AngleServo tilt_;
    Face face_;
    DigitalSensor left_sensor_;
    DigitalSensor right_sensor_;
    DigitalSensor touch_sensor_;
    QueueHandle_t command_queue_ = nullptr;

    bool zero_mode_ = false;  // Holding still at center for calibration
    bool following_ = false;  // Head is off center because it is tracking a hand
    float distress_ = 0.0f;   // 0..1 aggrieved level; fades in/out on touch
    TickType_t next_idle_ = 0;
    TickType_t last_move_tick_ = 0;  // When a servo pose last changed (for MaybeRelease)
    // Sleep clock + interaction state.
    bool asleep_ = false;                 // Showing the clock, servos slack
    TickType_t last_activity_tick_ = 0;   // Last IR/touch/command, for the sleep timeout
    TickType_t clock_blink_tick_ = 0;     // Frame timer for the sleep screensaver
    bool clock_colon_ = true;             // (unused; kept for an optional clock)
    // Bouncing-face screensaver state (sleep mode).
    float scr_x_ = 64.0f, scr_y_ = 32.0f;
    float scr_vx_ = 2.0f, scr_vy_ = 1.5f;
    int scr_frame_ = 0;
    // Resting-neutral "low-res refresh" eye flicker.
    int scan_step_ = -1;          // -1 idle; 0..kScanSteps while flickering
    TickType_t next_scan_ = 0;    // when the next flicker may start
    bool touch_prev_ = false;             // Touch edge tracking (quick-tap vs hold)
    TickType_t touch_start_ = 0;
    bool prev_left_ = false;              // IR edge tracking for the quick-wave combo
    bool prev_right_ = false;
    int ir_pulses_ = 0;
    TickType_t ir_window_start_ = 0;
    TickType_t both_cooldown_ = 0;        // Cooldown for the both-hands surprise
    std::atomic<bool> auto_follow_{true};
};

#endif  // _HEAD_CONTROLLER_H_
