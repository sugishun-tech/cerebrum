// SPDX-License-Identifier: GPL-3.0-or-later
// Compare the two int16 vector decoders on nn-1a298aa575a0.nnue.
// Run sha256sum -c network.sha256 first. The fixed offset is for that file.
/* cc -std=c17 -O3 -D_GNU_SOURCE -DIS_64BIT -DUSE_SSE2 -DNNUE -pthread \
     -ffunction-sections -Wl,--gc-sections tools/bench_leb.c -o build/bench-leb */
#include <time.h>
#include "../src/sfnet.c"

#if defined(SFNET_MULTIVERSION) && !defined(SFNET_NO_AVX512)
enum { OFFSET = 66751725, BYTES = 30999940, COUNT = PSQ * L1 };
static uint8_t data[BYTES];
static int16_t result[COUNT], reference[COUNT];
static double cpu_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t)) abort();
    return t.tv_sec * 1000. + t.tv_nsec * 1e-6;
}

// Complete any unprocessed 1- and 2-byte values in this particular block.
// Longer values are covered by tests/nnue_leb.c, not this benchmark.
static void finish(const uint8_t *p, const uint8_t *end, size_t n) {
    for (size_t i = COUNT - n; i < COUNT; ++i) {
        if (p >= end) abort();
        unsigned v = *p++;
        int x = (int)(v ^ 64) - 64;
        if (v & 128) {
            if (p >= end || (*p & 128)) abort();
            x = (int)(v & 127) + ((int)(*p++ ^ 64) - 64) * 128;
        }
        result[i] = (int16_t)x;
    }
    if (p != end) abort();
}
int main(void) {
    if (!__builtin_cpu_supports("avx512vbmi2") || !__builtin_cpu_supports("avx512vl")
        || !__builtin_cpu_supports("avx512bw") || !__builtin_cpu_supports("avx512f")
        || !__builtin_cpu_supports("avx2") || !__builtin_cpu_supports("bmi2")
        || !__builtin_cpu_supports("popcnt") || !__builtin_cpu_supports("ssse3"))
        return 77;
    FILE *f = fopen("nn-1a298aa575a0.nnue", "rb");
    uint8_t tag[17];
    uint32_t length;
    if (!f || fseek(f, OFFSET, SEEK_SET) || fread(tag, 1, 17, f) != 17
        || memcmp(tag, "COMPRESSED_LEB128", 17) || fread(&length, 4, 1, f) != 1
        || length != BYTES || fread(data, 1, BYTES, f) != BYTES) return 2;
    fclose(f);
    finish(data, data + BYTES, COUNT);
    memcpy(reference, result, sizeof reference);
    puts("run,kernel,cpu_ms,vector_values,total_values");
    for (int i = 0; i <= 20; ++i)
        for (int k = 0; k < 2; ++k) {
            int wide = (i & 1) ^ k;
            const uint8_t *p = data;
            uint8_t *out = (uint8_t *)result;
            memset(result, 0x55, sizeof result);
            double t = cpu_ms();
            size_t n = (wide ? leb16_vbmi2 : leb16_groups)(&p, data+BYTES, &out, COUNT);
            finish(p, data+BYTES, n);
            t = cpu_ms() - t;
            if (memcmp(result, reference, sizeof result)) return 1;
            if (i) printf("%d,%s,%.6f,%zu,%d\n", i, wide ? "vbmi2" : "ssse3", t, COUNT - n, COUNT);
        }
}
#else
int main(void) { return 77; }
#endif
