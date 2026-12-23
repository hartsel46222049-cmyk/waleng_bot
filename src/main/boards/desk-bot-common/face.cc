#include "face.h"

#include "config.h"

#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_ssd1306.h>
#if defined(DISPLAY_SH1106) && DISPLAY_SH1106
#include <esp_lcd_panel_sh1106.h>
#endif
#include <esp_log.h>

#include <cmath>

#define TAG "Face"

// Geometry reverse-engineered from the original firmware (WalengDisplay, drawn
// on an LVGL canvas). Every constant below is taken from the decompiled draw
// routine FUN_42021394 / FUN_42021138 / FUN_4202125c / FUN_42021280 so the face
// is pixel-aligned with the stock robot:
//   eyes:  filled ellipse, half-axes (10,14) -> 20x28, centers x=42 and x=86, y=30
//   look:  ellipse outline (border 3) + solid pupil ellipse (half 3,6) shifted +/-4
//   happy: upward arcs (a=18,b=6) for eyes, no fill
//   mouth: downward sine arc (a,b): neutral (16,4)@y=52, happy (22,5)@y=50
namespace {
constexpr int kEyeHalfW = 10;   // eye is 20 px wide
constexpr int kEyeHalfH = 14;   // eye is 28 px tall
constexpr int kLeftEyeCx = 42;
constexpr int kRightEyeCx = 86;
constexpr int kEyeCy = 30;
constexpr int kMouthCx = 64;
constexpr int kMouthCy = 52;
constexpr int kEyeBorder = 3;   // ring thickness of a "looking" eye
constexpr int kPupilHalfW = 3;  // pupil ellipse is 6 px wide
constexpr int kPupilHalfH = 6;  // ...and 12 px tall
constexpr int kPupilShift = 4;  // how far the pupil slides when looking aside
constexpr int kPupilR = 5;      // round pupil radius, used only by the sad face
}  // namespace

bool Face::Init(gpio_num_t sda, gpio_num_t scl, uint8_t i2c_addr, bool mirror_x, bool mirror_y) {
    if (sda == GPIO_NUM_NC || scl == GPIO_NUM_NC) {
        return false;
    }
    i2c_master_bus_config_t bus_config = {};
    bus_config.i2c_port = I2C_NUM_0;
    bus_config.sda_io_num = sda;
    bus_config.scl_io_num = scl;
    bus_config.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_config.glitch_ignore_cnt = 7;
    bus_config.flags.enable_internal_pullup = true;
    if (i2c_new_master_bus(&bus_config, &i2c_bus_) != ESP_OK) {
        ESP_LOGW(TAG, "I2C bus init failed; running without a face");
        return false;
    }
    // If no OLED is attached, skip quietly rather than aborting the robot.
    if (i2c_master_probe(i2c_bus_, i2c_addr, 100) != ESP_OK) {
        ESP_LOGW(TAG, "No OLED at 0x%02X on SDA%d/SCL%d; running without a face", i2c_addr, sda,
                 scl);
        i2c_del_master_bus(i2c_bus_);
        i2c_bus_ = nullptr;
        return false;
    }

    esp_lcd_panel_io_i2c_config_t io_config = {};
    io_config.dev_addr = i2c_addr;
    io_config.scl_speed_hz = 400 * 1000;
    io_config.control_phase_bytes = 1;
    io_config.dc_bit_offset = 6;
    io_config.lcd_cmd_bits = 8;
    io_config.lcd_param_bits = 8;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus_, &io_config, &panel_io_));

    esp_lcd_panel_dev_config_t panel_config = {};
    panel_config.reset_gpio_num = GPIO_NUM_NC;
    panel_config.bits_per_pixel = 1;
    esp_lcd_panel_ssd1306_config_t ssd1306_config = {};
    ssd1306_config.height = kHeight;
    panel_config.vendor_config = &ssd1306_config;
#if defined(DISPLAY_SH1106) && DISPLAY_SH1106
    ESP_ERROR_CHECK(esp_lcd_new_panel_sh1106(panel_io_, &panel_config, &panel_));
