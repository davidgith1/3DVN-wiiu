#ifndef VN_THUMB_H
#define VN_THUMB_H

/* The library's scene thumbnails (SAVES_DIR/<game>_resume.jpg, written with the resume save):
   the middle 16:9 of a picture, scaled down to THUMB_W x THUMB_H, as a JPEG. */
#define THUMB_W 480
#define THUMB_H 270
#define THUMB_QUALITY 85   /* about 30-60 KB for scene art, against 390 KB for the BMP of before */

/* rgb: w x h pixels, 3 bytes each. Scales its largest middle 16:9 part to out_w x out_h
   (out: out_w * out_h * 3 bytes), each pixel the average of its area. 0 if too small. */
int thumb_scale(const unsigned char *rgb, int w, int h, unsigned char *out, int out_w, int out_h);

/* thumb_scale to THUMB_W x THUMB_H, then written as a JPEG to path through path.tmp (renamed
   over path once complete). 1 when written. */
int thumb_write(const char *path, const unsigned char *rgb, int w, int h);

#endif
