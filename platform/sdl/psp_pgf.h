/* PSP text in the system's own fonts (flash0:/font/ltn*.pgf) via intraFont; see psp_pgf.c. */
#ifndef PSP_PGF_H
#define PSP_PGF_H

#include <SDL.h>
#include <stddef.h>

#define VN_PGF_ITALIC_ON 0x0e    /* VN_ITALIC_ON / VN_ITALIC_OFF in sdl_compat.h */
#define VN_PGF_ITALIC_OFF 0x0f

/* Loads the fonts (once); 1 if they can be used. */
int pgf_init(void);
/* 1 if every character of `text` is in the fonts. */
int pgf_supports(const char *text);
/* Width in pixels of text[0..length) for a TrueType size of `pixels`. */
float pgf_measure(const char *text, size_t length, int pixels);
/* Distance between lines, in pixels, for that size. */
int pgf_line_skip(int pixels);
/* White text with alpha (SDL_PIXELFORMAT_RGBA32): lines at '\n', word wrap at `wrap`
   pixels when > 0, italic markers. NULL if the fonts are not available. */
SDL_Surface *pgf_render(const char *text, int pixels, int wrap);

#endif
