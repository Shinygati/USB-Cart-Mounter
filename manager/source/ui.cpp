/*
 * USB Cart Mounter Manager — tiny software renderer (see ui.hpp).
 */
#include "ui.hpp"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <map>
#include <vector>
#include <cmath>
#include <cstring>

namespace ui {

    namespace {

        Framebuffer g_fb;
        u32 *g_px = nullptr;
        u32 g_stride = 0; /* in pixels */

        FT_Library g_ft = nullptr;
        FT_Face g_face = nullptr;
        bool g_pl = false;

        struct Glyph {
            int w, h, left, top, advance;
            std::vector<u8> alpha;
        };
        std::map<u64, Glyph> g_glyphs;
        std::map<int, int> g_ascender;

        inline void Blend(int x, int y, Color c, u32 a) {
            if (x < 0 || y < 0 || x >= Width || y >= Height || a == 0) return;
            u32 &p = g_px[y * g_stride + x];
            if (a >= 255) {
                p = 0xFF000000u | (u32(c.b) << 16) | (u32(c.g) << 8) | c.r;
                return;
            }
            const u32 r = p & 0xFF, g = (p >> 8) & 0xFF, b = (p >> 16) & 0xFF;
            const u32 nr = (c.r * a + r * (255 - a)) / 255;
            const u32 ng = (c.g * a + g * (255 - a)) / 255;
            const u32 nb = (c.b * a + b * (255 - a)) / 255;
            p = 0xFF000000u | (nb << 16) | (ng << 8) | nr;
        }

        const Glyph &GetGlyph(u32 cp, int size) {
            const u64 key = (u64(size) << 32) | cp;
            auto it = g_glyphs.find(key);
            if (it != g_glyphs.end()) return it->second;
            Glyph gl{};
            FT_Set_Pixel_Sizes(g_face, 0, size);
            if (FT_Load_Char(g_face, cp, FT_LOAD_RENDER) == 0) {
                const FT_GlyphSlot s = g_face->glyph;
                gl.w = s->bitmap.width;
                gl.h = s->bitmap.rows;
                gl.left = s->bitmap_left;
                gl.top = s->bitmap_top;
                gl.advance = s->advance.x >> 6;
                gl.alpha.resize(size_t(gl.w) * gl.h);
                for (int y = 0; y < gl.h; y++) {
                    memcpy(gl.alpha.data() + y * gl.w, s->bitmap.buffer + y * s->bitmap.pitch, gl.w);
                }
            }
            return g_glyphs.emplace(key, std::move(gl)).first->second;
        }

        int Ascender(int size) {
            auto it = g_ascender.find(size);
            if (it != g_ascender.end()) return it->second;
            FT_Set_Pixel_Sizes(g_face, 0, size);
            const int a = g_face->size->metrics.ascender >> 6;
            g_ascender[size] = a;
            return a;
        }

        /* Minimal UTF-8 decoder. */
        u32 NextCodepoint(const char *&p) {
            const u8 c = (u8)*p++;
            if (c < 0x80) return c;
            int extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : 0;
            u32 cp = c & (0x3F >> extra);
            while (extra-- > 0 && (*p & 0xC0) == 0x80) cp = (cp << 6) | (*p++ & 0x3F);
            return cp;
        }

    }

    bool Initialize() {
        if (R_FAILED(framebufferCreate(&g_fb, nwindowGetDefault(), Width, Height, PIXEL_FORMAT_RGBA_8888, 2))) return false;
        if (R_FAILED(framebufferMakeLinear(&g_fb))) return false;
        if (R_FAILED(plInitialize(PlServiceType_User))) return false;
        g_pl = true;
        PlFontData font;
        if (R_FAILED(plGetSharedFontByType(&font, PlSharedFontType_Standard))) return false;
        if (FT_Init_FreeType(&g_ft) != 0) return false;
        if (FT_New_Memory_Face(g_ft, (const FT_Byte *)font.address, font.size, 0, &g_face) != 0) return false;
        return true;
    }

    void Exit() {
        g_glyphs.clear();
        if (g_face) FT_Done_Face(g_face);
        if (g_ft) FT_Done_FreeType(g_ft);
        if (g_pl) plExit();
        framebufferClose(&g_fb);
    }

    void BeginFrame() {
        g_px = (u32 *)framebufferBegin(&g_fb, &g_stride);
        g_stride /= sizeof(u32);
    }

