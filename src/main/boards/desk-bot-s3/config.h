#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>

// Target: ESP32-S3 (the original "waleng_robot" hardware). Pins match that
// board's wiring so the reverse-engineered build drops straight onto it:
//
//   GPIO12 <- IR left OUT        GPIO38 -> pan (yaw) servo signal
//   GPIO13 <- IR right OUT       GPIO39 -> tilt (pitch) servo signal
//   GPIO11 <- touch pad OUT      GPIO9  -- OLED SDA   GPIO10 -- OLED SCL
//   GPIO0  -- BOOT button (gestures: config / zero / calibration)
//
// Power the servos from 5V and share GND with the board. Do NOT power servos
// from 3V3. A 1000 uF cap across the servo supply helps with brown-outs.

// ---------------------------------------------------------------------------
// Audio: the basic version has no microphone or speaker. A dummy codec keeps
// the application running; replace it when audio hardware is added.
// ---------------------------------------------------------------------------
#define AUDIO_INPUT_SAMPLE_RATE  16000
#define AUDIO_OUTPUT_SAMPLE_RATE 16000

// ---------------------------------------------------------------------------
// Buttons / LED
// ---------------------------------------------------------------------------
#define BOOT_BUTTON_GPIO GPIO_NUM_0
#define BUILTIN_LED_GPIO GPIO_NUM_NC

// ---------------------------------------------------------------------------
// Servos: two SG90 180-degree positional servos, 50 Hz PWM.
// ---------------------------------------------------------------------------
#define SERVO_PAN_GPIO  GPIO_NUM_38  // Head left/right (yaw)
#define SERVO_TILT_GPIO GPIO_NUM_39  // Head up/down (pitch)

// Pulse range for 0..180 degrees. Most SG90s use 500..2500 us; if a servo
// buzzes or hits its end stop at the extremes, narrow this range.
#define SERVO_MIN_PULSE_US 500
#define SERVO_MAX_PULSE_US 2500

// Servo angle (0..180) that makes the head face straight ahead / level.
// Pan center is the servo mid-point (90) so the head has equal travel to both
// sides. Mount the pan horn with the head facing straight ahead while the servo
// is at this 90 center, so left/right are symmetric (~90 deg each way).
#define SERVO_PAN_CENTER_DEG  90
#define SERVO_TILT_CENTER_DEG 90

// Zero mode: both servos go to center and hold still (no IR reaction, no idle
// moves), for checking the zero point and fitting the servo horns. Toggle it
// with a double-click of the BOOT button. Set true to start in zero mode.
#define HEAD_START_IN_ZERO_MODE false

// Set to true if a servo turns the wrong way after assembly. After re-seating
// the pan horn, if the IR follow turns the wrong way (right sensor -> head
// left), flip SERVO_PAN_INVERT. With a centered mount this only swaps sides,
// it does not cost any travel.
#define SERVO_PAN_INVERT  true
#define SERVO_TILT_INVERT false

// ---------------------------------------------------------------------------
// Head motion range and moves, in degrees from center
// ---------------------------------------------------------------------------
#define HEAD_PAN_LIMIT_DEG     60  // Max turn left/right (follow end stops)
#define HEAD_TILT_UP_LIMIT_DEG 25  // Max lean back / look up
#define HEAD_TILT_DOWN_LIMIT_DEG 15  // Max look down
#define HEAD_STEP_PAN_DEG      30  // One manual "look left/right" step (MCP)
#define HEAD_STEP_TILT_DEG     10  // One manual "look up/down" step (MCP)

// ---------------------------------------------------------------------------
// IR follow sensors (FC-51 style): output goes LOW when something is in front.
// The head turns TOWARD the blocked side and tracks it, then eases back.
// ---------------------------------------------------------------------------
#define IR_LEFT_GPIO  GPIO_NUM_12
#define IR_RIGHT_GPIO GPIO_NUM_13
#define IR_ACTIVE_LEVEL 0

// Touch sensor (TTP223 style): output goes HIGH while touched; touching the
// head makes it look up. Set to GPIO_NUM_NC to omit.
#define TOUCH_GPIO         GPIO_NUM_11
#define TOUCH_ACTIVE_LEVEL 1

// ---------------------------------------------------------------------------
// Follow behavior: speeds in degrees per 20 ms control loop.
// ---------------------------------------------------------------------------
#define HEAD_FOLLOW_PAN_DEG         35    // How far to turn toward a hand (bounded,
                                          // not the full end stop) so a held/stuck
                                          // sensor can't drive a servo into a stall
#define HEAD_FOLLOW_PAN_SPEED_DEG   2.5f  // Turn toward a held sensor (~125 deg/s)
#define HEAD_FOLLOW_RETURN_SPEED_DEG 2.0f // Ease back to center when clear
#define HEAD_TILT_SPEED_DEG         1.0f  // Raise/lower speed for the look-up
#define HEAD_TOUCH_RAISE_DEG        20    // How far the head looks up when touched
#define IR_DEBOUNCE_MS      60    // A sensor must stay active this long
#define TOUCH_DEBOUNCE_MS   40

// Idle "personality": off by default to match the original firmware; set true
// to have the head look around / nod now and then while nothing is near.
#define HEAD_IDLE_ENABLE false
#define HEAD_IDLE_MIN_MS 8000
#define HEAD_IDLE_MAX_MS 20000

// ---------------------------------------------------------------------------
// OLED face: the original used a 1.3" SH1106 128x64 I2C OLED. A 0.96" SSD1306
// also works (set DISPLAY_SH1106 to 0). Set either pin to GPIO_NUM_NC to build
// without a face.
// ---------------------------------------------------------------------------
#define DISPLAY_I2C_SDA_PIN GPIO_NUM_9
#define DISPLAY_I2C_SCL_PIN GPIO_NUM_10
#define DISPLAY_I2C_ADDR    0x3C
// The panel on the original robot is mounted upside-down relative to the raw
// SH1106 scan order, so only the horizontal axis is mirrored (vertical is not).
#define DISPLAY_MIRROR_X    true
#define DISPLAY_MIRROR_Y    false
#define DISPLAY_SH1106      1

#endif  // _BOARD_CONFIG_H_
