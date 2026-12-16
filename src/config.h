#ifndef CONFIG_H
#define CONFIG_H
#if defined(__AVX2__)
#define USE_AVX2 1
#endif
#if defined(__SSE4_1__)
#define USE_SSE41 1
#endif
#if defined(__SSSE3__)
#define USE_SSSE3 1
#endif
#ifdef __POPCNT__
#define USE_POPCNT 1
#endif
#ifdef __BMI2__
#define USE_PEXT 1
#endif

//#define LONG_MATES
#define PER_THREAD_CMH

#ifdef USE_PEXT
//#define BMI2_PLAIN
#define BMI2_FANCY
#else
//#define MAGIC_BLACK
#define MAGIC_PLAIN
//#define MAGIC_FANCY
//#define AVX2_BITBOARD
#endif

#endif
