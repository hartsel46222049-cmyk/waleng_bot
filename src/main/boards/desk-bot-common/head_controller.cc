#include "head_controller.h"

#include "calibration_server.h"
#include "config.h"
#include "mcp_server.h"

#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_random.h>

#include <cmath>
#include <cstdlib>
#include <ctime>
#include <string>

#define TAG "HeadController"

namespace {
constexpr int kLoopPeriodMs = 20;
constexpr int kFrameMs = 20;  // One servo update per PWM period
constexpr int kCommandQueueLength = 4;
constexpr uint32_t kTaskStackSize = 4096;
constexpr UBaseType_t kTaskPriority = 2;
constexpr float kPi = 3.14159265f;
// Anti-stall: once the head has held a turned/raised pose this long with no new
// motion, cut the servo PWM so it goes slack instead of fighting an end stop.
constexpr int kDetachIdleMs = 900;
constexpr float kRestDeg = 8.0f;  // Keep holding when this close to center (no droop)
// Soft start: wait this long after energizing the first servo before energizing
// the second at boot, so their inrush/startup currents don't overlap into a
// brown-out spike.
constexpr int kServoStaggerMs = 300;
// Resting-neutral eye "refresh" flicker: how many frames one flicker lasts (loop
// runs every 20 ms, so ~7 frames ~= 140 ms), scrolling the scan-line pattern.
constexpr int kScanSteps = 7;

// The calibration saved by the JT_CAT web page (or config.h defaults). Loaded
// once at boot; used for the servo centers and the follow/clamp range.
const CalibrationServer::Calibration& Cal() {
    static CalibrationServer::Calibration cal = CalibrationServer::Load();
    return cal;
}

AngleServo MakePanServo() {
    AngleServo::InitTimer();
    return AngleServo(SERVO_PAN_GPIO, LEDC_CHANNEL_0, Cal().pan_center, SERVO_PAN_INVERT);
}

AngleServo MakeTiltServo() {
    return AngleServo(SERVO_TILT_GPIO, LEDC_CHANNEL_1, Cal().tilt_center, SERVO_TILT_INVERT);
}

// Pulls the line toward its idle (inactive) level so an unplugged or floating
// module reads as "not triggered": pull-up for active-low IR, pull-down for
// active-high touch.
void ConfigureSensorInput(gpio_num_t gpio, int active_level) {
    if (gpio == GPIO_NUM_NC) {
        return;
    }
    gpio_config_t config = {};
    config.pin_bit_mask = 1ULL << gpio;
    config.mode = GPIO_MODE_INPUT;
    config.pull_up_en = active_level == 0 ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
    config.pull_down_en = active_level == 0 ? GPIO_PULLDOWN_DISABLE : GPIO_PULLDOWN_ENABLE;
    config.intr_type = GPIO_INTR_DISABLE;
    ESP_ERROR_CHECK(gpio_config(&config));
}

// Moves `value` toward `target` by at most `step`.
float StepToward(float value, float target, float step) {
    if (value < target) {
        return value + step < target ? value + step : target;
    }
    return value - step > target ? value - step : target;
}

// Uniform random integer in [min, max].
int RandomRange(int min, int max) {
    if (max <= min) {
        return min;
    }
    return min + static_cast<int>(esp_random() % static_cast<uint32_t>(max - min + 1));
}

// Scales a value by a random factor in [80%, 120%] so no two moves match.
int Jitter(int value) {
    return value * RandomRange(80, 120) / 100;
}

float Clamp(float value, float min, float max) {
    return value < min ? min : (value > max ? max : value);
}

// Follow/clamp bounds are relative to the calibrated center (degrees).
float PanMinRel() { return Cal().pan_min - Cal().pan_center; }
float PanMaxRel() { return Cal().pan_max - Cal().pan_center; }
float TiltMinRel() { return Cal().tilt_min - Cal().tilt_center; }
float TiltMaxRel() { return Cal().tilt_max - Cal().tilt_center; }

float ClampPan(float pan) {
    return Clamp(pan, PanMinRel(), PanMaxRel());
}

float ClampTilt(float tilt) {
    return Clamp(tilt, TiltMinRel(), TiltMaxRel());
}
}  // namespace

