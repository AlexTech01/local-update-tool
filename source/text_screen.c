#include "text_screen.h"
#include "console_font.h"
#include "lab_log.h"
#include <switch.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#pragma GCC diagnostic pop

enum {
    ScreenWidth = 1280,
    ScreenHeight = 720,
    MarginX = 40,
    MarginY = 36,
    LineHeight = 34,
    MaxFaces = PlSharedFontType_Total,
    GlyphCacheSize = 1024,
};

#define FONT_PIXEL_HEIGHT 24.0f
#define TEXT_COLOR_R 235u
#define TEXT_COLOR_G 235u
#define TEXT_COLOR_B 235u

typedef struct {
    stbtt_fontinfo info;
    float scale;
    int baseline;
} SharedFace;

typedef struct {
    bool valid;
    uint32_t cp;
    int w, h;
    int xoff, yoff;
    int advance;
    int baseline;
    unsigned char *alpha;
} CachedGlyph;

static bool s_ttf_mode;
static bool s_pl_ready;
static bool s_fb_ready;
static bool s_console_fallback;
static SharedFace s_faces[MaxFaces];
static unsigned s_face_count;
static Framebuffer s_fb;
static u32 *s_backbuf;
static CachedGlyph s_cache[GlyphCacheSize];
static int s_cursor_x, s_cursor_y;

_Alignas(16) static u16 s_fallback_font_gfx[256][16];
static ConsoleFont s_fallback_font;

static void clearGlyphCache(void) {
    for (unsigned i = 0; i < GlyphCacheSize; i++) {
        if (s_cache[i].alpha) {
            stbtt_FreeBitmap(s_cache[i].alpha, NULL);
            s_cache[i].alpha = NULL;
        }
        s_cache[i].valid = false;
    }
}

static bool initSharedFonts(void) {
    Result rc = plInitialize(PlServiceType_User);
    labLogResult("Initialize pl:u shared fonts", rc);
    if (R_FAILED(rc)) return false;
    s_pl_ready = true;

    static const PlSharedFontType order[] = {
        PlSharedFontType_Standard,
        PlSharedFontType_ChineseSimplified,
        PlSharedFontType_ChineseTraditional,
        PlSharedFontType_KO,
        PlSharedFontType_NintendoExt,
    };

    for (unsigned i = 0; i < sizeof(order) / sizeof(*order) && s_face_count < MaxFaces; i++) {
        PlFontData data = {0};
        Result frc = plGetSharedFontByType(&data, order[i]);
        if (R_FAILED(frc) || !data.address || data.size < 16) {
            labLog("Shared font type=%u unavailable: rc=%08x size=%u",
                (unsigned)order[i], frc, (unsigned)data.size);
            continue;
        }
        int offset = stbtt_GetFontOffsetForIndex((const unsigned char *)data.address, 0);
        if (offset < 0 || !stbtt_InitFont(&s_faces[s_face_count].info,
                (const unsigned char *)data.address, offset)) {
            labLog("Shared font type=%u stbtt_InitFont failed (size=%u)",
                (unsigned)order[i], (unsigned)data.size);
            continue;
        }
        SharedFace *face = &s_faces[s_face_count];
        face->scale = stbtt_ScaleForPixelHeight(&face->info, FONT_PIXEL_HEIGHT);
        int ascent = 0, descent = 0, line_gap = 0;
        stbtt_GetFontVMetrics(&face->info, &ascent, &descent, &line_gap);
        face->baseline = (int)(ascent * face->scale + 0.5f);
        labLog("Shared font type=%u loaded (size=%u, baseline=%d)",
            (unsigned)order[i], (unsigned)data.size, face->baseline);
        s_face_count++;
    }
    return s_face_count > 0;
}

