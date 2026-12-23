#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>

// Target: ESP32-C3 Super Mini. Exposed pins: GPIO0-10, GPIO20, GPIO21.
// Avoided on purpose: GPIO2/8/9 (strapping; GPIO8 = on-board LED,
// GPIO9 = BOOT button), GPIO18/19 (native USB), GPIO20/21 (UART0).
//
//   GPIO0  <- IR left OUT        GPIO4  -> pan servo signal
//   GPIO1  <- IR right OUT       GPIO5  -> tilt servo signal
//   GPIO6  -- OLED SDA (later)   GPIO7  -- OLED SCL (later)
//
// POWERING THE BOARD -- READ THIS. Wrong wiring destroys boards:
//   * Power the C3 by USB, OR feed external 5V into the C3 "5V" pin (its on-board
//     LDO then makes the 3.3V). NEVER inject external 3.3V straight into the
//     "3V3" pin: that bypasses the board's regulator/protection, so the power-on
//     overshoot of a bench/module supply -- a few-ms spike a multimeter cannot
//     catch, even though the steady reading is a clean 3.3V -- punches through the
//     3.3V rail and kills the chip (3V3-GND goes short). This has already killed
//     two boards (3.3V fed to the 3V3 pin + a supply re-plug).
//   * Do not hot-plug the supply under load; switch the OUTPUT on/off, and never
//     yank the input while it is running.
// Power the servos from 5V (an external/module 5V supply is better) and share GND
// with the board. Do NOT power servos from 3V3. Put a 470-1000 uF cap across the
// servo 5V (near the servos) and a 220-1k ohm resistor in series with each servo
// signal line, to block 5V back-feed / inductive spikes into the GPIOs.

// ---------------------------------------------------------------------------
// Audio: the basic version has no microphone or speaker. A dummy codec keeps
// the application running; replace it when audio hardware is added.
// ---------------------------------------------------------------------------
#define AUDIO_INPUT_SAMPLE_RATE  16000
#define AUDIO_OUTPUT_SAMPLE_RATE 16000

// ---------------------------------------------------------------------------
// Buttons / LED
// ---------------------------------------------------------------------------
#define BOOT_BUTTON_GPIO GPIO_NUM_9
#define BUILTIN_LED_GPIO GPIO_NUM_NC

// ---------------------------------------------------------------------------
// Servos: two SG90 180-degree positional servos, 50 Hz PWM.
// ---------------------------------------------------------------------------
#define SERVO_PAN_GPIO  GPIO_NUM_4  // Head left/right
#define SERVO_TILT_GPIO GPIO_NUM_5  // Head up/down

// Pulse range for 0..180 degrees. Most SG90s use 500..2500 us; if a servo
// buzzes or hits its end stop at the extremes, narrow this range.
#define SERVO_MIN_PULSE_US 500
#define SERVO_MAX_PULSE_US 2500

// Servo angle (0..180) that makes the head face straight ahead / level.
// Adjust after assembly if the head is not centered at power-up.
#define SERVO_PAN_CENTER_DEG  90
#define SERVO_TILT_CENTER_DEG 90

// Zero mode: both servos go to center and hold still (no IR reaction, no
// idle moves), for checking the zero point and fitting the servo horns.
// Toggle it at any time by holding the BOOT button for about 2 seconds.
// Set to true to start in zero mode at every power-up.
#define HEAD_START_IN_ZERO_MODE false

// Set to true if a servo turns the wrong way after assembly.
#define SERVO_PAN_INVERT  false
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
// IR follow sensors (FC-51 style): the output goes LOW when something is in
// front of it. Mounted left and right of the head. Ported from the original
// firmware: the head turns TOWARD the blocked side and keeps tracking while
// your hand stays, then eases back to center when clear.
// ---------------------------------------------------------------------------
#define IR_LEFT_GPIO  GPIO_NUM_0
#define IR_RIGHT_GPIO GPIO_NUM_1
#define IR_ACTIVE_LEVEL 0

// Touch sensor (TTP223 style): the output goes HIGH while touched. Touching
// the head makes it look up, like the original. GPIO3 is free on the C3 Super
// Mini (0/1 IR, 4/5 servos, 6/7 OLED, 9 BOOT). Set to GPIO_NUM_NC to omit.
#define TOUCH_GPIO         GPIO_NUM_3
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

// Idle "personality": while nothing is near, the head now and then looks
// around, tilts curiously or nods. Off by default to match the original
// firmware (which just held center); set to true to bring it back.
#define HEAD_IDLE_ENABLE false
#define HEAD_IDLE_MIN_MS 8000
#define HEAD_IDLE_MAX_MS 20000

// ---------------------------------------------------------------------------
// Sleep clock: after this long with no IR / touch / command, the head goes
// slack and the OLED shows a big HH:MM clock until the next interaction. The
// time is set automatically over the network (SNTP during the OTA check-in).
// Set the timeout to 0 to disable the sleep clock entirely.
// ---------------------------------------------------------------------------
#define HEAD_SLEEP_TIMEOUT_MS 30000
#define CLOCK_TZ "CST-8"   // POSIX TZ string; CST-8 = China Standard Time (UTC+8)

// ---------------------------------------------------------------------------
// OLED face: a 128x64 monochrome I2C OLED showing the robot's eyes. A 0.96"
// module is usually SSD1306; a 1.3" one is usually SH1106 (set DISPLAY_SH1106
// to 1 for that). Set either pin to GPIO_NUM_NC to build without a face.
// ---------------------------------------------------------------------------
#define DISPLAY_I2C_SDA_PIN GPIO_NUM_6
#define DISPLAY_I2C_SCL_PIN GPIO_NUM_7
#define DISPLAY_I2C_ADDR    0x3C
#define DISPLAY_MIRROR_X    true
#define DISPLAY_MIRROR_Y    false  // panel mounted upside-down vs raw scan order
#define DISPLAY_SH1106      1  // 1.3" OLED uses the SH1106 controller

#endif  // _BOARD_CONFIG_H_