bool HeadController::DigitalSensor::Update(TickType_t now) {
    if (gpio == GPIO_NUM_NC) {
        return false;
    }
    bool active = gpio_get_level(gpio) == active_level;
    if (active && !raw_active) {
        active_since = now;
    }
    raw_active = active;
    return active && (now - active_since) >= debounce;
}

HeadController::HeadController()
    : pan_(MakePanServo()),
      tilt_(MakeTiltServo()) {
    // Local time zone for the sleep clock (see CLOCK_TZ in config.h).
    setenv("TZ", CLOCK_TZ, 1);
    tzset();
    left_sensor_ = {IR_LEFT_GPIO, IR_ACTIVE_LEVEL, pdMS_TO_TICKS(IR_DEBOUNCE_MS)};
    right_sensor_ = {IR_RIGHT_GPIO, IR_ACTIVE_LEVEL, pdMS_TO_TICKS(IR_DEBOUNCE_MS)};
    touch_sensor_ = {TOUCH_GPIO, TOUCH_ACTIVE_LEVEL, pdMS_TO_TICKS(TOUCH_DEBOUNCE_MS)};
    ConfigureSensorInput(IR_LEFT_GPIO, IR_ACTIVE_LEVEL);
    ConfigureSensorInput(IR_RIGHT_GPIO, IR_ACTIVE_LEVEL);
    ConfigureSensorInput(TOUCH_GPIO, TOUCH_ACTIVE_LEVEL);

    face_.Init(DISPLAY_I2C_SDA_PIN, DISPLAY_I2C_SCL_PIN, DISPLAY_I2C_ADDR, DISPLAY_MIRROR_X,
               DISPLAY_MIRROR_Y);

    command_queue_ = xQueueCreate(kCommandQueueLength, sizeof(Request));
    configASSERT(command_queue_ != nullptr);

    RegisterMcpTools();
    ScheduleNextIdle(xTaskGetTickCount());

    BaseType_t ok = xTaskCreate(TaskEntry, "head_ctrl", kTaskStackSize, this, kTaskPriority,
                                nullptr);
    configASSERT(ok == pdPASS);
    ESP_LOGI(TAG, "Head controller started (pan %d, tilt %d, IR L %d / R %d, touch %d)",
             SERVO_PAN_GPIO, SERVO_TILT_GPIO, IR_LEFT_GPIO, IR_RIGHT_GPIO, TOUCH_GPIO);
}

bool HeadController::Post(Command command, int pan, int tilt) {
    Request request = {command, pan, tilt};
    return xQueueSend(command_queue_, &request, 0) == pdTRUE;
}

void HeadController::TaskEntry(void* arg) {
    static_cast<HeadController*>(arg)->Loop();
}