#else
    ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1306(panel_io_, &panel_config, &panel_));
#endif
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel_, mirror_x, mirror_y));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_, true));

    ready_ = true;
    drawn_ = false;
    Show(Expression::kNeutral);
    ESP_LOGI(TAG, "Face ready (128x64 OLED on SDA%d/SCL%d)", sda, scl);
    return true;
}

void Face::Show(Expression expression) {
    if (!ready_) {
        return;
    }
    sad_level_ = -1;  // leaving the faded "sad" mode
    if (drawn_ && expression == current_) {
        return;
    }
    current_ = expression;
    drawn_ = true;
    Render(expression);
    Flush();
}

void Face::ShowSad(int level) {
    if (!ready_) {
        return;
    }
    if (level < 0) level = 0;
    if (level > 100) level = 100;
    if (sad_level_ == level) {
        return;
    }
    sad_level_ = level;
    current_ = Expression::kSad;  // so a later Show() always redraws
    drawn_ = true;
    RenderSad(level);
    Flush();
}

void Face::RenderSad(int level) {
    Clear();
    const int up = level * 8 / 100;         // pupils drift up (pleading) as it rises
    const int depth = 1 + level * 4 / 100;  // frown depth 1..5
    const int eyes[2] = {kLeftEyeCx, kRightEyeCx};
    for (int i = 0; i < 2; ++i) {
        const int cx = eyes[i];
        const int a = kEyeHalfW, b = kEyeHalfH;
        for (int dy = -b; dy <= b; ++dy) {
            for (int dx = -a; dx <= a; ++dx) {
                if (dx * dx * b * b + dy * dy * a * a <= a * a * b * b) {
                    SetPixel(cx + dx, kEyeCy + dy, true);
                }
            }
        }
        const int px = cx;
        const int py = kEyeCy + 2 - up;  // look up: pleading
        for (int dy = -kPupilR; dy <= kPupilR; ++dy) {
            for (int dx = -kPupilR; dx <= kPupilR; ++dx) {
                if (dx * dx + dy * dy <= kPupilR * kPupilR) {
                    SetPixel(px + dx, py + dy, false);
                }
            }
        }
        SetPixel(px - 2, py - 2, true);
        SetPixel(px - 1, py - 2, true);
        SetPixel(px - 2, py - 1, true);
        SetPixel(px - 1, py - 1, true);
        if (level > 55) {  // a welling tear slides down below the eye
            const int ty = kEyeCy + kEyeHalfH + 1 + (level - 55) * 4 / 45;
            SetPixel(cx, ty, true);
            SetPixel(cx + 1, ty, true);
            SetPixel(cx, ty + 1, true);
        }
    }
    // Down-turned (frown) mouth, deeper as it gets sadder.
    for (int x = -12; x <= 12; ++x) {
        const int y = kMouthCy - depth + (2 * depth * x * x) / (12 * 12);
        SetPixel(kMouthCx + x, y, true);
        SetPixel(kMouthCx + x, y + 1, true);
    }
}

void Face::Clear() {
    for (auto& b : buffer_) {
        b = 0;
    }
}

void Face::SetPixel(int x, int y, bool on) {
    if (x < 0 || x >= kWidth || y < 0 || y >= kHeight) {
        return;
    }
    uint8_t& byte = buffer_[x + (y / 8) * kWidth];
    uint8_t mask = 1u << (y % 8);
    if (on) {
        byte |= mask;
    } else {
        byte &= ~mask;
    }
}

void Face::FillRect(int x, int y, int w, int h, bool on) {
    for (int yy = y; yy < y + h; ++yy) {
        for (int xx = x; xx < x + w; ++xx) {
            SetPixel(xx, yy, on);
        }
    }
}

void Face::FillEllipse(int cx, int cy, int a, int b, bool on) {
    // Matches the original FUN_42021138 (a rounded-rect of max radius == ellipse):
    // a filled ellipse centered at (cx,cy) with half-axes (a,b).
    if (a <= 0 || b <= 0) {
        return;
    }
    for (int dy = -b; dy <= b; ++dy) {
        for (int dx = -a; dx <= a; ++dx) {
            if (dx * dx * b * b + dy * dy * a * a <= a * a * b * b) {
                SetPixel(cx + dx, cy + dy, on);
            }
        }
    }
}

