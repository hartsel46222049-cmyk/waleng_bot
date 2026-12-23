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
        kNeutral,   // Looking straight ahead
        kLookLeft,  // Eyes/pupils shifted left (following a hand on the left)
        kLookRight,
        kHappy,     // Touched / looking up: ^_^ eyes
        kBlink,     // Eyes closed for a moment
        kSleep,     // Zero mode / idle: -_- eyes
        kSad,       // Aggrieved; drawn via ShowSad(level) with a slow fade
    };

    // Returns false (and does nothing more) if the OLED can't be reached, so a
    // missing or unplugged display never blocks the robot.
    bool Init(gpio_num_t sda, gpio_num_t scl, uint8_t i2c_addr, bool mirror_x, bool mirror_y);

    // Redraws only when the expression actually changes.
    void Show(Expression expression);

    // Aggrieved ("委屈") face at intensity 0..100, for a slow touch fade.
    // Redraws as the level changes.
    void ShowSad(int level);

private:
    void Render(Expression expression);
    void RenderSad(int level);
    void Flush();
    void Clear();
    void SetPixel(int x, int y, bool on);
    void FillRect(int x, int y, int w, int h, bool on);
    // Original firmware primitives (reverse-engineered from WalengDisplay):
    void FillEllipse(int cx, int cy, int a, int b, bool on);   // filled ellipse, half-axes a,b
    void DrawLookEye(int cx, int cy, int shift);               // ring + solid shifted pupil
    void DrawArc(int cx, int cy, int a, int b, bool up);       // 2 px sine arc (∩ if up, ∪ if down)

    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    bool ready_ = false;
    Expression current_ = Expression::kNeutral;
    bool drawn_ = false;
    int sad_level_ = -1;  // last ShowSad intensity, -1 when not in sad mode

    static constexpr int kWidth = 128;
    static constexpr int kHeight = 64;
    // SSD1306 page format: 1 byte = 8 vertical pixels, bit b = row (page*8 + b).
    uint8_t buffer_[kWidth * kHeight / 8] = {};
};

#endif  // _FACE_H_
