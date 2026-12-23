#include "angle_servo.h"

#include "config.h"

#include <esp_log.h>

#define TAG "AngleServo"

namespace {
constexpr ledc_timer_t kServoTimer = LEDC_TIMER_0;
constexpr ledc_mode_t kServoMode = LEDC_LOW_SPEED_MODE;  // ESP32-C3 has low speed only
constexpr ledc_timer_bit_t kServoResolution = LEDC_TIMER_14_BIT;
constexpr uint32_t kServoFrequencyHz = 50;
constexpr float kServoPeriodUs = 1000000.0f / kServoFrequencyHz;
}  // namespace

void AngleServo::InitTimer() {
    ledc_timer_config_t timer_config = {};
    timer_config.speed_mode = kServoMode;
    timer_config.duty_resolution = kServoResolution;
    timer_config.timer_num = kServoTimer;
    timer_config.freq_hz = kServoFrequencyHz;
    timer_config.clk_cfg = LEDC_AUTO_CLK;
    ESP_ERROR_CHECK(ledc_timer_config(&timer_config));
}

AngleServo::AngleServo(gpio_num_t gpio, ledc_channel_t channel, float center_deg, bool invert)
    : channel_(channel), center_deg_(center_deg), invert_(invert) {
    ledc_channel_config_t channel_config = {};
    channel_config.gpio_num = gpio;
    channel_config.speed_mode = kServoMode;
    channel_config.channel = channel_;
    channel_config.intr_type = LEDC_INTR_DISABLE;
    channel_config.timer_sel = kServoTimer;
    channel_config.duty = 0;
    channel_config.hpoint = 0;
    ESP_ERROR_CHECK(ledc_channel_config(&channel_config));
    // Start slack: duty is 0, so the servo is not driven yet. The owner energizes
    // the servos one at a time via SetAngle() (soft start) so two servos' startup
    // currents don't stack into a brown-out spike. angle() reports center (0)
    // until the first SetAngle().
}

void AngleServo::SetAngle(float angle) {
    angle_ = angle;
    float absolute = center_deg_ + (invert_ ? -angle : angle);
    if (absolute < 0.0f) {
        absolute = 0.0f;
    } else if (absolute > 180.0f) {
        absolute = 180.0f;
    }
    float pulse = SERVO_MIN_PULSE_US +
                  (SERVO_MAX_PULSE_US - SERVO_MIN_PULSE_US) * absolute / 180.0f;
    WritePulseUs(pulse);
}

void AngleServo::WritePulseUs(float pulse_us) {
    uint32_t max_duty = (1u << kServoResolution) - 1;
    uint32_t duty = static_cast<uint32_t>(pulse_us * max_duty / kServoPeriodUs);
    // Skip a write that changes nothing, so a servo that reached its pose and
    // was Release()d is not silently re-energized by repeated same-angle calls.
    if (attached_ && duty == current_duty_) {
        return;
    }
    ESP_ERROR_CHECK(ledc_set_duty(kServoMode, channel_, duty));
    ESP_ERROR_CHECK(ledc_update_duty(kServoMode, channel_));
    current_duty_ = duty;
    attached_ = true;
}

void AngleServo::Release() {
    if (!attached_) {
        return;
    }
    // Drop the duty to 0: the LEDC output stays low, the servo stops driving and
    // goes slack. A slack servo cannot sit stalled against an end stop pulling
    // locked-rotor current. The next SetAngle() writes a fresh duty and the
    // servo takes hold again.
    ESP_ERROR_CHECK(ledc_set_duty(kServoMode, channel_, 0));
    ESP_ERROR_CHECK(ledc_update_duty(kServoMode, channel_));
    attached_ = false;
}