void HeadController::Loop() {
    // On every power-up, drive both servos to the calibrated center so the head
    // always starts from a known, centered pose -- but energize them ONE AT A TIME
    // (soft start). Two SG90s slewing to center simultaneously stack their
    // inrush/startup current into a spike big enough to brown out a weak 5V rail;
    // driving pan, letting it settle, then tilt roughly halves that peak.
    pan_.SetAngle(0.0f);
    Pause(kServoStaggerMs);
    tilt_.SetAngle(0.0f);
    last_move_tick_ = xTaskGetTickCount();
    Pause(700);

    zero_mode_ = HEAD_START_IN_ZERO_MODE;
    if (zero_mode_) {
        ESP_LOGI(TAG, "Zero mode: holding at center (hold BOOT ~2 s to exit)");
        face_.Show(Face::Expression::kSleep);
    } else {
        BootGreeting();  // Wake-up animation + greeting instead of a bare neutral face
    }
    last_activity_tick_ = xTaskGetTickCount();

    while (true) {
        Request request;
        if (xQueueReceive(command_queue_, &request, pdMS_TO_TICKS(kLoopPeriodMs)) == pdTRUE) {
            if (asleep_) {
                WakeUp();
            }
            HandleRequest(request);
            ScheduleNextIdle(xTaskGetTickCount());
            last_activity_tick_ = xTaskGetTickCount();
            continue;
        }
        if (zero_mode_) {
            UpdateFace(false, false, false);  // Sleepy eyes while held at center
            continue;  // Hold still: ignore sensors and idle moves
        }

        TickType_t now = xTaskGetTickCount();
        bool left = left_sensor_.Update(now);
        bool right = right_sensor_.Update(now);
        bool touch = touch_sensor_.Update(now);
        bool activity = left || right || touch;

        // Asleep: show the clock; any interaction wakes the robot.
        if (asleep_) {
            if (activity) {
                WakeUp();
                last_activity_tick_ = xTaskGetTickCount();
            } else {
                UpdateScreensaver(now);
            }
            continue;
        }

        if (activity || following_) {
            last_activity_tick_ = now;
        }

        // Touch gesture: a quick tap is affection (love + nod); a long hold is
        // being bothered (sad fade, then angry).
        if (touch && !touch_prev_) {
            touch_start_ = now;
        }
        bool quick_tap = !touch && touch_prev_ &&
                         static_cast<int32_t>(now - touch_start_) <
                             static_cast<int32_t>(pdMS_TO_TICKS(500));
        touch_prev_ = touch;
        if (quick_tap) {
            face_.Show(Face::Expression::kLove);
            Nod();
            distress_ = 0.0f;
            face_.Show(Face::Expression::kNeutral);
            last_activity_tick_ = now;
            continue;
        }
        bool sad_touch = touch && static_cast<int32_t>(now - touch_start_) >=
                                      static_cast<int32_t>(pdMS_TO_TICKS(500));
        bool long_touch = touch && static_cast<int32_t>(now - touch_start_) >=
                                       static_cast<int32_t>(pdMS_TO_TICKS(3000));

        // Quick back-and-forth waving at the IR sensors -> excited star eyes.
        bool l_edge = left && !prev_left_;
        bool r_edge = right && !prev_right_;
        prev_left_ = left;
        prev_right_ = right;
        if (l_edge || r_edge) {
            if (static_cast<int32_t>(now - ir_window_start_) >
                static_cast<int32_t>(pdMS_TO_TICKS(2000))) {
                ir_window_start_ = now;
                ir_pulses_ = 0;
            }
            if (++ir_pulses_ >= 4) {
                ir_pulses_ = 0;
                face_.Show(Face::Expression::kStar);
                Happy();
                face_.Show(Face::Expression::kNeutral);
                last_activity_tick_ = now;
                continue;
            }
        }

        // Both sensors blocked at once (hands on both sides) -> startled reaction.
        if (left && right && static_cast<int32_t>(now - both_cooldown_) >= 0) {
            both_cooldown_ = now + pdMS_TO_TICKS(4000);
            SurprisedReact();
            last_activity_tick_ = now;
            continue;
        }

        MaybeRelease(now);  // Slacken servos that have sat at a turned pose too long

        bool resting = !left && !right && !touch && !following_ && !long_touch &&
                       distress_ <= 0.01f;
        if (long_touch) {
            scan_step_ = -1;
            face_.Show(Face::Expression::kAngry);
        } else if (resting && scan_step_ >= 0) {
            // Mid-flicker: scroll the low-res scan lines across the eyes.
            face_.ShowNeutralScan(scan_step_);
            if (++scan_step_ > kScanSteps) {
                scan_step_ = -1;
                next_scan_ = now + pdMS_TO_TICKS(RandomRange(2500, 5000));
                face_.Show(Face::Expression::kNeutral);  // settle back to a clean face
            }
        } else {
            scan_step_ = -1;
            UpdateFace(left, right, sad_touch);
            // While resting on a plain neutral face, fire a quick refresh flicker now
            // and then.
            if (resting && static_cast<int32_t>(now - next_scan_) >= 0) {
                scan_step_ = 0;
            }
        }

        // Follow: one non-blocking step toward the pose the sensors ask for.
        // Keep stepping after the hand leaves (`following_`) so the head eases
        // all the way back to center instead of stopping partway.
        if (auto_follow_ && (left || right || touch || following_)) {
            if (activity) {
                ScheduleNextIdle(now);
            }
            FollowStep(left, right, touch);
            continue;
        }

        // Nothing going on: after the timeout, doze off and show the clock.
        if (HEAD_SLEEP_TIMEOUT_MS > 0 &&
            static_cast<int32_t>(now - last_activity_tick_) >=
                static_cast<int32_t>(pdMS_TO_TICKS(HEAD_SLEEP_TIMEOUT_MS))) {
            GoToSleep();
            continue;
        }

        if (HEAD_IDLE_ENABLE && static_cast<int32_t>(now - next_idle_) >= 0) {  // Wrap-safe
            IdleAction();
            ScheduleNextIdle(xTaskGetTickCount());
        }
    }
}

