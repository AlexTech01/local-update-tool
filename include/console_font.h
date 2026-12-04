#pragma once
#include <stddef.h>
#include <stdint.h>

/* Decode one UTF-8 codepoint from a NUL-terminated buffer. Returns bytes consumed (>= 1). */
size_t labDecodeUtf8(const uint8_t *s, uint32_t *out_cp);

/* Build a 256-glyph 16x16 console font combining the SDK's ASCII glyphs (0..127)
   with Cyrillic (CP1251 layout) and common title symbols in 128..255. */
void labConsoleFontBuild(uint16_t out_font[256][16], const void *ascii_font_gfx);

/* Convert a UTF-8 string into the single-byte encoding expected by the custom
   console font. Returns the number of bytes written (excluding NUL). */
size_t labUtf8ToConsole(char *out, size_t capacity, const char *utf8);