    void EndFrame() {
        framebufferEnd(&g_fb);
    }

    void Background() {
        for (int y = 0; y < Height; y++) {
            const int t = y * 255 / (Height - 1);
            const u32 r = (BgTop.r * (255 - t) + BgBottom.r * t) / 255;
            const u32 g = (BgTop.g * (255 - t) + BgBottom.g * t) / 255;
            const u32 b = (BgTop.b * (255 - t) + BgBottom.b * t) / 255;
            const u32 v = 0xFF000000u | (b << 16) | (g << 8) | r;
            u32 *row = g_px + y * g_stride;
            for (int x = 0; x < Width; x++) row[x] = v;
        }
    }

    void FillRect(int x, int y, int w, int h, Color c, u8 alpha) {
        for (int yy = std::max(0, y); yy < std::min(Height, y + h); yy++)
            for (int xx = std::max(0, x); xx < std::min(Width, x + w); xx++)
                Blend(xx, yy, c, alpha);
    }

    void RoundRect(int x, int y, int w, int h, int r, Color c, u8 alpha) {
        r = std::min(r, std::min(w, h) / 2);
        for (int yy = 0; yy < h; yy++) {
            for (int xx = 0; xx < w; xx++) {
                float cov = 1.0f;
                const int cx = xx < r ? r : (xx >= w - r ? w - r - 1 : -1);
                const int cy = yy < r ? r : (yy >= h - r ? h - r - 1 : -1);
                if (cx >= 0 && cy >= 0) {
                    const float dx = (xx + 0.5f) - (cx + (xx < r ? 0.0f : 1.0f));
                    const float dy = (yy + 0.5f) - (cy + (yy < r ? 0.0f : 1.0f));
                    const float d = std::sqrt(dx * dx + dy * dy);
                    cov = std::min(1.0f, std::max(0.0f, r + 0.5f - d));
                }
                if (cov > 0.0f) Blend(x + xx, y + yy, c, u32(cov * alpha));
            }
        }
    }

    void RoundRectOutlined(int x, int y, int w, int h, int r, Color fill, Color edge) {
        RoundRect(x, y, w, h, r, edge);
        RoundRect(x + 1, y + 1, w - 2, h - 2, r - 1, fill);
    }

    int TextWidth(const std::string &s, int size) {
        int w = 0;
        for (const char *p = s.c_str(); *p;) w += GetGlyph(NextCodepoint(p), size).advance;
        return w;
    }

    int DrawText(int x, int y, const std::string &s, int size, Color c) {
        const int base = y + Ascender(size);
        int pen = x;
        for (const char *p = s.c_str(); *p;) {
            const Glyph &g = GetGlyph(NextCodepoint(p), size);
            for (int gy = 0; gy < g.h; gy++)
                for (int gx = 0; gx < g.w; gx++)
                    Blend(pen + g.left + gx, base - g.top + gy, c, g.alpha[gy * g.w + gx]);
            pen += g.advance;
        }
        return pen - x;
    }

    int DrawTextRight(int right, int y, const std::string &s, int size, Color c) {
        const int w = TextWidth(s, size);
        DrawText(right - w, y, s, size, c);
        return w;
    }

    std::string Ellipsize(const std::string &s, int size, int max_width) {
        if (TextWidth(s, size) <= max_width) return s;
        std::string t = s;
        while (!t.empty() && TextWidth(t + "...", size) > max_width) {
            /* drop one UTF-8 character */
            size_t n = t.size() - 1;
            while (n > 0 && (u8(t[n]) & 0xC0) == 0x80) n--;
            t.erase(n);
        }
        return t + "...";
    }

    int KeyHintWidth(const std::string &key, const std::string &label) {
        return TextWidth(key, 15) + 16 + 8 + TextWidth(label, 16) + 24;
    }

    int KeyHint(int x, int y, const std::string &key, const std::string &label, bool primary) {
        const int kw = TextWidth(key, 15) + 16;
        RoundRect(x, y, kw, 26, 6, primary ? Accent : KeyBg);
        DrawText(x + 8, y + 4, key, 15, primary ? BgTop : Text);
        const int lw = DrawText(x + kw + 8, y + 3, label, 16, TextDim);
        return x + kw + 8 + lw + 24;
    }

}
