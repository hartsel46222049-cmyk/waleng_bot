#include "face.h"

#include "config.h"

#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_ssd1306.h>
#if defined(DISPLAY_SH1106) && DISPLAY_SH1106
#include <esp_lcd_panel_sh1106.h>
#endif
#include <esp_log.h>

#include <cmath>
#include <cstdlib>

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
    bool was_clock = (clock_hh_ != -1);
    clock_hh_ = -1;   // leaving clock mode
    if (drawn_ && !was_clock && expression == current_) {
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
    clock_hh_ = -1;  // leaving clock mode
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

void Face::ShowClock(int hour, int minute, bool colon_on) {
    if (!ready_) {
        return;
    }
    if (hour < 0) hour = 0;
    if (hour > 23) hour = 23;
    if (minute < 0) minute = 0;
    if (minute > 59) minute = 59;
    sad_level_ = -1;
    if (clock_hh_ == hour && clock_mm_ == minute && clock_colon_ == colon_on) {
        return;  // nothing changed since the last clock draw
    }
    clock_hh_ = hour;
    clock_mm_ = minute;
    clock_colon_ = colon_on;
    drawn_ = false;  // force a later Show() to redraw over the clock
    RenderClock(hour, minute, colon_on);
    Flush();
}

void Face::RenderClock(int hour, int minute, bool colon_on) {
    Clear();
    const int w = 20, h = 36, t = 5, y = 16;
    // Four digits "HH MM" with a blinking colon between, centered horizontally.
    const int x0 = 10, x1 = 34, colonx = 60, x2 = 74, x3 = 98;
    DrawDigit(x0, y, w, h, t, hour / 10);
    DrawDigit(x1, y, w, h, t, hour % 10);
    if (colon_on) {
        FillRect(colonx, y + 9, t, t, true);
        FillRect(colonx, y + h - 14, t, t, true);
    }
    DrawDigit(x2, y, w, h, t, minute / 10);
    DrawDigit(x3, y, w, h, t, minute % 10);
    // Tiny "zzz" in the top-left corner to signal sleep.
    DrawLine(2, 2, 8, 2);
    DrawLine(8, 2, 2, 7);
    DrawLine(2, 7, 8, 7);
    DrawLine(11, 0, 15, 0);
    DrawLine(15, 0, 11, 4);
    DrawLine(11, 4, 15, 4);
}

void Face::ShowBouncer(int cx, int cy, bool blink, int zphase) {
    if (!ready_) {
        return;
    }
    sad_level_ = -1;
    clock_hh_ = -1;
    Clear();
    // Mini face: two eyes (or blink bars) + a smile.
    if (blink) {
        FillRect(cx - 12, cy - 4, 7, 2, true);
        FillRect(cx + 5, cy - 4, 7, 2, true);
    } else {
        FillEllipse(cx - 9, cy - 4, 3, 4, true);
        FillEllipse(cx + 9, cy - 4, 3, 4, true);
    }
    DrawArc(cx, cy + 3, 18, 5, /*up=*/false);
    // Floating "Zzz" above-right, growing with the phase.
    const int n = (zphase % 3) + 1;
    for (int i = 0; i < n; ++i) {
        const int s = 4 + i * 2;
        const int ox = cx + 14 + i * 5;
        const int oy = cy - 12 - i * 6;
        DrawLine(ox, oy, ox + s, oy);
        DrawLine(ox + s, oy, ox, oy + s);
        DrawLine(ox, oy + s, ox + s, oy + s);
    }
    drawn_ = false;  // force a later Show() to redraw over the animation
    Flush();
}

void Face::ShowNeutralScan(int phase) {
    if (!ready_) {
        return;
    }
    sad_level_ = -1;
    clock_hh_ = -1;
    Clear();
    // Neutral face: solid eyes + gentle smile.
    FillEllipse(kLeftEyeCx, kEyeCy, kEyeHalfW, kEyeHalfH, true);
    FillEllipse(kRightEyeCx, kEyeCy, kEyeHalfW, kEyeHalfH, true);
    DrawArc(kMouthCx, kMouthCy, 16, 4, /*up=*/false);
    // Low-res "refresh" flicker: knock out every 3rd horizontal row across the
    // eyes; the pattern scrolls with `phase` so it looks like a coarse display
    // refreshing (not enough resolution).
    for (int y = kEyeCy - kEyeHalfH; y <= kEyeCy + kEyeHalfH; ++y) {
        if (((y + phase) % 3) == 0) {
            for (int dx = -kEyeHalfW; dx <= kEyeHalfW; ++dx) {
                SetPixel(kLeftEyeCx + dx, y, false);
                SetPixel(kRightEyeCx + dx, y, false);
            }
        }
    }
    drawn_ = false;  // force a later Show() to redraw a clean neutral face
    Flush();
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

void Face::DrawLine(int x0, int y0, int x1, int y1) {
    // 2 px thick Bresenham line.
    int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    while (true) {
        SetPixel(x0, y0, true);
        SetPixel(x0 + 1, y0, true);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void Face::DrawRing(int cx, int cy, int a, int b, int border) {
    FillEllipse(cx, cy, a, b, true);
    FillEllipse(cx, cy, a - border, b - border, false);
}

void Face::DrawHeart(int cx, int cy, int s) {
    // Two round top lobes plus a downward triangle -> a filled heart.
    FillEllipse(cx - s / 2, cy - s / 3, (s + 1) / 2, (s + 1) / 2, true);
    FillEllipse(cx + s / 2, cy - s / 3, (s + 1) / 2, (s + 1) / 2, true);
    const int top = cy - s / 3;
    const int bottom = cy + s;
    const int span = bottom - top > 0 ? bottom - top : 1;
    for (int dy = 0; dy <= span; ++dy) {
        int halfw = s - s * dy / span;  // widest under the lobes, 0 at the point
        for (int dx = -halfw; dx <= halfw; ++dx) {
            SetPixel(cx + dx, top + dy, true);
        }
    }
}

void Face::DrawStar(int cx, int cy, int r) {
    // Filled diamond body with four thin spikes -> a 4-point sparkle.
    for (int dy = -r; dy <= r; ++dy) {
        int w = r - std::abs(dy);
        for (int dx = -w; dx <= w; ++dx) {
            SetPixel(cx + dx, cy + dy, true);
        }
    }
    for (int i = 0; i <= r + 3; ++i) {
        SetPixel(cx, cy - i, true);
        SetPixel(cx, cy + i, true);
        SetPixel(cx - i, cy, true);
        SetPixel(cx + i, cy, true);
    }
}

void Face::DrawDigit(int x, int y, int w, int h, int t, int digit) {
    if (digit < 0 || digit > 9) {
        return;
    }
    // 7-segment bitmask per digit: bit a=1,b=2,c=4,d=8,e=16,f=32,g=64.
    static const uint8_t kSeg[10] = {
        0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F,
    };
    const uint8_t s = kSeg[digit];
    const int midy = y + h / 2 - t / 2;
    const int v_top_h = midy - (y + t);                  // top vertical height
    const int v_bot_h = (y + h - t) - (midy + t);        // bottom vertical height
    if (s & 0x01) FillRect(x + t, y, w - 2 * t, t, true);                 // a top
    if (s & 0x02) FillRect(x + w - t, y + t, t, v_top_h, true);           // b top-right
    if (s & 0x04) FillRect(x + w - t, midy + t, t, v_bot_h, true);        // c bottom-right
    if (s & 0x08) FillRect(x + t, y + h - t, w - 2 * t, t, true);         // d bottom
    if (s & 0x10) FillRect(x, midy + t, t, v_bot_h, true);                // e bottom-left
    if (s & 0x20) FillRect(x, y + t, t, v_top_h, true);                   // f top-left
    if (s & 0x40) FillRect(x + t, midy, w - 2 * t, t, true);              // g middle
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

        case Expression::kWink:
            // One eye winks (upward arch), the other stays open; cheeky smile.
            DrawArc(kLeftEyeCx, kEyeCy, 18, 6, /*up=*/true);
            FillEllipse(kRightEyeCx, kEyeCy, kEyeHalfW, kEyeHalfH, true);
            DrawArc(kMouthCx, kMouthCy, 18, 5, /*up=*/false);
            break;

        case Expression::kLove:
            // Heart eyes + a big smile: adored / praised.
            DrawHeart(kLeftEyeCx, kEyeCy, 9);
            DrawHeart(kRightEyeCx, kEyeCy, 9);
            DrawArc(kMouthCx, 50, 22, 5, /*up=*/false);
            break;

        case Expression::kStar:
            // Sparkle eyes + big smile: excited.
            DrawStar(kLeftEyeCx, kEyeCy, 8);
            DrawStar(kRightEyeCx, kEyeCy, 8);
            DrawArc(kMouthCx, 50, 22, 5, /*up=*/false);
            break;

        case Expression::kSurprised:
            // Big round hollow eyes + small O mouth: startled.
            DrawRing(kLeftEyeCx, kEyeCy, 12, 12, 3);
            DrawRing(kRightEyeCx, kEyeCy, 12, 12, 3);
            DrawRing(kMouthCx, 52, 5, 5, 2);
            break;

        case Expression::kDizzy: {
            // X eyes + a wavy mouth: giddy after a shake/spin.
            DrawLine(kLeftEyeCx - 8, kEyeCy - 8, kLeftEyeCx + 8, kEyeCy + 8);
            DrawLine(kLeftEyeCx - 8, kEyeCy + 8, kLeftEyeCx + 8, kEyeCy - 8);
            DrawLine(kRightEyeCx - 8, kEyeCy - 8, kRightEyeCx + 8, kEyeCy + 8);
            DrawLine(kRightEyeCx - 8, kEyeCy + 8, kRightEyeCx + 8, kEyeCy - 8);
            for (int x = -12; x <= 8; x += 4) {
                DrawLine(kMouthCx + x, kMouthCy - 2, kMouthCx + x + 2, kMouthCy + 2);
                DrawLine(kMouthCx + x + 2, kMouthCy + 2, kMouthCx + x + 4, kMouthCy - 2);
            }
            break;
        }

        case Expression::kAngry:
            // Squint bars + slanted brows toward center + a frown.
            FillRect(kLeftEyeCx - kEyeHalfW, kEyeCy, 2 * kEyeHalfW, 4, true);
            FillRect(kRightEyeCx - kEyeHalfW, kEyeCy, 2 * kEyeHalfW, 4, true);
            DrawLine(kLeftEyeCx - 10, kEyeCy - 12, kLeftEyeCx + 8, kEyeCy - 5);
            DrawLine(kRightEyeCx + 10, kEyeCy - 12, kRightEyeCx - 8, kEyeCy - 5);
            DrawArc(kMouthCx, kMouthCy + 2, 18, 5, /*up=*/true);
            break;

        case Expression::kCry: {
            // Squeezed-shut eyes + streaming tears + open frown: very upset.
            DrawArc(kLeftEyeCx, kEyeCy, 16, 5, /*up=*/true);
            DrawArc(kRightEyeCx, kEyeCy, 16, 5, /*up=*/true);
            for (int i = 0; i < 3; ++i) {
                const int ty = kEyeCy + 6 + i * 6;
                SetPixel(kLeftEyeCx, ty, true);
                SetPixel(kLeftEyeCx + 1, ty, true);
                SetPixel(kRightEyeCx, ty, true);
                SetPixel(kRightEyeCx + 1, ty, true);
            }
            DrawArc(kMouthCx, kMouthCy + 3, 16, 5, /*up=*/true);
            break;
        }

        case Expression::kYawn:
            // Sleepy droopy eyes + a big open yawning mouth: about to sleep.
            DrawArc(kLeftEyeCx, kEyeCy, 14, 4, /*up=*/true);
            DrawArc(kRightEyeCx, kEyeCy, 14, 4, /*up=*/true);
            DrawRing(kMouthCx, 52, 7, 9, 2);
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
