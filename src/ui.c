#include "ui.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "picture.h"

static vita2d_pgf *Font;

bool UiOpen(void) {
    vita2d_init();
    vita2d_set_clear_color(PAPER);
    vita2d_set_vblank_wait(1);
    Font = vita2d_load_default_pgf();
    return Font != NULL;
}

void UiClose(void) {
    vita2d_wait_rendering_done();
    if (Font != NULL) vita2d_free_pgf(Font);
    vita2d_fini();
}

vita2d_pgf *UiFont(void) {
    return Font;
}

void UiText(int x, int y, uint32_t color, float size, const char *text) {
    vita2d_pgf_draw_text(Font, x, y, color, size, text);
}

void UiTextf(int x, int y, uint32_t color, float size, const char *format, ...) {
    char text[192];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    UiText(x, y, color, size, text);
}

void UiTextRight(int right, int y, uint32_t color, float size, const char *text) {
    UiText(right - vita2d_pgf_text_width(Font, size, text), y, color, size, text);
}

void UiTextMiddle(int y, uint32_t color, float size, const char *text) {
    UiText((SCREEN_W - vita2d_pgf_text_width(Font, size, text)) / 2, y, color, size, text);
}

int UiTextWrapped(int x, int y, int width, uint32_t color, float size, const char *text) {
    /* All texts are the app's own and fit easily */
    char line[256] = "";
    const int step = (int) (26 * size);
    while (*text != '\0') {
        const int word = (int) strcspn(text, " ") % 64;
        char longer[256];
        snprintf(longer, sizeof(longer), "%s%s%.*s", line, line[0] != '\0' ? " " : "", word, text);
        if (line[0] != '\0' && vita2d_pgf_text_width(Font, size, longer) > width) {
            UiText(x, y, color, size, line);
            y += step;
            snprintf(line, sizeof(line), "%.*s", word, text);
        } else {
            memcpy(line, longer, sizeof(line));
        }
        text += word;
        while (*text == ' ') text++;
    }
    UiText(x, y, color, size, line);
    return y + step;
}

void UiTitle(const char *title) {
    vita2d_draw_rectangle(MARGIN, 30, 6, 32, ACCENT);
    UiText(MARGIN + 20, 55, INK, 1.4f, title);
}

void UiHints(const char *text) {
    vita2d_draw_rectangle(MARGIN, 494, SCREEN_W - 2 * MARGIN, 1, PANEL);
    UiText(MARGIN, 522, FAINT, 1.0f, text);
}

void UiRow(int y, int height, bool selected, const char *label, const char *value) {
    const int baseline = y + height / 2 + 7;
    if (selected) vita2d_draw_rectangle(MARGIN, y, SCREEN_W - 2 * MARGIN, height - 2, ACCENT);
    UiText(MARGIN + 16, baseline, selected ? ON_ACCENT : INK, 1.0f, label);
    if (value != NULL) UiTextRight(SCREEN_W - MARGIN - 16, baseline, selected ? ON_ACCENT : FAINT, 1.0f, value);
}
