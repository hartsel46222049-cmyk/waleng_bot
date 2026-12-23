#ifndef _ANGLE_SERVO_H_
#define _ANGLE_SERVO_H_

#include <driver/gpio.h>
#include <driver/ledc.h>

// Drives a standard 180-degree positional hobby servo such as the SG90.
// Angles are relative to a calibrated center: 0 = center, positive = the
// board's logical "forward" direction (right for pan, up for tilt).
class AngleServo {
public:
    AngleServo(gpio_num_t gpio, ledc_channel_t channel, float center_deg, bool invert);

    // Moves immediately to `angle` degrees from center. The servo's own
    // motor does the motion; smooth animation is done by calling this often.
    // Re-energizes the servo if it was Release()d. Redundant writes (same pulse)
    // are skipped so a settled, released servo stays off.
    void SetAngle(float angle);
    float angle() const { return angle_; }

    // Stops the PWM pulse train so the servo goes limp (no holding torque).
    // Use once the head has reached its pose: a servo that is never held against
    // an end stop can never sit stalled drawing locked-rotor current. The next
    // SetAngle() re-energizes it. angle() still reports the last commanded pose.
    void Release();
    bool attached() const { return attached_; }

    // Configures the shared 50 Hz LEDC timer. Call once before creating servos.
    static void InitTimer();

private:
    void WritePulseUs(float pulse_us);

    ledc_channel_t channel_;
    float center_deg_;
    bool invert_;
    float angle_ = 0.0f;
    uint32_t current_duty_ = 0;
    bool attached_ = false;
};

#endif  // _ANGLE_SERVO_H_
