#include "console_font.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    uint16_t ascii[128][16];
    memset(ascii, 0x5a, sizeof(ascii));
    uint16_t font[256][16];
    labConsoleFontBuild(font, ascii);

    /* ASCII 0..127 copied verbatim from SDK font. */
    assert(memcmp(font[0], ascii[0], sizeof(ascii)) == 0);
    /* Cyrillic А (0xC0), я (0xFF), Ё (0xA8), ё (0xB8), and ™ (0x99) populated. */
    uint16_t zero[16] = {0};
    assert(memcmp(font[0xc0], zero, sizeof(zero)) != 0);
    assert(memcmp(font[0xff], zero, sizeof(zero)) != 0);
    assert(memcmp(font[0xa8], zero, sizeof(zero)) != 0);
    assert(memcmp(font[0xb8], zero, sizeof(zero)) != 0);
    assert(memcmp(font[0x99], zero, sizeof(zero)) != 0);

    char out[64];
    /* "Ведьмак 3: Ёжик" in UTF-8 -> CP1251 console bytes. */
    const char *ru = "\xd0\x92\xd0\xb5\xd0\xb4\xd1\x8c\xd0\xbc\xd0\xb0\xd0\xba 3: \xd0\x81\xd0\xb6\xd0\xb8\xd0\xba";
    size_t n = labUtf8ToConsole(out, sizeof(out), ru);
    const unsigned char expected[] = {0xc2, 0xe5, 0xe4, 0xfc, 0xec, 0xe0, 0xea, ' ', '3', ':', ' ', 0xa8, 0xe6, 0xe8, 0xea, 0};
    assert(n == sizeof(expected) - 1);
    assert(memcmp(out, expected, sizeof(expected)) == 0);

    /* Common Switch title symbols: Pokémon™ — «№1» */
    const char *sym = "Pok\xc3\xa9mon\xe2\x84\xa2 \xe2\x80\x94 \xc2\xab\xe2\x84\x96" "1\xc2\xbb";
    n = labUtf8ToConsole(out, sizeof(out), sym);
    const unsigned char exp_sym[] = {'P', 'o', 'k', 0x88, 'm', 'o', 'n', 0x99, ' ', 0x97, ' ', 0xab, 0xb9, '1', 0xbb, 0};
    assert(n == sizeof(exp_sym) - 1);
    assert(memcmp(out, exp_sym, sizeof(exp_sym)) == 0);

    /* Control chars sanitized, unsupported CJK/emoji -> '?', invalid/truncated UTF-8 safe. */
    n = labUtf8ToConsole(out, sizeof(out), "A\x1b\xe6\x97\xa5\xf0\x9f\x8e\xae\xd0");
    assert(n == 5 && strcmp(out, "A ???") == 0);

    /* Small buffer truncation respects capacity and NUL-terminates. */
    char tiny[4];
    n = labUtf8ToConsole(tiny, sizeof(tiny), ru);
    assert(n == 3 && (unsigned char)tiny[0] == 0xc2 && (unsigned char)tiny[1] == 0xe5 &&
           (unsigned char)tiny[2] == 0xe4 && tiny[3] == 0);

    /* Verify labDecodeUtf8 handles Japanese Kanji/Kana, Cyrillic, and 4-byte UTF-8. */
    const unsigned char jp_utf8[] = {
        0xe6, 0x97, 0xa5,       /* U+65E5 日 */
        0xe3, 0x81, 0x82,       /* U+3042 あ */
        0xe3, 0x82, 0xa2,       /* U+30A2 ア */
        0xd0, 0xaf,             /* U+042F Я */
        0xf0, 0x9f, 0x8e, 0xae, /* U+1F3AE 🎮 */
        0
    };
    const uint32_t expected_cps[] = {0x65e5, 0x3042, 0x30a2, 0x042f, 0x1f3ae};
    const uint8_t *p = jp_utf8;
    for (size_t i = 0; i < sizeof(expected_cps) / sizeof(*expected_cps); i++) {
        uint32_t cp = 0;
        p += labDecodeUtf8(p, &cp);
        assert(cp == expected_cps[i]);
    }
    assert(*p == 0);

    puts("PASS: Cyrillic console font table, UTF-8 decoding, title symbols, and edge cases");
    return 0;
}
