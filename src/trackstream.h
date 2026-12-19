#ifndef TRACKSTREAM_H
#define TRACKSTREAM_H
#include "video_data.h"

void ts_load_J(void);                 /* display OFF: pinned tiles + junction nametable */
void ts_begin(unsigned char piece);   /* cursor -> first step of a piece */
void ts_apply(void);                  /* one step (1 m) forward; VBlank-first */

#endif
