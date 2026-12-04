#pragma once

/* UTF-8 text screen backed by Horizon OS shared fonts (pl:u + stb_truetype),
   covering Latin, Cyrillic, Japanese, Chinese, Korean, and symbols, with an
   automatic fallback to libnx's text console + custom Cyrillic bitmap font. */
void labScreenInit(void);
void labScreenExit(void);
void labScreenBeginFrame(void);
void labScreenPrintUtf8(const char *utf8);
void labScreenPrintf(const char *format, ...) __attribute__((format(printf, 1, 2)));
void labScreenPresent(void);
