#ifndef UI_STYLE_H
#define UI_STYLE_H

/* 3DVN's own screens ("Ocean slate"): the colours, spacing and corner radii in one place.
   The library, menus, saves, options and backlog use these in every game; a game's own
   colours (game.3vc) only reach its text box, choices and backdrops. */

#include <stdint.h>

/* The same packing as C2D_Color32 (ABGR: red in the low byte) on the 3DS and in
   sdl_compat.h, but a constant expression, so it also works in static initialisers. */
#define UI_RGBA(r, g, b, a) \
	((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | ((uint32_t)(a) << 24))

/* Surfaces, darkest first */
#define UI_BG_A(a) UI_RGBA(15, 26, 34, a)        /* screen background */
#define UI_BG UI_BG_A(255)
#define UI_SHEET_A(a) UI_RGBA(21, 34, 44, a)     /* the quick menu's sheet, the reading bar */
#define UI_SHEET UI_SHEET_A(255)
#define UI_CARD UI_RGBA(24, 38, 48, 255)         /* cards and buttons at rest */
#define UI_ITEM UI_RGBA(30, 47, 58, 255)         /* list rows and buttons (theme_item) */
#define UI_CHIP UI_RGBA(34, 52, 64, 255)         /* small value chips in Options */
#define UI_HAIRLINE UI_RGBA(52, 70, 82, 255)     /* 1-pixel separators */
#define UI_TRACK UI_HAIRLINE                     /* a slider's empty track */
#define UI_HANDLE UI_RGBA(70, 90, 104, 255)      /* a sheet's grab handle */

/* Accent (cyan) and what goes on it */
#define UI_ACCENT_A(a) UI_RGBA(79, 195, 217, a)
#define UI_ACCENT UI_ACCENT_A(255)
#define UI_ACCENT_HALO UI_ACCENT_A(90)           /* the glow round a focused slider knob */
#define UI_ON_ACCENT UI_RGBA(4, 35, 43, 255)     /* text and icons on the accent */
#define UI_ON_FILL UI_RGBA(31, 74, 86, 255)      /* a toggle that is on (Auto, Skip) */
#define UI_FOCUS_FILL UI_RGBA(31, 58, 70, 255)   /* a focused row in Options */

/* Text */
#define UI_TEXT UI_RGBA(231, 241, 245, 255)
#define UI_DIM UI_RGBA(157, 178, 189, 255)       /* secondary text, unfocused labels */

/* Spacing (logical pixels) */
#define UI_PAD 14.0f   /* screen edge to content */
#define UI_GAP 10.0f   /* between tiles and buttons */

/* Corner radii */
#define UI_RADIUS_SMALL 8.0f   /* buttons under 40 pixels high */
#define UI_RADIUS 12.0f        /* buttons, rows, tiles */
#define UI_RADIUS_CARD 14.0f   /* cards and wide buttons */
#define UI_RADIUS_SHEET 20.0f  /* a sheet's top corners */
#define UI_RADIUS_PILL 22.0f   /* the big "Back to the story" pill */

/* The names the library introduced; still used throughout main.c */
#define LIB_BG UI_BG
#define LIB_CARD UI_CARD
#define LIB_ACCENT UI_ACCENT
#define LIB_TEXT UI_TEXT
#define LIB_DIM UI_DIM
#define LIB_ON_ACCENT UI_ON_ACCENT
#define LIB_PAD UI_PAD
#define LIB_GAP UI_GAP

#endif
