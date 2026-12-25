/* Drawing helpers shared by all screens. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <vita2d.h>

#define INK RGBA8(0xf4, 0xef, 0xe6, 0xff)
#define FAINT RGBA8(0xb3, 0xa6, 0x9c, 0xff)
#define PAPER RGBA8(0x24, 0x1a, 0x24, 0xff)
#define PANEL RGBA8(0x37, 0x29, 0x36, 0xff)
#define ACCENT RGBA8(0xf2, 0x9e, 0x4c, 0xff)
#define ALARM RGBA8(0xff, 0x8a, 0x7a, 0xff)
#define ON_ACCENT RGBA8(0x24, 0x1a, 0x24, 0xff)

#define MARGIN 40

bool UiOpen(void);
void UiClose(void);
vita2d_pgf *UiFont(void);

void UiText(int x, int y, uint32_t color, float size, const char *text);
void UiTextf(int x, int y, uint32_t color, float size, const char *format, ...) __attribute__((format(printf, 5, 6)));
void UiTextRight(int right, int y, uint32_t color, float size, const char *text);
void UiTextMiddle(int y, uint32_t color, float size, const char *text);
/** Breaks lines between words. @return the baseline of the line after the last */
int UiTextWrapped(int x, int y, int width, uint32_t color, float size, const char *text);

void UiTitle(const char *title);
/** The line at the bottom that says what the buttons do */
void UiHints(const char *text);
/** One line of a list, with an optional value on the right */
void UiRow(int y, int height, bool selected, const char *label, const char *value);