static bool initFramebuffer(void) {
    s_backbuf = calloc((size_t)ScreenWidth * ScreenHeight, sizeof(u32));
    if (!s_backbuf) return false;
    NWindow *win = nwindowGetDefault();
    if (R_FAILED(nwindowSetDimensions(win, ScreenWidth, ScreenHeight))) return false;
    if (R_FAILED(framebufferCreate(&s_fb, win, ScreenWidth, ScreenHeight, PIXEL_FORMAT_RGBA_8888, 2)))
        return false;
    if (R_FAILED(framebufferMakeLinear(&s_fb))) {
        framebufferClose(&s_fb);
        return false;
    }
    s_fb_ready = true;
    return true;
}

static void initFallbackConsole(void) {
    consoleInit(NULL);
    PrintConsole *def = consoleGetDefault();
    labConsoleFontBuild(s_fallback_font_gfx, def ? def->font.gfx : NULL);
    s_fallback_font.gfx = s_fallback_font_gfx;
    s_fallback_font.asciiOffset = 0;
    s_fallback_font.numChars = 256;
    s_fallback_font.tileWidth = 16;
    s_fallback_font.tileHeight = 16;
    consoleSetFont(NULL, &s_fallback_font);
    s_console_fallback = true;
}

void labScreenInit(void) {
    if (initSharedFonts() && initFramebuffer()) {
        s_ttf_mode = true;
        labScreenBeginFrame();
        return;
    }
    if (s_fb_ready) { framebufferClose(&s_fb); s_fb_ready = false; }
    free(s_backbuf); s_backbuf = NULL;
    if (s_pl_ready) { plExit(); s_pl_ready = false; }
    s_face_count = 0;
    labLog("Falling back to bitmap console font");
    initFallbackConsole();
}

void labScreenExit(void) {
    clearGlyphCache();
    if (s_fb_ready) { framebufferClose(&s_fb); s_fb_ready = false; }
    free(s_backbuf); s_backbuf = NULL;
    if (s_pl_ready) { plExit(); s_pl_ready = false; }
    s_face_count = 0;
    s_ttf_mode = false;
    if (s_console_fallback) {
        consoleExit(NULL);
        s_console_fallback = false;
    }
}

void labScreenBeginFrame(void) {
    if (!s_ttf_mode) {
        printf("\x1b[2J\x1b[H");
        return;
    }
    const u32 bg = RGBA8(0, 0, 0, 255);
    const size_t total = (size_t)ScreenWidth * ScreenHeight;
    for (size_t i = 0; i < total; i++) s_backbuf[i] = bg;
    s_cursor_x = MarginX;
    s_cursor_y = MarginY;
}

static const CachedGlyph *getGlyph(uint32_t cp) {
    const unsigned slot_idx = (unsigned)((cp * UINT32_C(2654435761)) & (GlyphCacheSize - 1u));
    CachedGlyph *slot = &s_cache[slot_idx];
    if (slot->valid && slot->cp == cp) return slot;

    if (slot->alpha) {
        stbtt_FreeBitmap(slot->alpha, NULL);
        slot->alpha = NULL;
    }
    slot->valid = false;

    const SharedFace *chosen = NULL;
    int glyph = 0;
    for (unsigned i = 0; i < s_face_count; i++) {
        glyph = stbtt_FindGlyphIndex(&s_faces[i].info, (int)cp);
        if (glyph) {
            chosen = &s_faces[i];
            break;
        }
    }
    if (!chosen) {
        chosen = &s_faces[0];
        glyph = stbtt_FindGlyphIndex(&chosen->info, '?');
    }

    int adv = 0, lsb = 0;
    stbtt_GetGlyphHMetrics(&chosen->info, glyph, &adv, &lsb);
    int w = 0, h = 0, xoff = 0, yoff = 0;
    unsigned char *alpha = stbtt_GetGlyphBitmap(&chosen->info, chosen->scale, chosen->scale,
        glyph, &w, &h, &xoff, &yoff);

    slot->valid = true;
    slot->cp = cp;
    slot->w = w;
    slot->h = h;
    slot->xoff = xoff;
    slot->yoff = yoff;
    slot->advance = (int)(adv * chosen->scale + 0.5f);
    if (slot->advance < 1) slot->advance = (int)(FONT_PIXEL_HEIGHT * 0.5f);
    slot->baseline = s_faces[0].baseline;
    slot->alpha = alpha;
    return slot;
}

