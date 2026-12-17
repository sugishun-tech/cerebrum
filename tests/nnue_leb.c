// SPDX-License-Identifier: GPL-3.0-or-later
/* cc -std=c17 -D_GNU_SOURCE -DIS_64BIT -DUSE_SSE2 -DNNUE -O2 -pthread \
      -ffunction-sections -Wl,--gc-sections tests/nnue_leb.c -o build/test-leb */
#include "../src/sfnet.c"
#include <assert.h>

static uint8_t buf[21+4] = "COMPRESSED_LEB128";
static int16_t out[2];

static bool decode(uint32_t bytes, size_t n) {
    memcpy(buf+17, &bytes, 4);
    Reader r = {buf, 21+bytes};
    return leb(&r, out, n, 16) && !r.left;
}

// The vector decoders read 8 or 32 input bytes at a time. Exercise
// both phases of pair crossings, tails, and a scalar-only third byte.
static void groups(void) {
    enum { N = 8199 };
    static uint8_t data[21+3*N] = "COMPRESSED_LEB128";
    static int16_t ref[N], got[N + 1];
    uint32_t rng = 2931;
    for (unsigned run=0; run<24; ++run) {
        uint32_t bytes=0;
        for (int i=0; i<N; ++i) {
            rng = rng * 1664525u + 1013904223u;
            int x = (rng >> 18) - 8192;
            if ((rng & 15) < (run % 17)) x = (rng >> 25) - 64;
            if (run>16 && i==4096+(int)run) x=INT16_MIN;
            ref[i]=x;
            for (;;) {
                bool last = x>=-64 && x<64;
                data[21+bytes++] = (x&127) | (last ? 0 : 128);
                if (last) break;
                x >>= 7;
            }
        }
        memcpy(data+17,&bytes,4);
        Reader r={data,21+bytes};
        got[N]=32767;
        assert(leb(&r,got,N,16) && !r.left && !memcmp(got,ref,sizeof ref));
        assert(got[N]==32767);
        r=(Reader){data,21+bytes};
        assert(!leb(&r,got,N-1,16));
        --bytes;
        memcpy(data+17,&bytes,4);
        r=(Reader){data,21+bytes};
        assert(!leb(&r,got,N,16));
    }
    puts("PASS 24 large LEB128 blocks including split pairs, tails and truncation");
}

// Place a pair or triple at each offset in a 32-byte block. A leading
// continuation at offset 31 must not be lost on fallback or truncation.
static void crossings(void) {
    enum { N = 4096 };
    static uint8_t data[21+N+2] = "COMPRESSED_LEB128";
    static int16_t out[N+1];
    for (unsigned offset = 0; offset < 32; ++offset) {
        unsigned at = 32 + offset;
        for (unsigned length = 2; length <= 3; ++length) {
            memset(data+21, 0, N+2);
            uint8_t *p = data+21+at;
            p[0] = 0x80;
            p[1] = length == 2 ? 0x7f : 0x80;
            if (length == 3) p[2] = 0x7e;
            uint32_t bytes = N + length - 1;
            memcpy(data+17, &bytes, 4);
            Reader r = {data, 21+bytes};
            out[N] = 1234;
            assert(leb(&r, out, N, 16) && !r.left && out[N] == 1234);
            for (unsigned j = 0; j < N; ++j)
                assert(out[j] == (j != at ? 0 : length == 2 ? -128 : INT16_MIN));
            if (length == 3) {
                p[2] = 2; // +32768
                r = (Reader){data, 21+bytes};
                assert(!leb(&r, out, N, 16));
            }
        }
    }
    puts("PASS all 32 LEB128 offsets for pairs, triples and overflow");
}

int main(void) {
    groups();
    crossings();
    uint8_t *p = buf+21;
    for (int x=INT16_MIN; x<=INT16_MAX; ++x) {
        int v=x;
        unsigned len=0;
        for (;;) {
            bool last = v>=-64 && v<64;
            p[len++] = (v&127) | (last ? 0 : 128);
            if (last) break;
            v >>= 7;
        }
        assert(decode(len, 1) && out[0]==x);
        assert(!decode(len-1, 1));
        p[len++] = 1;
        assert(decode(len, 2) && out[0]==x && out[1]==1);
        assert(!decode(len, 1));
    }
    for (unsigned a=0; a<256; ++a) for (unsigned b=0; b<256; ++b) {
        p[0]=a; p[1]=b;
        assert(decode(2, 1)==(a>=128 && b<128));
        if (a>=128 && b<128)
            assert(out[0]==(int)(a-128) + 128*((int)b - (b>=64 ? 128 : 0)));
        assert(decode(2, 2)==(a<128 && b<128));
        if (a<128 && b<128) {
            assert(out[0]==(int)a-(a>=64 ? 128 : 0));
            assert(out[1]==(int)b-(b>=64 ? 128 : 0));
        }
    }
    p[0]=p[1]=128; p[2]=2;
    assert(!decode(3, 1)); // +32768
    p[0]=p[1]=255; p[2]=125;
    assert(!decode(3, 1)); // -32769
    puts("PASS signed LEB128 int16 domain, truncation, overflow and all two-byte inputs");
}
