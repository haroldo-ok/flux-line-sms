#ifndef TRACKSTREAM_H
#define TRACKSTREAM_H
#include "video_data.h"

extern unsigned int ts_step;          /* steps applied since the grid (0 = VID_START) */
void ts_load_start(void);             /* display OFF */
void ts_apply(void);                  /* one step forward; VBlank-first */

#endif
