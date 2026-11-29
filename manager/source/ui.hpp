/*
 * Virtual Game Card Manager — tiny software renderer: linear framebuffer + FreeType (system shared font).
 */
#pragma once
#include <switch.h>
#include <string>

namespace ui {

    constexpr int Width  = 1280;
    constexpr int Height = 720;

    struct Color { u8 r, g, b; };

    constexpr Color Rgb(u32 hex) { return Color{ u8(hex >> 16), u8(hex >> 8), u8(hex) }; }

    /* Palette */
    constexpr Color BgTop      = Rgb(0x0C161B);
    constexpr Color BgBottom   = Rgb(0x0F2328);
    constexpr Color Panel      = Rgb(0x16222A);
    constexpr Color PanelEdge  = Rgb(0x26363E);
    constexpr Color Card       = Rgb(0x18252D);
    constexpr Color CardSel    = Rgb(0x173A39);
    constexpr Color Accent     = Rgb(0x4FE3C1);
    constexpr Color AccentDim  = Rgb(0x2C8C79);
    constexpr Color Info       = Rgb(0x1E2C34);
    constexpr Color Text       = Rgb(0xE9F1F2);
    constexpr Color TextDim    = Rgb(0x8EA2A8);
    constexpr Color Divider    = Rgb(0x23323A);
    constexpr Color Warn       = Rgb(0xF2B866);
    constexpr Color Error      = Rgb(0xF07178);
    constexpr Color KeyBg      = Rgb(0x223038);

    bool Initialize();
    void Exit();

    void BeginFrame();
    void EndFrame();

    void Background();
    void FillRect(int x, int y, int w, int h, Color c, u8 alpha = 255);
    void RoundRect(int x, int y, int w, int h, int r, Color c, u8 alpha = 255);
    void RoundRectOutlined(int x, int y, int w, int h, int r, Color fill, Color edge);

    /* Text: y is the top of the line box. Returns the advance width. */
    int TextWidth(const std::string &s, int size);
    int DrawText(int x, int y, const std::string &s, int size, Color c);
    int DrawTextRight(int right, int y, const std::string &s, int size, Color c);
    /* Shortens with "..." to fit max_width. */
    std::string Ellipsize(const std::string &s, int size, int max_width);

    /* Footer key hint: returns the x after it. */
    int KeyHint(int x, int y, const std::string &key, const std::string &label, bool primary = false);
    int KeyHintWidth(const std::string &key, const std::string &label);

}
