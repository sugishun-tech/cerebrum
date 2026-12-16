// SPDX-License-Identifier: GPL-3.0-or-later
// Compare old + additions against new + removals as multisets. A square
// mutation need not be reachable in one move or even legal chess.
#include "sf_features.h"
#include <stdio.h>

static uint32_t state = 4321;
static unsigned next_random(void)
{
    state = 1664525u * state + 1013904223u;
    return state >> 8;
}

static void fill(Position *p, const uint8_t board[64])
{
    memset(p, 0, sizeof *p);
    for (unsigned s = 0; s < 64; ++s) {
        Piece pc = board[s];
        if (!pc)
            continue;
        p->board[s] = pc;
        p->byTypeBB[0] |= sq_bb(s);
        p->byTypeBB[type_of_p(pc)] |= sq_bb(s);
        p->byColorBB[color_of(pc)] |= sq_bb(s);
        p->pieceCount[pc]++;
    }
}

static void require(int cond, unsigned iter, const char *what)
{
    if (!cond) {
        fprintf(stderr, "error at iteration %u: %s\n", iter, what);
        exit(EXIT_FAILURE);
    }
}

static void verify(const uint8_t before[64], const uint8_t after[64], unsigned iter)
{
    static int count[65536];
    Position a, b;
    fill(&a, before);
    fill(&b, after);
    SFFeatures src[2], dst[2], sub[2], add[2];
    require(sf_feature_delta(&a, &b, sub, add), iter, "unexpected refresh");
    sf_features(&a, src);
    sf_features(&b, dst);
    for (int c = 0; c < 2; c++) {
        SFFeatures *f[] = {src+c, add+c, dst+c, sub+c};
        for (int t = 0; t < 2; t++) {
            for (int pass = 0; pass < 2; ++pass)
                for (int k = 0; k < 4; ++k) {
                    unsigned n = t ? f[k]->n_threat : f[k]->n_psq;
                    const uint16_t *idx = t ? f[k]->threat : f[k]->psq;
                    require(n <= (t ? 512u : 64u), iter, "list overflow");
                    for (unsigned j = 0; j < n; ++j) {
                        unsigned id = idx[j];
                        require(id < (t ? 64368u : 22528u), iter, "feature out of range");
                        if (!pass)
                            count[id] += k < 2 ? 1 : -1;
                        else
                            require(!count[id], iter, t ? "threat or PP mismatch" : "PSQ mismatch");
                    }
                }
        }
    }
}

static bool pawn_ok(unsigned pc, unsigned s)
{
    return type_of_p(pc) != PAWN || (s >= 8 && s < 56);
}

int main(void)
{
    bitboards_init();
    sf_features_init();
    uint8_t before[64] = {[4]=W_KING, [60]=B_KING, [36]=W_PAWN,
                          [35]=B_PAWN, [3]=W_ROOK, [59]=B_ROOK};
    uint8_t after[64];
    memcpy(after, before, sizeof after);
    after[36] = after[35] = 0;
    after[43] = W_PAWN;
    verify(before, after, 0);  // en passant with an opened file
    before[36] = W_KNIGHT;
    after[36] = B_KNIGHT;
    verify(before, after, 1);  // same piece type, different owner
    before[48] = W_PAWN;
    after[56] = W_QUEEN;
    verify(before, after, 2);  // promotion
    Position a, b;
    SFFeatures sub[2], add[2];
    fill(&a, before);
    after[4] = 0;
    after[5] = W_KING;
    fill(&b, after);
    require(!sf_feature_delta(&a, &b, sub, add), 3, "king move needs refresh");
    memcpy(after, before, sizeof after);
    for (int s = 8; s < 23; s++)
        after[s] = W_BISHOP;
    fill(&b, after);
    require(!sf_feature_delta(&a, &b, sub, add), 4, "large change needs refresh");

    for (unsigned iter = 5; iter < 100005; iter++) {
        unsigned squares[64];
        for (unsigned s = 0; s < 64; ++s)
            squares[s] = s;
        memset(before, 0, sizeof before);
        unsigned n = 2 + next_random() % 31, np = 0;
        for (unsigned i = 0; i < n; i++) {
            unsigned j = i + next_random() % (64 - i);
            unsigned s = squares[j];
            squares[j] = squares[i];
            squares[i] = s;
            unsigned pt = 1 + next_random() % 5;
            if (pt == PAWN && (!pawn_ok(pt, s) || np == 16))
                ++pt;
            unsigned pc = i == 0 ? W_KING : i == 1 ? B_KING : make_piece(next_random() % 2, pt);
            before[s] = pc;
            np += type_of_p(pc) == PAWN;
        }
        memcpy(after, before, sizeof after);
        unsigned steps = next_random() % 8;
        for (unsigned j = 0; j < steps; j++) {
            unsigned u = next_random() % 64, v = next_random() % 64;
            unsigned x = after[u], y = after[v];
            if (u == v || type_of_p(x) == KING || type_of_p(y) == KING
                || !pawn_ok(x, v) || !pawn_ok(y, u))
                continue;
            // Exchange, move or capture. Sometimes change color or promote.
            unsigned mode = next_random() % 4;
            after[u] = mode == 0 ? y : 0;
            after[v] = !x ? 0 : mode == 1 ? (x ^ 8) : mode == 2 ? W_QUEEN : x;
        }
        verify(before, after, iter);
    }
    puts("100003 incremental updates matched both perspectives, 2 refresh guards passed");
}
