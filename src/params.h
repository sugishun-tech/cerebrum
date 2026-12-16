// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
typedef struct {
#define P(k,d,l,h,r,g,t) int k;
#include "params.def"
#undef P
} Parameters;
extern Parameters tuning;
#ifdef FROZEN
#include "frozen.h"
#define PARAM(name) FIXED_##name
#else
#define PARAM(name) (tuning.name)
#endif
extern bool extended_mode;
void params_uci(void);
bool params_set(const char *, const char *);
void params_cli(int *argc, char **argv);
