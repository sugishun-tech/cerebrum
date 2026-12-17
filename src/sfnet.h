// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CEREBRUM_SFNET_H
#define CEREBRUM_SFNET_H
#include <stddef.h>
#include "types.h"

// Load/free only while search is idle. Rejection preserves the existing net.
#ifdef SFNET_SHARED
// Only for the built-in image with both immutable int8 weight blocks
// contiguous and aligned. The image must remain valid until sfnet_free.
bool sfnet_load_embedded(const void *data, size_t size);
#endif
bool sfnet_load_memory(const void *data, size_t size);
bool sfnet_load(const char *path);
bool sfnet_loaded(void);
void sfnet_free(void);
int sfnet_eval(const Position *pos); // Cfish score units
int sfnet_cp(const Position *pos);   // SF19 static centipawns (side to move)
int sfnet_raw(const Position *pos);  // unscaled SF19 score for regression tests
#endif