void HeadController::HandleRequest(const Request& request) {
    if (request.command == Command::kToggleZeroMode) {
        zero_mode_ = !zero_mode_;
        following_ = false;
        if (zero_mode_) {
            ESP_LOGI(TAG, "Zero mode ON: holding at center (servo angle %d / %d)",
                     SERVO_PAN_CENTER_DEG, SERVO_TILT_CENTER_DEG);
            MoveTo(0, 0, 400);
        } else {
            ESP_LOGI(TAG, "Zero mode OFF: back to normal");
            Happy();
        }
        return;
    }
    if (zero_mode_) {
        return;  // Ignore other moves until zero mode is turned off
    }
    // A manual move cancels follow and stays where it was put.
    following_ = false;
    float pan = pan_.angle();
    float tilt = tilt_.angle();
    switch (request.command) {
        case Command::kLookLeft:
            MoveTo(pan - HEAD_STEP_PAN_DEG, tilt, 450);
            break;
        case Command::kLookRight:
            MoveTo(pan + HEAD_STEP_PAN_DEG, tilt, 450);
            break;
        case Command::kLookUp:
            MoveTo(pan, tilt + HEAD_STEP_TILT_DEG, 350);
            break;
        case Command::kLookDown:
            MoveTo(pan, tilt - HEAD_STEP_TILT_DEG, 350);
            break;
        case Command::kCenter:
            ReturnToCenter();
            break;
        case Command::kNod:
            Nod();
            break;
        case Command::kShake:
            Shake();
            face_.Show(Face::Expression::kDizzy);  // giddy for a moment after shaking
            Pause(900);
            face_.Show(Face::Expression::kNeutral);
            break;
        case Command::kLookAround:
            LookAround();
            break;
        case Command::kHappy:
            Happy();
            break;
        case Command::kSetAngle: {
            float distance = std::fabs(request.pan - pan) + std::fabs(request.tilt - tilt);
            int duration = static_cast<int>(distance * 8);  // ~125 deg/s, unhurried
            MoveTo(request.pan, request.tilt, duration < 250 ? 250 : duration);
            break;
        }
        case Command::kToggleZeroMode:
            break;  // Handled above

    }
}

void HeadController::MoveTo(float pan, float tilt, int duration_ms, Ease ease) {
    float start_pan = pan_.angle();
    float start_tilt = tilt_.angle();
    float end_pan = ClampPan(pan);
    float end_tilt = ClampTilt(tilt);

    int frames = duration_ms / kFrameMs;
    if (frames < 1) {
        frames = 1;
    }
    for (int i = 1; i <= frames; ++i) {
        float t = static_cast<float>(i) / frames;
        float k;
        if (ease == Ease::kOutBack) {
            // Overshoots by ~5% of the move, then springs back into place.
            constexpr float c1 = 1.0f;
            constexpr float c3 = c1 + 1.0f;
            float u = t - 1.0f;
            k = 1.0f + c3 * u * u * u + c1 * u * u;
        } else {
            k = 0.5f - 0.5f * std::cos(kPi * t);
        }
        // Clamp only the pose actually sent so an overshoot near the limit
        // cannot push the servo past its range.
        pan_.SetAngle(ClampPan(start_pan + (end_pan - start_pan) * k));
        tilt_.SetAngle(ClampTilt(start_tilt + (end_tilt - start_tilt) * k));
        vTaskDelay(pdMS_TO_TICKS(kFrameMs));
    }
    pan_.SetAngle(end_pan);
    tilt_.SetAngle(end_tilt);
    last_move_tick_ = xTaskGetTickCount();
}

