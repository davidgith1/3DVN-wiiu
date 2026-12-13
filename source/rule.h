/* Rule (mask) wipes: a pixel's opacity from a greyscale mask as a wipe goes on. */
#ifndef RULE_H
#define RULE_H

/* 0-255 for a mask value 0-255 at `progress` 0-1 of the wipe, `soft` the width (in mask
   steps) of the blended edge: the dark parts of the mask come first; at 0 none is shown,
   at 1 all are. */
int rule_alpha(int mask, float progress, int soft);

#endif
