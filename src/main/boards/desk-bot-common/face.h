#ifndef _FACE_H_
#define _FACE_H_

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>

#include <cstdint>

// A tiny monochrome "face" on a 128x64 I2C OLED (SSD1306 or SH1106), ported
// from the original firmware: two eyes and a mouth that change with the robot's
// mood. It owns its own I2C bus and draws a 1 bpp framebuffer directly, so it
// does not use LVGL and does not fight the application's display.
class Face {
public:
    enum class Expression {
        kNeutral,    // Looking straight ahead
        kLookLeft,   // Eyes/pupils shifted left (following a hand on the left)
        kLookRight,
        kHappy,      // Touched / looking up: ^_^ eyes
        kBlink,      // Eyes closed for a moment
        kSleep,      // Zero mode / idle: -_- eyes
        kSad,        // Aggrieved; drawn via ShowSad(level) with a slow fade
        // --- Added expression pack ---------------------------------------
        kWink,       // One eye winks, cheeky smile
        kLove,       // Heart eyes (adored / praised)
        kStar,       // Sparkle/star eyes (excited)
        kSurprised,  // Big round eyes + small O mouth (startled)
        kDizzy,      // X eyes + wavy mouth (after a shake / spin)
        kAngry,      // Slanted brows + squint + frown (poked too much)
        kCry,        // Squeezed-shut eyes + streaming tears (very upset)
        kYawn,       // Sleepy droopy eyes + big yawning mouth (before sleep)
    };

    // Returns false (and does nothing more) if the OLED can't be reached, so a
    // missing or unplugged display never blocks the robot.
    bool Init(gpio_num_t sda, gpio_num_t scl, uint8_t i2c_addr, bool mirror_x, bool mirror_y);

    // Redraws only when the expression actually changes.
    void Show(Expression expression);

    // Aggrieved ("委屈") face at intensity 0..100, for a slow touch fade.
    // Redraws as the level changes.
    void ShowSad(int level);

    // Sleep-mode clock: big HH:MM. colon_on blinks the ':' ~1 Hz. Redraws only
    // when the shown time or colon actually changes.
    void ShowClock(int hour, int minute, bool colon_on);

    // Animated "screensaver" for sleep mode: a little face bouncing around the
    // screen with floating Zzz. Call repeatedly; it redraws every frame.
    void ShowBouncer(int cx, int cy, bool blink, int zphase);

    // Neutral face whose solid eyes get low-res horizontal scan-lines (every few
    // rows knocked out), scrolling with `phase`, for a "not enough resolution"
    // refresh flicker. Call with increasing phase over a few frames, then Show().
    void ShowNeutralScan(int phase);

    bool ready() const { return ready_; }

private:
    void Render(Expression expression);
    void RenderSad(int level);
    void RenderClock(int hour, int minute, bool colon_on);
    void Flush();
    void Clear();
    void SetPixel(int x, int y, bool on);
    void FillRect(int x, int y, int w, int h, bool on);
    // Original firmware primitives (reverse-engineered from WalengDisplay):
    void FillEllipse(int cx, int cy, int a, int b, bool on);   // filled ellipse, half-axes a,b
    void DrawLookEye(int cx, int cy, int shift);               // ring + solid shifted pupil
    void DrawArc(int cx, int cy, int a, int b, bool up);       // 2 px sine arc (∩ if up, ∪ if down)
    // Added primitives for the expression pack / clock:
    void DrawLine(int x0, int y0, int x1, int y1);             // 2 px Bresenham line
    void DrawRing(int cx, int cy, int a, int b, int border);   // hollow ellipse outline
    void DrawHeart(int cx, int cy, int s);                     // filled heart, ~2s wide
    void DrawStar(int cx, int cy, int r);                      // 4-point sparkle
    void DrawDigit(int x, int y, int w, int h, int t, int digit);  // 7-segment digit 0..9

    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    bool ready_ = false;
    Expression current_ = Expression::kNeutral;
    bool drawn_ = false;
    int sad_level_ = -1;  // last ShowSad intensity, -1 when not in sad mode
    int clock_hh_ = -1;   // last clock hour/minute/colon drawn, -1 when not showing a clock
    int clock_mm_ = -1;
    bool clock_colon_ = false;

    static constexpr int kWidth = 128;
    static constexpr int kHeight = 64;
    // SSD1306 page format: 1 byte = 8 vertical pixels, bit b = row (page*8 + b).
    uint8_t buffer_[kWidth * kHeight / 8] = {};
};

#endif  // _FACE_H_
