/* Just enough of libvita2d to draw the app's screens into memory on a PC. */
#pragma once
#include <stdint.h>
#define RGBA8(r, g, b, a) ((((a) & 0xFFu) << 24) | (((b) & 0xFFu) << 16) | (((g) & 0xFFu) << 8) | ((r) & 0xFFu))
typedef struct vita2d_pgf vita2d_pgf;
void vita2d_init(void);
void vita2d_fini(void);
void vita2d_set_clear_color(unsigned int color);
void vita2d_set_vblank_wait(int enable);
void vita2d_wait_rendering_done(void);
void vita2d_start_drawing(void);
void vita2d_clear_screen(void);
void vita2d_end_drawing(void);
void vita2d_swap_buffers(void);
void vita2d_draw_rectangle(float x, float y, float w, float h, unsigned int color);
vita2d_pgf *vita2d_load_default_pgf(void);
void vita2d_free_pgf(vita2d_pgf *font);
int vita2d_pgf_draw_text(vita2d_pgf *font, int x, int y, unsigned int color, float scale, const char *text);
int vita2d_pgf_text_width(vita2d_pgf *font, float scale, const char *text);
