// SPDX-License-Identifier: GPL-3.0-or-later
// GNU CPU affinity functions need _GNU_SOURCE, which on glibc 2.38+ also
// opts into C23 numeric conversion. Keep C17 strtol/strtoull semantics and
// the older symbol versions so a Debian 13 build runs on Debian 12.
#if defined(__linux__)
#include <features.h>
#if defined(__GLIBC__) && defined(__GLIBC_USE_C23_STRTOL)
#undef __GLIBC_USE_C23_STRTOL
#define __GLIBC_USE_C23_STRTOL 0
#endif
#endif
