// SPDX-License-Identifier: GPL-3.0-or-later
// Build with the test-core compiler flags and board sources plus src/sf_features.c.
// Compare every accumulator lane after branch changes, skipped nodes, and
// ring wraparound. The reference rebuild uses neither deltas nor SIMD kernels.
#include "../src/sfnet.c"
#include "movegen.h"

struct settings delayedSettings;
static Position board;
static Stack stack[128];
static unsigned checked;
static uint32_t seed = 0x55aae675;

static uint32_t next_random(void) {
    seed = seed * 1664525u + 1013904223u;
    return seed >> 8;
}

static int verify(const Position *pos) {
    const unsigned slot = (square_of(WHITE,KING) + 11u * square_of(BLACK,KING)) & 63u;
    int actual = sfnet_raw(pos);
    SFFeatures full[2];
    sf_features(pos, full);
    uint8_t x[L1];
    int bucket = (popcount(pieces()) - 1) / 4;
    uint32_t psqt[2];
    for (unsigned side = 0; side < 2; ++side) {
        unsigned color = pos->sideToMove ^ side;
        Cache fresh = {0};
        memcpy(fresh.sums, net->bias, sizeof fresh.sums);
        const SFFeatures *f = full + color;
        update(&fresh, NULL, 0, f->psq, f->n_psq, 1);
        update(&fresh, NULL, 0, f->threat, f->n_threat, 0);
        const Cache *cached = &kings[slot]->c[color];
        if (memcmp(fresh.sums, cached->sums, sizeof fresh.sums) ||
            memcmp(fresh.psqt, cached->psqt, sizeof fresh.psqt)) {
            fprintf(stderr, "Accumulator mismatch at sample %u side %u\n", checked, side);
            return 1;
        }
        psqt[side] = fresh.psqt[bucket];
        for (int i = 0; i < L1/2; ++i) {
            int a = clipped((int16_t)fresh.sums[i], 255);
            int b = clipped((int16_t)fresh.sums[i + L1/2], 255);
            x[side * (L1/2) + i] = a * b >> 9;
        }
    }
    Layer *saved = layer;
    layer = layer_portable;
#ifdef SFNET_MULTIVERSION
    bool vnni = use_vnni;
    use_vnni = false;
#endif
    int expected = propagate(&net->head[bucket], x) + (int32_t)(psqt[0] - psqt[1]) / 32;
#ifdef SFNET_MULTIVERSION
    use_vnni = vnni;
#endif
    layer = saved;
    if (actual != expected) {
        fprintf(stderr, "Sample %u raw score %d expected %d\n", checked, actual, expected);
        return 1;
    }
    ++checked;
    return 0;
}

int main(int argc, char **argv) {
    bitboards_init();
    psqt_init();
    zob_init();
    if (argc != 2 || !sfnet_load(argv[1])) {
        fprintf(stderr, "Expected the path of a valid NNUE network\n");
        return 2;
    }
    static char start[] = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    Position *pos = &board;
    for (int game=0; game<96; ++game) {
        pos->st = stack;
        pos_set(pos, start, false);
        Move path[128];
        for (int ply=0; ply<100; ++ply) {
            pos->st->ply = ply;
            if (ply % 7 != 3 && verify(pos)) return 1;
            ExtMove moves[MAX_MOVES];
            int count = generate_legal(pos, moves) - moves;
            if (!count) break;
            // Explore one sibling, then resume the main branch.
            if (ply % 3 == 0) {
                Move alt = moves[next_random() % count].move;
                do_move(pos, alt, gives_check(pos, pos->st, alt));
                pos->st->ply = ply+1;
                if (verify(pos)) return 1;
                undo_move(pos, alt);
            }
            path[ply] = moves[next_random() % count].move;
            do_move(pos, path[ply], gives_check(pos, pos->st, path[ply]));
        }
        while (pos->st > stack) {
            undo_move(pos, path[(pos->st - stack) - 1]);
            if (pos->st->ply % 4 == 0 && verify(pos)) return 1;
        }
        if (game % 13 == 0) ++generation;
    }
    sfnet_free();
    printf("PASS %u cached accumulators and scores against full recomputation\n", checked);
    return 0;
}
