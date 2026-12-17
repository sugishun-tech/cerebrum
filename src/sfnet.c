/*
 * Cerebrum C implementation of the Stockfish 19 evaluator.
 * Derived from src/nnue, src/evaluate.cpp and src/uci.cpp in Stockfish sf_19.
 * Copyright (C) 2004-2026 The Stockfish developers (see AUTHORS).
 * Copyright (C) 2026 The Cerebrum contributors.
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Provided without warranty. See LICENSE for the GNU GPL.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#include <sys/mman.h>
#include "settings.h"
#endif
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(SFNET_SCALAR)
#define SFNET_MULTIVERSION
#include <immintrin.h>
#endif
#include "position.h"
#include "sfnet.h"
#include "sf_features.h"

enum { L1 = 1024, PSQ = 22528, THREAT = 59808, PAIR = 4560,
       TPP = THREAT + PAIR, BUCKETS = 8 };
typedef struct {
    _Alignas(64) int32_t b0[32], b1[32];
    int8_t w0[L1/4][128], w1[64/4][128], w2[128];
    int32_t b2;
} Head;
typedef struct {
    _Alignas(64) int16_t bias[L1], psq[PSQ][L1];
#ifdef SFNET_SHARED
    const int8_t (*tpp)[L1];
#else
    int8_t tpp[TPP][L1];
#endif
    int32_t psqt[PSQ][BUCKETS], tppt[TPP][BUCKETS];
    Head head[BUCKETS];
#ifdef SFNET_SHARED
    // Only external networks need a private copy of the uncompressed rows.
    _Alignas(64) int8_t owned[][L1];
#endif
} Net;

static Net *net;
static void select_kernels(void);
static uint64_t generation;
static bool initialized;

typedef struct { const uint8_t *ptr; size_t left; } Reader;

static bool take(Reader *r, void *dst, size_t n) {
    if (n > r->left) return false;
    if (dst) memcpy(dst, r->ptr, n);
    r->ptr += n;
    r->left -= n;
    return true;
}

// Debian x86-64 target. Refuse big-endian input hosts instead of silently
// misreading the little-endian headers and int32 dense biases.
static bool tag(Reader *r, uint32_t expected) {
    uint32_t v;
    return take(r, &v, 4) && v == expected;
}

#ifdef SFNET_MULTIVERSION
// Signed LEB128 in the large PSQ block is almost entirely one- and
// two-byte values. A byte-shuffle decodes up to eight lanes together.
// Leave any unfinished pair for the next group, and long encodings for
// the checked scalar decoder. No padding required on either buffer.
__attribute__((target("ssse3")))
static size_t leb16_groups(const uint8_t **input, const uint8_t *end,
                           uint8_t **output, size_t n) {
    typedef struct {
        _Alignas(16) uint8_t shuffle[16];
        int16_t scale[8];
    } Layout;
    Layout map[256];
    uint8_t count[256];
    for (unsigned mask = 0; mask < 256; ++mask) {
        if (mask & (mask >> 1)) continue;
        Layout *row = map + mask;
        memset(row, 0, sizeof *row);
        int j = 0;
        for (int k = 0; k < 8; ++k) {
            if ((mask >> k) & 1) continue;
            bool pair = k && ((mask >> (k - 1)) & 1);
            row->shuffle[2*j] = pair ? k - 1 : 0x80;
            row->shuffle[2*j+1] = k;
            row->scale[j++] = pair ? 128 : 1;
        }
        count[mask] = j;
    }
    const uint8_t *p = *input;
    uint8_t *out = *output;
    while (end - p >= 8 && n >= 8) {
        __m128i bytes = _mm_loadl_epi64((const __m128i *)p);
        unsigned mask = _mm_movemask_epi8(bytes);
        if (mask & (mask >> 1)) break;
        const Layout *row = map + mask;
        __m128i x = _mm_shuffle_epi8(bytes, _mm_load_si128((const __m128i *)row->shuffle));
        // Low byte carries the first seven bits of a pair or zero.
        // Sign-extend the last seven bits before applying its weight.
        __m128i high = _mm_srai_epi16(_mm_slli_epi16(x, 1), 9);
        __m128i v = _mm_add_epi16(_mm_and_si128(x, _mm_set1_epi16(127)),
                         _mm_mullo_epi16(high, _mm_load_si128((const __m128i *)row->scale)));
        _mm_storeu_si128((__m128i *)out, v);
        out += 2 * count[mask];
        p += 8 - (mask >> 7);
        n -= count[mask];
    }
    *input = p;
    *output = out;
    return n;
}

#ifndef SFNET_NO_AVX512
// Each terminating byte completes one signed value. Compress those bytes
// and their immediate predecessors with the same mask. PEXT identifies
// which compacted lanes are two-byte values. A pair of continuation bits
// is left for the checked scalar decoder, including across vector edges.
__attribute__((target("avx2,avx512f,avx512bw,avx512vl,avx512vbmi2,bmi2,popcnt")))
static size_t leb16_vbmi2(const uint8_t **input, const uint8_t *end,
                          uint8_t **output, size_t n) {
    const uint8_t *p = *input;
    uint8_t *out = *output;
    __m256i prev = _mm256_setzero_si256();
    while (end - p >= 32 && n >= 32) {
        __m256i b = _mm256_loadu_si256((const __m256i *)p);
        // Prepend the last byte of the previous vector without reading
        // before the buffer. PALIGNR operates in independent 128-bit lanes.
        __m256i a = _mm256_alignr_epi8(b, _mm256_permute2x128_si256(prev, b, 0x21), 15);
        unsigned first = _mm256_movemask_epi8(a);
        unsigned continuation = _mm256_movemask_epi8(b);
        if (first & continuation) break;
        unsigned terminal = ~continuation;
        __m256i hi = _mm256_maskz_compress_epi8(terminal, b);
        __m256i lo = _mm256_maskz_compress_epi8(terminal, a);
        __mmask32 pairs = _pext_u32(first, terminal);
        // Move bit 6 into the sign position, then sign-extend to 16 bits.
        __m512i y = _mm512_cvtepi8_epi16(_mm256_add_epi8(hi, hi));
        __m512i z = _mm512_cvtepi8_epi16(_mm256_and_si256(lo, _mm256_set1_epi8(127)));
        y = _mm512_srai_epi16(y, 1);
        y = _mm512_mask_slli_epi16(y, pairs, y, 7);
        y = _mm512_mask_add_epi16(y, pairs, y, z);
        _mm512_storeu_si512(out, y);
        unsigned used = __builtin_popcount(terminal);
        out += 2 * used;
        n -= used;
        p += 32;
        prev = b;
    }
    // Include any unfinished final pair in the scalar tail.
    *input = p - (p != *input && (p[-1] & 128));
    *output = out;
    return n;
}
#endif
#endif

static bool leb(Reader *r, void *dst, size_t n, int bits) {
    static const char marker[] = "COMPRESSED_LEB128";
    uint32_t bytes;
    if (r->left < sizeof marker - 1 ||
        memcmp(r->ptr, marker, sizeof marker - 1) ||
        !take(r, NULL, sizeof marker - 1) || !take(r, &bytes, 4) ||
        bytes < n || bytes > r->left) return false;
    const uint8_t *p = r->ptr, *end = p + bytes;
    uint8_t *out = dst;
    // Common signed 16-bit weights use one or two bytes. Decode these
    // pairs without branching on the length of each value. Any longer
    // encodings and the final byte pass through the checked decoder.
    if (bits == 16) {
#ifdef SFNET_MULTIVERSION
        if (n >= 4096) {
#ifndef SFNET_NO_AVX512
            if (__builtin_cpu_supports("avx512vbmi2") && __builtin_cpu_supports("avx512vl")
                && __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("avx512f")
                && __builtin_cpu_supports("avx2") && __builtin_cpu_supports("bmi2")
                && __builtin_cpu_supports("popcnt"))
                n = leb16_vbmi2(&p, end, &out, n);
            else
#endif
            if (__builtin_cpu_supports("ssse3"))
                n = leb16_groups(&p, end, &out, n);
        }
#endif
        while (n && end - p >= 2) {
            unsigned a = p[0], b = p[1];
            if (a & b & 128) break;
            int one = (int)(a ^ 64) - 64;
            int two = (int)(a & 127) + ((int)(b ^ 64) - 64) * 128;
            int16_t value = (int16_t)(a & 128 ? two : one);
            memcpy(out, &value, 2);
            out += 2;
            p += 1 + (a >> 7);
            --n;
        }
    }
    for (size_t i = 0; i < n; ++i) {
        int64_t value = 0;
        int shift = 0;
        uint8_t c;
        do {
            if (p == end || shift >= bits) return false;
            c = *p++;
            value |= (int64_t)(c & 127) << shift;
            shift += 7;
        } while (c & 128);
        if (c & 64) value -= INT64_C(1) << shift;
        if (bits == 16) {
            if (value < INT16_MIN || value > INT16_MAX) return false;
            int16_t x = (int16_t)value;
            memcpy(out, &x, 2);
            out += 2;
        } else {
            if (value < INT32_MIN || value > INT32_MAX) return false;
            int32_t x = (int32_t)value;
            memcpy(out, &x, 4);
            out += 4;
        }
    }
    return p == end && take(r, NULL, bytes);
}

// Prepack each group of four input bytes against all 32 destinations.
// This gives both SIMD kernels contiguous aligned loads.
static bool load_layer(Reader *r, int32_t bias[32], int8_t w[][128], int n) {
    if (!take(r, bias, 32 * 4) || r->left < (size_t)n * 32) return false;
    for (int j = 0; j < 32; ++j) {
        // Keep head arithmetic bounded even for untrusted input weights.
        if (bias[j] < -100000000 || bias[j] > 100000000) return false;
        for (int i = 0; i < n / 4; ++i)
            memcpy(w[i] + 4*j, r->ptr + j*n + 4*i, 4);
    }
    return take(r, NULL, 32*n);
}

static bool load_threats(Reader *r, Net *m, bool embedded) {
#ifdef SFNET_SHARED
    if (embedded) {
        // nnue.c packs the two int8 matrices next to each other. All
        // compressed blocks still pass through the checked LEB decoder.
        if ((uintptr_t)r->ptr % 64 != 0 || !take(r, NULL, TPP * L1))
            return false;
        m->tpp = (const int8_t (*)[L1])(const void *)(r->ptr - TPP * L1);
        return leb(r, m->tppt, THREAT * BUCKETS, 32);
    }
    int8_t (*dst)[L1] = m->owned;
    m->tpp = (const int8_t (*)[L1])dst;
#else
    int8_t (*dst)[L1] = m->tpp;
#endif
    return take(r, dst, THREAT * L1) &&
           leb(r, m->tppt, THREAT * BUCKETS, 32) &&
           take(r, dst + THREAT, PAIR * L1);
}

static bool unpack(Reader r, Net *m, bool embedded) {
    uint32_t length;
    if (!tag(&r, 0x6a448afa) || !tag(&r, 0xa85b2205) ||
        !take(&r, &length, 4) || !take(&r, NULL, length) ||
        !tag(&r, 0xcb685313) ||
        !leb(&r, m->bias, L1, 16)) return false;
    if (!load_threats(&r, m, embedded)) return false;
    if (!leb(&r, m->tppt + THREAT, PAIR * BUCKETS, 32) ||
        !leb(&r, m->psq, PSQ * L1, 16) ||
        !leb(&r, m->psqt, PSQ * BUCKETS, 32)) return false;
    for (int k = 0; k < BUCKETS; ++k) {
        Head *h = &m->head[k];
        if (!tag(&r, 0x63337116) ||
            !load_layer(&r, h->b0, h->w0, L1) ||
            !load_layer(&r, h->b1, h->w1, 64) ||
            !take(&r, &h->b2, 4) ||
            !take(&r, h->w2, sizeof h->w2)) return false;
    }
    return !r.left;
}

// Ask Linux for transparent huge pages before writing the decoded
// weights. Search reads widely separated rows, which can exhaust a TLB
// of ordinary pages. The hint needs neither privileges nor a reserved
// pool. Keep the same allocation and free() contract on every path.
static Net *allocate_net(bool embedded) {
    size_t size = sizeof(Net);
#ifdef SFNET_SHARED
    if (!embedded) size += (size_t)TPP * L1;
#endif
#if defined(__linux__) && defined(MADV_HUGEPAGE)
    if (delayedSettings.largePages) {
        const size_t page = 2u * 1024 * 1024;
        const size_t bytes = (size + page - 1) / page * page;
        Net *p = aligned_alloc(page, bytes);
        if (p) {
            (void)madvise(p, bytes, MADV_HUGEPAGE);
            return p;
        }
    }
#endif
    return aligned_alloc(64, size);
}

static bool load_net(const void *data, size_t size, bool embedded) {
    if (!data || size < TPP * L1 || size > 256u * 1024 * 1024) return false;
    Net *next = allocate_net(embedded);
    if (!next) return false;
    if (!unpack((Reader){data, size}, next, embedded)) {
        free(next);
        return false;
    }
    if (!initialized) {
        sf_features_init();
        select_kernels();
        initialized = true;
    }
    free(net);
    net = next;
    ++generation;
    return true;
}

#ifdef SFNET_SHARED
bool sfnet_load_embedded(const void *data, size_t size) {
    return load_net(data, size, true);
}
#endif

bool sfnet_load_memory(const void *data, size_t size) {
    return load_net(data, size, false);
}

bool sfnet_load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    long length = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    bool ok = false;
    if (length >= TPP * L1 && length <= 256 * 1024 * 1024 &&
        !fseek(f, 0, SEEK_SET)) {
        size_t n = (size_t)length;
        void *data = malloc(n);
        ok = data && fread(data, 1, n, f) == n && sfnet_load_memory(data, n);
        free(data);
    }
    fclose(f);
    return ok;
}

bool sfnet_loaded(void) { return net != NULL; }
void sfnet_free(void) { free(net); net = NULL; }

typedef struct {
    _Alignas(64) uint16_t sums[L1];
    uint32_t psqt[BUCKETS];
} Cache;

// A pair of accumulators plus just the board portion of Position. The
// large search histories are never copied. An index collision can only
// trigger a fresh difference calculation or rebuild, never a stale score.
enum { SNAP_BYTES = offsetof(Position, castlingRightsMask) - offsetof(Position, byTypeBB) };
typedef struct {
    Cache c[2];
    _Alignas(8) uint8_t snapshot[SNAP_BYTES];
    uint64_t stamp;
    unsigned ply;
} Pair;
// Keep recent ancestors across sibling searches. A direct-mapped
// fallback preserves king-specific states when a king moves. The hints
// may be stale after a transposition or a new root. Comparison of the
// complete position below is mandatory even on a matching hint.
enum { HISTORY_SLOTS = 16 };
static _Thread_local Pair pairs_cache[64 + HISTORY_SLOTS];
static _Thread_local Pair *ancestors[HISTORY_SLOTS];
static _Thread_local Pair *kings[64];

// This is only a cost hint. The exact delta, including both kings,
// is checked again before any accumulator is reused.
static unsigned distance_to(const Pair *entry, const Position *pos) {
#if defined(SFNET_MULTIVERSION) && defined(__AVX512BW__)
    enum { OFFSET = offsetof(Position, board) - offsetof(Position, byTypeBB) };
    __m512i a = _mm512_loadu_si512(entry->snapshot + OFFSET);
    __m512i b = _mm512_loadu_si512(pos->board);
    Bitboard changed = _mm512_cmpneq_epi8_mask(a,b);
    return changed & pieces_p(KING) ? 65 : popcount(changed);
#else
    Bitboard b[KING+1], old_white;
    memcpy(b, entry->snapshot, sizeof b);
    memcpy(&old_white, entry->snapshot + offsetof(Position, byColorBB)
                                         - offsetof(Position, byTypeBB), sizeof old_white);
    Bitboard changes = old_white ^ pieces_c(WHITE);
    if ((b[KING] ^ pieces_p(KING)) | (changes & pieces_p(KING)))
        return 65;
    for (int i=PAWN;i<=QUEEN;++i) changes |= b[i]^pieces_p(i);
    return popcount(changes);
#endif
}
static _Thread_local Position scratch;

#ifdef SFNET_MULTIVERSION
// Accumulate a tile in registers across changed rows. Each weight row
// participates exactly once, including duplicates in the threat multiset.
static bool wide, use_avx2;
__attribute__((target("avx2"))) static inline
void update_psqt(Cache *c, const Cache *source, const SFFeatures *sub, const SFFeatures *add) {
    // Warm four lines of each large weight row while these same row
    // indices are needed for the small positional contributions.
    __m256i p = _mm256_load_si256((const __m256i *)source->psqt);
    for (unsigned i=0; i<sub->n_psq; ++i) {
        for (int j = 0; j < L1; j += 256)
            __builtin_prefetch(&net->psq[sub->psq[i]][j], 0, 3);
        p = _mm256_sub_epi32(p, _mm256_load_si256((const __m256i *)net->psqt[sub->psq[i]]));
    }
    for (unsigned i=0; i<add->n_psq; ++i) {
        for (int j = 0; j < L1; j += 256)
            __builtin_prefetch(&net->psq[add->psq[i]][j], 0, 3);
        p = _mm256_add_epi32(p, _mm256_load_si256((const __m256i *)net->psqt[add->psq[i]]));
    }
    for (unsigned i=0; i<sub->n_threat; ++i) {
        for (int j = 0; j < L1; j += 256)
            __builtin_prefetch(&net->tpp[sub->threat[i]][j], 0, 3);
        p = _mm256_sub_epi32(p, _mm256_load_si256((const __m256i *)net->tppt[sub->threat[i]]));
    }
    for (unsigned i=0; i<add->n_threat; ++i) {
        for (int j = 0; j < L1; j += 256)
            __builtin_prefetch(&net->tpp[add->threat[i]][j], 0, 3);
        p = _mm256_add_epi32(p, _mm256_load_si256((const __m256i *)net->tppt[add->threat[i]]));
    }
    _mm256_store_si256((__m256i *)c->psqt,p);
}

__attribute__((target("avx512f,avx512bw")))
static void apply_delta(Cache *c, const Cache *source,
                        const SFFeatures *sub, const SFFeatures *add, uint8_t *x) {
    update_psqt(c,source,sub,add);
    // Traverse the changed row list just once, in feature order. 32
    // vectors cover the full accumulator. This trades a small number
    // of register spills for contiguous 1 or 2 KiB reads, including the
    // upper half that would otherwise be revisited in another pass.
    enum { N = L1/32 };
    __m512i v[N];
    #pragma GCC unroll 32
    for (int k=0; k<N; ++k)
        v[k] = _mm512_load_si512(source->sums + k*32);
    for (unsigned i=0; i<sub->n_psq; ++i) {
        const int16_t *w = net->psq[sub->psq[i]];
        #pragma GCC unroll 32
        for (int k=0; k<N; ++k)
            v[k] = _mm512_sub_epi16(v[k], _mm512_load_si512(w+k*32));
    }
    for (unsigned i=0; i<add->n_psq; ++i) {
        const int16_t *w = net->psq[add->psq[i]];
        #pragma GCC unroll 32
        for (int k=0; k<N; ++k)
            v[k] = _mm512_add_epi16(v[k], _mm512_load_si512(w+k*32));
    }
    for (unsigned i=0; i<sub->n_threat; ++i) {
        const int8_t *w = net->tpp[sub->threat[i]];
        #pragma GCC unroll 32
        for (int k=0; k<N; ++k) {
            __m256i z = _mm256_load_si256((const __m256i *)(w+k*32));
            v[k] = _mm512_sub_epi16(v[k], _mm512_cvtepi8_epi16(z));
        }
    }
    for (unsigned i=0; i<add->n_threat; ++i) {
        const int8_t *w = net->tpp[add->threat[i]];
        #pragma GCC unroll 32
        for (int k=0; k<N; ++k) {
            __m256i z = _mm256_load_si256((const __m256i *)(w+k*32));
            v[k] = _mm512_add_epi16(v[k], _mm512_cvtepi8_epi16(z));
        }
    }
    #pragma GCC unroll 32
    for (int k=0; k<N; ++k)
        _mm512_store_si512(c->sums+k*32, v[k]);
    __m512i zero=_mm512_setzero_si512(), cap=_mm512_set1_epi16(255);
    #pragma GCC unroll 16
    for (int i=0; i<L1/2; i+=32) {
        __m512i a=v[i/32];
        __m512i b=v[i/32+N/2];
        a=_mm512_max_epi16(zero,_mm512_min_epi16(cap,a));
        b=_mm512_max_epi16(zero,_mm512_min_epi16(cap,b));
        __m512i z=_mm512_srli_epi16(_mm512_mullo_epi16(a,b),9);
        _mm256_storeu_si256((__m256i *)(x+i),_mm512_cvtepi16_epi8(z));
    }
}

// Keep the AVX2 transform available in the portable executable. The
// smaller register file fits eight vectors. Packus works per 128-bit
// lane so a final permutation restores the original feature order.
__attribute__((target("avx2")))
static void transform_avx2(Cache *c, const Cache *source,
                           const SFFeatures *sub, const SFFeatures *add, uint8_t *x) {
    update_psqt(c,source,sub,add);
    enum { N = 8 };
    for (int off=0; off<L1; off+=N*16) {
        __m256i v[N];
        for (int k=0; k<N; ++k)
            v[k]=_mm256_load_si256((const __m256i *)(source->sums+off+k*16));
        for (unsigned i=0; i<sub->n_psq; ++i) {
            const int16_t *w=net->psq[sub->psq[i]] + off;
            for (int k=0; k<N; ++k)
                v[k]=_mm256_sub_epi16(v[k],_mm256_load_si256((const __m256i *)(w+k*16)));
        }
        for (unsigned i=0; i<add->n_psq; ++i) {
            const int16_t *w=net->psq[add->psq[i]] + off;
            for (int k=0; k<N; ++k)
                v[k]=_mm256_add_epi16(v[k],_mm256_load_si256((const __m256i *)(w+k*16)));
        }
        for (unsigned i=0; i<sub->n_threat; ++i) {
            const int8_t *w=net->tpp[sub->threat[i]] + off;
            for (int k=0; k<N; ++k) {
                __m128i t = _mm_load_si128((const __m128i *)(w+k*16));
                v[k]=_mm256_sub_epi16(v[k],_mm256_cvtepi8_epi16(t));
            }
        }
        for (unsigned i=0; i<add->n_threat; ++i) {
            const int8_t *w=net->tpp[add->threat[i]] + off;
            for (int k=0; k<N; ++k) {
                __m128i t = _mm_load_si128((const __m128i *)(w+k*16));
                v[k]=_mm256_add_epi16(v[k],_mm256_cvtepi8_epi16(t));
            }
        }
        for (int k=0; k<N; ++k)
            _mm256_store_si256((__m256i *)(c->sums+off+k*16),v[k]);
    }
    __m256i zero=_mm256_setzero_si256(), cap=_mm256_set1_epi16(255);
    for (int i=0; i<L1/2; i+=32) {
        __m256i z[2];
        for (int k=0; k<2; ++k) {
            const uint16_t *t = c->sums + i + 16*k;
            __m256i a=_mm256_load_si256((const __m256i *)t);
            __m256i b=_mm256_load_si256((const __m256i *)(t+L1/2));
            a=_mm256_max_epi16(zero,_mm256_min_epi16(cap,a));
            b=_mm256_max_epi16(zero,_mm256_min_epi16(cap,b));
            z[k]=_mm256_srli_epi16(_mm256_mullo_epi16(a,b),9);
        }
        __m256i packed=_mm256_packus_epi16(z[0],z[1]);
        _mm256_storeu_si256((__m256i *)(x+i),_mm256_permute4x64_epi64(packed,0xd8));
    }
}
#endif

static void update(Cache *restrict c, const uint16_t *sub, unsigned ns,
                   const uint16_t *add, unsigned na, int isPsq) {
    if (!(ns+na)) return;
    for (unsigned i = 0; i < ns; ++i) {
        unsigned id = sub[i];
        const int32_t *p = isPsq ? net->psqt[id] : net->tppt[id];
        for (int j = 0; j < BUCKETS; ++j) c->psqt[j] -= p[j];
        if (isPsq)
            for (int j = 0; j < L1; ++j) c->sums[j] -= net->psq[id][j];
        else
            for (int j = 0; j < L1; ++j) c->sums[j] -= net->tpp[id][j];
    }
    for (unsigned i = 0; i < na; ++i) {
        unsigned id = add[i];
        const int32_t *p = isPsq ? net->psqt[id] : net->tppt[id];
        for (int j = 0; j < BUCKETS; ++j) c->psqt[j] += p[j];
        if (isPsq)
            for (int j = 0; j < L1; ++j) c->sums[j] += net->psq[id][j];
        else
            for (int j = 0; j < L1; ++j) c->sums[j] += net->tpp[id][j];
    }
}

static int clipped(int x, int high) {
    return x < 0 ? 0 : x > high ? high : x;
}

static uint32_t transform(Cache *c, const Cache *source, const SFFeatures *sub, const SFFeatures *add,
                          uint8_t *x, int bucket) {
#ifdef SFNET_MULTIVERSION
    if (wide) {
        apply_delta(c,source,sub,add,x);
        return c->psqt[bucket];
    }
    if (use_avx2) {
        transform_avx2(c,source,sub,add,x);
        return c->psqt[bucket];
    }
#endif
    if (source != c) *c = *source;
    update(c, sub->psq, sub->n_psq, add->psq, add->n_psq, 1);
    update(c, sub->threat, sub->n_threat, add->threat, add->n_threat, 0);
    for (int i = 0; i < L1/2; ++i) {
        int a = clipped((int16_t)c->sums[i], 255);
        int b = clipped((int16_t)c->sums[i + L1/2], 255);
        x[i] = (uint8_t)(a * b >> 9);
    }
    return c->psqt[bucket];
}

// CPU dispatch occurs only at initialization. The portable executable
// itself requires no AVX support. SFNET_SCALAR forces the reference kernel.
typedef void Layer(const uint8_t *, int, const int32_t *, const int8_t (*)[128], int32_t *);
static Layer *layer;
#ifdef SFNET_MULTIVERSION
__attribute__((target("avx2")))
static void layer_avx2(const uint8_t *x, int n, const int32_t *bias,
                       const int8_t w[][128], int32_t result[32]) {
    __m256i a[4];
    for (int k = 0; k < 4; ++k)
        a[k] = _mm256_load_si256((const __m256i *)(bias + k*8));
    // Collect 16 groups at once. Every activation byte is in [0,127],
    // so a nonzero group compares greater than zero as a signed dword.
    for (int base=0; base<n/4; base+=16) {
        unsigned mask=0xffff;
        if (n>64) {
            const __m256i *p = (const __m256i *)(x+4*base);
            __m256i lo = _mm256_cmpgt_epi32(_mm256_loadu_si256(p),_mm256_setzero_si256());
            __m256i hi = _mm256_cmpgt_epi32(_mm256_loadu_si256(p+1),_mm256_setzero_si256());
            mask = _mm256_movemask_ps(_mm256_castsi256_ps(lo))
                 | (_mm256_movemask_ps(_mm256_castsi256_ps(hi)) << 8);
        }
        while (mask) {
            int i=base+__builtin_ctz(mask);
            mask &= mask-1;
            int32_t v;
            memcpy(&v, x + i*4, 4);
            __m256i y = _mm256_set1_epi32(v);
            for (int k=0; k<4; ++k) {
                __m256i wk = _mm256_load_si256((const __m256i *)(w[i] + k*32));
                __m256i pair = _mm256_maddubs_epi16(y, wk);
                a[k] = _mm256_add_epi32(a[k], _mm256_madd_epi16(pair, _mm256_set1_epi16(1)));
            }
        }
    }
    for (int k = 0; k < 4; ++k)
        _mm256_storeu_si256((__m256i *)(result + k*8), a[k]);
}
#endif

static void layer_portable(const uint8_t *x, int n, const int32_t *bias,
                           const int8_t w[][128], int32_t result[32]) {
    memcpy(result, bias, 32 * sizeof *bias);
    for (int i = 0; i < n/4; ++i) {
        const uint8_t *a = x + 4*i;
        if (!(a[0] | a[1] | a[2] | a[3])) continue;
        for (int j = 0; j < 32; ++j) {
            const int8_t *b = w[i] + j*4;
            result[j] += a[0]*b[0] + a[1]*b[1] + a[2]*b[2] + a[3]*b[3];
        }
    }
}

#ifdef SFNET_MULTIVERSION
// VNNI short head. Keep all 32 lanes of both hidden layers resident
// and preserve their original order for the direct skip connection.
#define VNNI_ATTR __attribute__((target("avx512f,avx512bw,avx512vnni")))
static bool use_vnni;
VNNI_ATTR static inline __m512i activated(__m512i a, __m512i b, int shift) {
    __m512i y = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtsepi32_epi16(a)),
                                   _mm512_cvtsepi32_epi16(b), 1);
    __m512i q = _mm512_srli_epi16(_mm512_mulhi_epi16(y,y), 2*shift - 9);
    __m512i c = _mm512_srli_epi16(_mm512_max_epi16(y,_mm512_setzero_si512()), shift);
    return _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtsepi16_epi8(q)),
                              _mm512_cvtsepi16_epi8(c), 1);
}
VNNI_ATTR static int propagate_vnni(const Head *h, const uint8_t x[L1]) {
    __m512i a = _mm512_load_si512(h->b0), b = _mm512_load_si512(h->b0+16);
    // One bit per group of four activations. Group four masks
    // to cut down on unpredictable loop exits. A second pair of
    // accumulators shortens the dependency chain of the dot product.
    __m512i c0 = _mm512_setzero_si512(), d0 = c0;
    for (unsigned offset=0; offset<L1; offset+=256) {
        const uint8_t *block = x + offset;
        const int8_t (*row)[128] = h->w0 + offset/4;
        uint64_t mask = 0;
        for (unsigned j=0; j<4; ++j) {
            __m512i q = _mm512_loadu_si512(block + j*64);
            mask |= (uint64_t)_mm512_test_epi32_mask(q,q) << (16*j);
        }
        if (!mask) continue;
        for (;;) {
            unsigned i = __builtin_ctzll(mask);
            int32_t v;
            memcpy(&v, block+i*4, 4);
            __m512i y = _mm512_set1_epi32(v);
            a = _mm512_dpbusd_epi32(a, y, _mm512_load_si512(row[i]));
            b = _mm512_dpbusd_epi32(b, y, _mm512_load_si512(row[i]+64));
            if (!(mask &= mask - 1)) break;
            i = __builtin_ctzll(mask);
            memcpy(&v, block+i*4, 4);
            y = _mm512_set1_epi32(v);
            c0 = _mm512_dpbusd_epi32(c0, y, _mm512_load_si512(row[i]));
            d0 = _mm512_dpbusd_epi32(d0, y, _mm512_load_si512(row[i]+64));
            if (!(mask &= mask - 1)) break;
        }
    }
    a = _mm512_add_epi32(a,c0);
    b = _mm512_add_epi32(b,d0);
    __m128i skip = _mm512_extracti32x4_epi32(b, 3);
    int diff = _mm_extract_epi32(skip, 2) - _mm_extract_epi32(skip, 3);
    __m512i z = activated(a,b,7);
    _Alignas(64) int32_t bytes[16];
    _mm512_store_si512(bytes,z);
    a = _mm512_load_si512(h->b1);
    b = _mm512_load_si512(h->b1+16);
    __m512i c = _mm512_setzero_si512(), d = c;
    for (int i=0; i<16; i+=2) {
        __m512i y = _mm512_set1_epi32(bytes[i]);
        __m512i t = _mm512_set1_epi32(bytes[i+1]);
        a = _mm512_dpbusd_epi32(a,y,_mm512_load_si512(h->w1[i]));
        b = _mm512_dpbusd_epi32(b,y,_mm512_load_si512(h->w1[i]+64));
        c = _mm512_dpbusd_epi32(c,t,_mm512_load_si512(h->w1[i+1]));
        d = _mm512_dpbusd_epi32(d,t,_mm512_load_si512(h->w1[i+1]+64));
    }
    a = _mm512_add_epi32(a,c);
    b = _mm512_add_epi32(b,d);
    __m512i last = activated(a,b,6);
    __m512i sum = _mm512_dpbusd_epi32(_mm512_setzero_si512(), z, _mm512_load_si512(h->w2));
    sum = _mm512_dpbusd_epi32(sum, last, _mm512_load_si512(h->w2+64));
    int64_t y = (int64_t)_mm512_reduce_add_epi32(sum) + h->b2 + diff;
    return (int)(y * 600 / 16384);
}
#endif

static void select_kernels(void) {
    layer = layer_portable;
#ifdef SFNET_MULTIVERSION
#ifndef SFNET_NO_AVX512
    wide = __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw");
#endif
    use_avx2 = __builtin_cpu_supports("avx2");
    if (use_avx2) layer = layer_avx2;
    use_vnni = wide && __builtin_cpu_supports("avx512vnni");
#endif
}

static void activate(const int32_t *in, uint8_t *out, int shift) {
    for (int i = 0; i < 32; ++i) {
        int v = in[i] < -32768 ? -32768 : in[i] > 32767 ? 32767 : in[i];
        out[i] = clipped(v*v >> (2*shift + 7), 127);
        out[i+32] = clipped(v >> shift, 127);
    }
}

static int propagate(const Head *h, const uint8_t x[L1]) {
#ifdef SFNET_MULTIVERSION
    if (use_vnni) return propagate_vnni(h,x);
#endif
    int32_t a[32], b[32];
    uint8_t z[128];
    layer(x, L1, h->b0, h->w0, a);
    activate(a, z, 7);
    layer(z, 64, h->b1, h->w1, b);
    activate(b, z+64, 6);
    int sum = 0;
    for (int j = 0; j < 128; ++j) sum += h->w2[j] * z[j];
    int64_t y = (int64_t)sum + h->b2 + a[30] - a[31];
    return (int)(y * 600 / 16384);
}

static int run(const Position *pos, int *psqt) {
    SFFeatures sub[2], add[2];
    _Alignas(64) uint8_t x[L1];
    *psqt = 0;
    if (!net || !pieces_cp(WHITE, KING) || !pieces_cp(BLACK, KING)) return 0;
    int bucket = clipped((popcount(pieces()) - 1) / 4, 7);
    int s = pos->sideToMove;
    unsigned slot = (square_of(WHITE,KING) + 11u * square_of(BLACK,KING)) & 63u;
    unsigned ply = pos->st ? pos->st->ply : 0;
    unsigned prev = (ply + HISTORY_SLOTS - 1) % HISTORY_SLOTS;
    if (!kings[slot]) kings[slot] = &pairs_cache[slot];
    Pair *entry = kings[slot], *source = entry;
    // A check or a TT hit often suppresses evaluation at the previous
    // ply. Try the grandparent too, unless the current cache already
    // differs in at most the two squares of an ordinary move.
    if (ply) {
        unsigned best = entry->stamp == generation ? distance_to(entry,pos) : 65;
        for (unsigned i=0; i<2 && best>2; ++i) {
            Pair *candidate = ancestors[(prev - i) % HISTORY_SLOTS];
            if (candidate && candidate->stamp == generation) {
                unsigned cost = distance_to(candidate,pos);
                if (cost < best) {
                    source = candidate;
                    best = cost;
                }
            }
        }
    }
    // When descending, retire the previous king slot into the ring.
    // Swapping pointers saves a 4 KiB accumulator copy. The source can
    // be either the retired entry or the new destination itself.
    if (entry->stamp == generation && entry->ply < ply) {
        unsigned index = entry->ply % HISTORY_SLOTS;
        Pair *spare = ancestors[index] ? ancestors[index] : &pairs_cache[64+index];
        ancestors[index] = entry;
        entry = kings[slot] = spare;
    }
    entry->ply = ply;
    if (source->stamp == generation)
        memcpy((char *)&scratch + offsetof(Position, byTypeBB), source->snapshot, SNAP_BYTES);
    if (source->stamp != generation || !sf_feature_delta(&scratch, pos, sub, add)) {
        source = entry;
        sf_features(pos, add);
        for (int k=0; k<2; ++k) {
            Cache *c = &entry->c[k];
            memcpy(c->sums, net->bias, sizeof c->sums);
            memset(c->psqt, 0, sizeof c->psqt);
            sub[k].n_psq = sub[k].n_threat = 0;
        }
    }
    entry->stamp = generation;
    memcpy(entry->snapshot, (const char *)pos + offsetof(Position, byTypeBB), SNAP_BYTES);
    uint32_t us = transform(&entry->c[s], &source->c[s], sub+s, add+s, x, bucket);
    uint32_t them = transform(&entry->c[1-s], &source->c[1-s], sub+1-s, add+1-s, x + L1/2, bucket);
    *psqt = (int32_t)(us - them) / 32;
    return propagate(&net->head[bucket], x);
}

int sfnet_raw(const Position *pos) {
    int psqt;
    int v = run(pos, &psqt);
    return v + psqt;
}

static int scaled_eval(const Position *pos, int units) {
    int psqt;
    int positional = run(pos, &psqt);
    int64_t v = psqt + positional;
    v -= v * abs(psqt - positional) / 18236;
    int p = popcount(pieces_p(PAWN)), n = popcount(pieces_p(KNIGHT));
    int b = popcount(pieces_p(BISHOP)), r = popcount(pieces_p(ROOK));
    int q = popcount(pieces_p(QUEEN));
    v += v * (534*p + 781*n + 825*b + 1276*r + 2538*q) / 91000;
    v -= v * rule50_count() / 199;
    // Zero optimism. Match SF19 static eval, with Cfish units instead
    // of integer centipawns so as not to lose search resolution.
    double m = (17 + clipped(p + 3*(n+b) + 5*r + 9*q - 17, 61)) / 58.0;
    double a = ((-142.72052667*m + 372.35176398)*m - 340.71073572)*m + 415.23490212;
    if (v > 31506) v = 31506;
    if (v < -31506) v = -31506;
    double scaled = v * units / a;
    const int bound = VALUE_TB_WIN_IN_MAX_PLY - 2;
    return scaled < -bound ? -bound : scaled > bound ? bound :
           (int)(scaled + (scaled < 0 ? -0.5 : 0.5));
}

int sfnet_eval(const Position *pos) { return scaled_eval(pos, PawnValueEg); }
int sfnet_cp(const Position *pos) { return scaled_eval(pos, 100); }