void HeadController::FollowStep(bool left, bool right, bool touch) {
    // Pan: turn toward the blocked side by a bounded amount (not the full end
    // stop), so a held or stuck sensor cannot drive the servo into a stall. Both
    // sides or neither -> ease back to center. (+ is the board's "right".)
    int dir = (right ? 1 : 0) - (left ? 1 : 0);
    float look = static_cast<float>(HEAD_FOLLOW_PAN_DEG);
    float pan_target = dir > 0 ? look : (dir < 0 ? -look : 0.0f);
    float pan_speed = dir != 0 ? HEAD_FOLLOW_PAN_SPEED_DEG : HEAD_FOLLOW_RETURN_SPEED_DEG;
    float pan = ClampPan(StepToward(pan_.angle(), pan_target, pan_speed));

    // Tilt: look up while touched, or while exactly one side is blocked.
    bool one_side = left != right;
    float tilt_target = (touch || one_side) ? static_cast<float>(HEAD_TOUCH_RAISE_DEG) : 0.0f;
    float tilt = ClampTilt(StepToward(tilt_.angle(), tilt_target, HEAD_TILT_SPEED_DEG));

    // Only write when the pose actually changes, so a head that has reached its
    // target can be slackened by MaybeRelease and stay off (no re-energizing).
    if (pan != pan_.angle() || tilt != tilt_.angle()) {
        pan_.SetAngle(pan);
        tilt_.SetAngle(tilt);
        last_move_tick_ = xTaskGetTickCount();
    }

    // Keep following until the hand is gone AND the head has settled home.
    following_ = left || right || touch || std::fabs(pan) > 0.1f || std::fabs(tilt) > 0.1f;
}

void HeadController::MaybeRelease(TickType_t now) {
    // Zero mode deliberately holds center for assembly; never slacken there.
    if (zero_mode_) {
        return;
    }
    if (static_cast<int32_t>(now - last_move_tick_) < pdMS_TO_TICKS(kDetachIdleMs)) {
        return;
    }
    // Only relax a head that is actually turned/raised. Near center the servo is
    // not stalled, so keep holding so the head stays level instead of drooping.
    if (std::fabs(pan_.angle()) > kRestDeg) {
        pan_.Release();
    }
    if (std::fabs(tilt_.angle()) > kRestDeg) {
        tilt_.Release();
    }
}

void HeadController::ReturnToCenter() {
    MoveTo(0, 0, 450);
    following_ = false;
}

void HeadController::UpdateFace(bool left, bool right, bool touch) {
    if (zero_mode_) {
        distress_ = 0.0f;
        face_.Show(Face::Expression::kSleep);
        return;
    }
    // Touch makes the robot slowly look aggrieved ("委屈巴巴"); releasing fades
    // it back even more slowly, instead of snapping between faces.
    distress_ += touch ? 0.02f : -0.012f;
    if (distress_ > 1.0f) {
        distress_ = 1.0f;
    }
    if (distress_ < 0.0f) {
        distress_ = 0.0f;
    }
    if (distress_ > 0.99f) {
        face_.Show(Face::Expression::kCry);  // peak upset: a full cry
        return;
    }
    if (distress_ > 0.01f) {
        int level = static_cast<int>(distress_ * 100.0f);
        face_.ShowSad(level / 8 * 8);  // quantize so it redraws ~12 times
        return;
    }
    // Not distressed: look toward the hand at a sensor, else by head pose, so
    // the pupils ease back to center as the head returns.
    Face::Expression expression;
    if (right && !left) {
        expression = Face::Expression::kLookRight;
    } else if (left && !right) {
        expression = Face::Expression::kLookLeft;
    } else {
        float pan = pan_.angle();
        if (pan > 12.0f) {
            expression = Face::Expression::kLookRight;
        } else if (pan < -12.0f) {
            expression = Face::Expression::kLookLeft;
        } else {
            expression = Face::Expression::kNeutral;
        }
    }
    face_.Show(expression);
}

void HeadController::Nod() {
    float pan = pan_.angle();
    float tilt = tilt_.angle();
    for (int i = 0; i < 2; ++i) {
        MoveTo(pan, tilt - Jitter(12), 160);
        MoveTo(pan, tilt + 3, 160);
    }
    MoveTo(pan, tilt, 150);
}

void HeadController::Shake() {
    // Shakes around the current direction, getting smaller like a real "no".
    float origin = pan_.angle();
    float tilt = tilt_.angle();
    const int amplitudes[] = {20, 15, 10};
    for (int amplitude : amplitudes) {
        MoveTo(origin - amplitude, tilt, 120);
        MoveTo(origin + amplitude, tilt, 160);
    }
    MoveTo(origin, tilt, 120);
}

