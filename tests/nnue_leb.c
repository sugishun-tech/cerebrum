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

int main(void) {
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