static void drawCodepoint(uint32_t cp) {
    if (cp == '\r') return;
    if (cp == '\n') {
        s_cursor_x = MarginX;
        s_cursor_y += LineHeight;
        return;
    }
    if (cp == '\t') {
        s_cursor_x += (int)(FONT_PIXEL_HEIGHT * 2.0f);
        return;
    }
    if (cp < 0x20 || cp == 0x7f) cp = ' ';
    if (s_cursor_y + LineHeight > ScreenHeight) return;

    const CachedGlyph *g = getGlyph(cp);
    if (s_cursor_x > MarginX && s_cursor_x + g->advance > ScreenWidth - MarginX) {
        s_cursor_x = MarginX;
        s_cursor_y += LineHeight;
        if (s_cursor_y + LineHeight > ScreenHeight) return;
    }

    if (g->alpha && g->w > 0 && g->h > 0) {
        const int dst_x = s_cursor_x + g->xoff;
        const int dst_y = s_cursor_y + g->baseline + g->yoff;
        for (int gy = 0; gy < g->h; gy++) {
            const int py = dst_y + gy;
            if (py < 0 || py >= ScreenHeight) continue;
            u32 *row = &s_backbuf[(size_t)py * ScreenWidth];
            const unsigned char *src = &g->alpha[(size_t)gy * (size_t)g->w];
            for (int gx = 0; gx < g->w; gx++) {
                const int px = dst_x + gx;
                if (px < 0 || px >= ScreenWidth) continue;
                const u32 a = src[gx];
                if (!a) continue;
                const u32 r = (TEXT_COLOR_R * a) / 255u;
                if (r > (row[px] & 0xffu)) {
                    const u32 gr = (TEXT_COLOR_G * a) / 255u;
                    const u32 b = (TEXT_COLOR_B * a) / 255u;
                    row[px] = RGBA8(r, gr, b, 255u);
                }
            }
        }
    }

    s_cursor_x += g->advance;
}

void labScreenPrintUtf8(const char *utf8) {
    if (!utf8 || !*utf8) return;
    if (!s_ttf_mode) {
        char buf[256];
        const char *p = utf8;
        while (*p) {
            const char *nl = strchr(p, '\n');
            if (nl) {
                size_t len = (size_t)(nl - p);
                char chunk[256];
                if (len >= sizeof(chunk)) len = sizeof(chunk) - 1;
                memcpy(chunk, p, len);
                chunk[len] = 0;
                labUtf8ToConsole(buf, sizeof(buf), chunk);
                printf("%s\n", buf);
                p = nl + 1;
            } else {
                labUtf8ToConsole(buf, sizeof(buf), p);
                printf("%s", buf);
                break;
            }
        }
        return;
    }

    const uint8_t *p = (const uint8_t *)utf8;
    while (*p) {
        uint32_t cp = 0;
        p += labDecodeUtf8(p, &cp);
        drawCodepoint(cp);
    }
}

void labScreenPrintf(const char *format, ...) {
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    labScreenPrintUtf8(buffer);
}

void labScreenPresent(void) {
    if (!s_ttf_mode) {
        consoleUpdate(NULL);
        return;
    }
    u32 stride_bytes = 0;
    u8 *dst = (u8 *)framebufferBegin(&s_fb, &stride_bytes);
    if (!dst) return;
    const size_t row_bytes = (size_t)ScreenWidth * sizeof(u32);
    if (stride_bytes == row_bytes) {
        memcpy(dst, s_backbuf, row_bytes * ScreenHeight);
    } else {
        const u8 *src = (const u8 *)s_backbuf;
        for (u32 y = 0; y < ScreenHeight; y++) {
            memcpy(dst + (size_t)y * stride_bytes, src + (size_t)y * row_bytes, row_bytes);
        }
    }
    framebufferEnd(&s_fb);
}