void HeadController::LookAround() {
    int side = RandomRange(0, 1) ? 1 : -1;
    MoveTo(side * Jitter(40), 5, Jitter(700));
    Pause(Jitter(600));
    MoveTo(-side * Jitter(40), 5, Jitter(1000));
    Pause(Jitter(600));
    MoveTo(0, 0, 600);
}

void HeadController::CuriousTilt() {
    int side = RandomRange(0, 1) ? 1 : -1;
    MoveTo(side * Jitter(15), -Jitter(10), 400);
    Pause(Jitter(900));
    MoveTo(0, 0, 400);
}

void HeadController::Happy() {
    // Quick little wiggle, like a happy shiver.
    MoveTo(0, 6, 150);
    for (int i = 0; i < 2; ++i) {
        MoveTo(12, 6, 100);
        MoveTo(-12, 6, 130);
    }
    MoveTo(0, 0, 200);
}

void HeadController::IdleAction() {
    switch (RandomRange(0, 5)) {
        case 0:
            ESP_LOGI(TAG, "Idle: looking around");
            face_.Show(Face::Expression::kStar);
            LookAround();
            face_.Show(Face::Expression::kNeutral);
            break;
        case 1:
            ESP_LOGI(TAG, "Idle: curious tilt");
            CuriousTilt();
            break;
        case 2:
            ESP_LOGI(TAG, "Idle: nod");
            Nod();
            break;
        case 3:
            ESP_LOGI(TAG, "Idle: wink");
            face_.Show(Face::Expression::kWink);
            MoveTo(8, 2, 250);
            MoveTo(0, 0, 250);
            face_.Show(Face::Expression::kNeutral);
            break;
        case 4:
            ESP_LOGI(TAG, "Idle: yawn");
            face_.Show(Face::Expression::kYawn);
            Pause(700);
            face_.Show(Face::Expression::kNeutral);
            break;
        default:
            ESP_LOGI(TAG, "Idle: happy wiggle");
            Happy();
            break;
    }
}

void HeadController::BootGreeting() {
    // A short wake-up: sleepy eyes -> blink -> look around -> happy wiggle.
    face_.Show(Face::Expression::kSleep);
    Pause(250);
    face_.Show(Face::Expression::kBlink);
    Pause(150);
    face_.Show(Face::Expression::kNeutral);
    MoveTo(18, 3, 350);
    MoveTo(-18, 3, 450);
    MoveTo(0, 0, 350);
    Happy();
    face_.Show(Face::Expression::kNeutral);
}

void HeadController::WakeUp() {
    asleep_ = false;
    face_.Show(Face::Expression::kBlink);
    Pause(120);
    face_.Show(Face::Expression::kNeutral);
    MoveTo(0, 5, 200);  // small stretch
    MoveTo(0, 0, 200);
    last_activity_tick_ = xTaskGetTickCount();
}

void HeadController::GoToSleep() {
    ESP_LOGI(TAG, "Sleeping: showing the clock (any touch/IR wakes me)");
    MoveTo(0, 0, 300);                     // return level first
    face_.Show(Face::Expression::kYawn);   // yawn before dozing off
    Pause(700);
    pan_.Release();                        // go slack: no holding current while asleep
    tilt_.Release();
    asleep_ = true;
    // Start the bouncing-face screensaver from center with a random direction.
    scr_x_ = 64.0f;
    scr_y_ = 32.0f;
    scr_vx_ = (esp_random() & 1) ? 2.0f : -2.0f;
    scr_vy_ = (esp_random() & 1) ? 1.5f : -1.5f;
    scr_frame_ = 0;
    clock_blink_tick_ = xTaskGetTickCount();
    face_.ShowBouncer(static_cast<int>(scr_x_), static_cast<int>(scr_y_), false, 0);
}

