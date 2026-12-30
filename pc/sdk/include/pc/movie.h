#ifndef PC_MOVIE_H
#define PC_MOVIE_H

/* PC-only: the movies' picture, scaled smoothly (pc/main/movie_picture.cpp).
 *
 * The movies on the disc are 640x448. The game reads them pixel by pixel as they are drawn, which on a
 * large screen shows every pixel as a square. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* GCHW_VD::iDraw: makes a frame, given as its brightness (w x h) and blue and red differences (w/2 x h/2), into one
 * picture up to three times the size and loads it as texture 0. FALSE if it can't be: draw it as the game does. */
BOOL pcMoviePicture(const u8* luma, const u8* blue, const u8* red, int w, int h);

#ifdef __cplusplus
}
#endif

#endif