void Face::DrawLookEye(int cx, int cy, int shift) {
    // Original FUN_4202125c: a hollow eye (ellipse outline, border kEyeBorder)
    // with a solid pupil ellipse that slides left/right by `shift`.
    FillEllipse(cx, cy, kEyeHalfW, kEyeHalfH, true);
    FillEllipse(cx, cy, kEyeHalfW - kEyeBorder, kEyeHalfH - kEyeBorder, false);
    FillEllipse(cx + shift, cy, kPupilHalfW, kPupilHalfH, true);
}

void Face::DrawArc(int cx, int cy, int a, int b, bool up) {
    // Original FUN_42021280: a 32-sample sine polyline, line width 2.
    //   t = i/N ; local x = a*t ; local y = (up? -b*sin : +b*sin)(pi*t) + b
    //   placed at (cx - a/2, cy - b), i.e. screen:
    //     x = cx - a/2 + a*t
    //     y = up ? cy - b*sin(pi*t) : cy + b*sin(pi*t)
    // up == true  -> an upward arch  (∩), used for the happy eyes
    // up == false -> a downward curve (∪), used for the mouths
    const int kN = 48;
    for (int i = 0; i <= kN; ++i) {
        const float t = static_cast<float>(i) / kN;
        const int off = static_cast<int>(std::lround(b * std::sin(3.14159265f * t)));
        const int x = cx - a / 2 + static_cast<int>(std::lround(a * t));
        const int y = up ? (cy - off) : (cy + off);
        SetPixel(x, y, true);
        SetPixel(x, y + 1, true);  // 2 px thick, like the original line width
    }
}

void Face::Render(Expression expression) {
    Clear();

    switch (expression) {
        case Expression::kHappy:
            // Original ID 2 (touch): upward-arch eyes + a wide smile.
            DrawArc(kLeftEyeCx, kEyeCy, 18, 6, /*up=*/true);
            DrawArc(kRightEyeCx, kEyeCy, 18, 6, /*up=*/true);
            DrawArc(kMouthCx, 50, 22, 5, /*up=*/false);
            break;

        case Expression::kLookLeft:
        case Expression::kLookRight: {
            // Original ID 3/4 (IR follow): hollow eye + solid pupil shifted to
            // the triggered side, plus the resting smile.
            const int shift = (expression == Expression::kLookLeft) ? -kPupilShift : kPupilShift;
            DrawLookEye(kLeftEyeCx, kEyeCy, shift);
            DrawLookEye(kRightEyeCx, kEyeCy, shift);
            DrawArc(kMouthCx, kMouthCy, 16, 4, /*up=*/false);
            break;
        }

        case Expression::kBlink:
        case Expression::kSleep:
            // Closed eyes (a flat bar); blink keeps the smile, sleep drops it.
            FillRect(kLeftEyeCx - kEyeHalfW, kEyeCy - 1, 2 * kEyeHalfW, 3, true);
            FillRect(kRightEyeCx - kEyeHalfW, kEyeCy - 1, 2 * kEyeHalfW, 3, true);
            if (expression == Expression::kBlink) {
                DrawArc(kMouthCx, kMouthCy, 16, 4, /*up=*/false);
            }
            break;

        case Expression::kNeutral:
        default:
            // Original ID 1 (resting): solid eyes + gentle smile.
            FillEllipse(kLeftEyeCx, kEyeCy, kEyeHalfW, kEyeHalfH, true);
            FillEllipse(kRightEyeCx, kEyeCy, kEyeHalfW, kEyeHalfH, true);
            DrawArc(kMouthCx, kMouthCy, 16, 4, /*up=*/false);
            break;
    }
}

void Face::Flush() {
    if (!ready_) {
        return;
    }
    esp_lcd_panel_draw_bitmap(panel_, 0, 0, kWidth, kHeight, buffer_);
}