void HeadController::UpdateScreensaver(TickType_t now) {
    // ~15 fps: advance only every ~66 ms so the I2C flush keeps up.
    if (static_cast<int32_t>(now - clock_blink_tick_) <
        static_cast<int32_t>(pdMS_TO_TICKS(66))) {
        return;
    }
    clock_blink_tick_ = now;
    ++scr_frame_;
    scr_x_ += scr_vx_;
    scr_y_ += scr_vy_;
    const float kMinX = 20.0f, kMaxX = 108.0f, kMinY = 16.0f, kMaxY = 50.0f;
    if (scr_x_ < kMinX) { scr_x_ = kMinX; scr_vx_ = -scr_vx_; }
    if (scr_x_ > kMaxX) { scr_x_ = kMaxX; scr_vx_ = -scr_vx_; }
    if (scr_y_ < kMinY) { scr_y_ = kMinY; scr_vy_ = -scr_vy_; }
    if (scr_y_ > kMaxY) { scr_y_ = kMaxY; scr_vy_ = -scr_vy_; }
    bool blink = (scr_frame_ % 40) < 2;   // an occasional blink
    int zphase = (scr_frame_ / 6) % 3;    // Zzz rising animation
    face_.ShowBouncer(static_cast<int>(scr_x_), static_cast<int>(scr_y_), blink, zphase);
}

void HeadController::SurprisedReact() {
    face_.Show(Face::Expression::kSurprised);
    MoveTo(0, static_cast<float>(HEAD_TILT_UP_LIMIT_DEG), 180, Ease::kOutBack);  // lean back
    MoveTo(-16, 8, 120);  // quick dodge left
    MoveTo(16, 8, 150);   // ...and right
    MoveTo(0, 0, 220);
    face_.Show(Face::Expression::kNeutral);
}

void HeadController::ScheduleNextIdle(TickType_t now) {
    next_idle_ = now + pdMS_TO_TICKS(RandomRange(HEAD_IDLE_MIN_MS, HEAD_IDLE_MAX_MS));
}

void HeadController::RegisterMcpTools() {
    auto& mcp_server = McpServer::GetInstance();

    mcp_server.AddTool(
        "self.head.move",
        "Move the robot's head. action: left, right, up, down, center (one step or back to "
        "center), or a gesture: nod (yes), shake (no), look_around, happy (cute wiggle).",
        PropertyList({Property("action", kPropertyTypeString)}),
        [this](const PropertyList& properties) -> ReturnValue {
            auto action = properties["action"].value<std::string>();
            Command command;
            if (action == "left") {
                command = Command::kLookLeft;
            } else if (action == "right") {
                command = Command::kLookRight;
            } else if (action == "up") {
                command = Command::kLookUp;
            } else if (action == "down") {
                command = Command::kLookDown;
            } else if (action == "center") {
                command = Command::kCenter;
            } else if (action == "nod") {
                command = Command::kNod;
            } else if (action == "shake") {
                command = Command::kShake;
            } else if (action == "look_around") {
                command = Command::kLookAround;
            } else if (action == "happy") {
                command = Command::kHappy;
            } else {
                return std::string("{\"success\": false, \"message\": \"Unknown action\"}");
            }
            if (!Post(command)) {
                return std::string("{\"success\": false, \"message\": \"Head is busy\"}");
            }
            return true;
        });

    mcp_server.AddTool(
        "self.head.set_angle",
        "Turn the robot's head to an exact pose. pan: degrees, negative = left, positive = "
        "right. tilt: degrees, negative = down, positive = up.",
        PropertyList({Property("pan", kPropertyTypeInteger, 0, -HEAD_PAN_LIMIT_DEG,
                               HEAD_PAN_LIMIT_DEG),
                      Property("tilt", kPropertyTypeInteger, 0, -HEAD_TILT_DOWN_LIMIT_DEG,
                               HEAD_TILT_UP_LIMIT_DEG)}),
        [this](const PropertyList& properties) -> ReturnValue {
            if (!Post(Command::kSetAngle, properties["pan"].value<int>(),
                      properties["tilt"].value<int>())) {
                return std::string("{\"success\": false, \"message\": \"Head is busy\"}");
            }
            return true;
        });

    mcp_server.AddTool(
        "self.head.set_auto_follow",
        "Enable or disable automatically turning the head to follow a hand that the IR sensors "
        "detect nearby (and looking up when touched).",
        PropertyList({Property("enabled", kPropertyTypeBoolean)}),
        [this](const PropertyList& properties) -> ReturnValue {
            SetAutoFollow(properties["enabled"].value<bool>());
            return true;
        });
}
