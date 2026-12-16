// SPDX-License-Identifier: GPL-3.0-or-later
#include "sf_features.h"

void features_test_init(void)
{
    bitboards_init();
    sf_features_init();
}

// Send PSQ, count, threat indices over the C ABI. No position struct
// crosses the boundary between the two libraries.
void test_sf(const uint8_t *board, uint16_t *w, uint16_t *b)
{
    Position p = {0};
    for (unsigned s = 0; s < 64; s++)
        if (board[s]) {
            p.board[s] = board[s];
            p.byTypeBB[board[s] & 7] |= 1ULL << s;
            p.byTypeBB[0] |= 1ULL << s;
            p.byColorBB[board[s] >> 3] |= 1ULL << s;
        }
    SFFeatures feat[2];
    sf_features(&p, feat);
    for (int c = 0; c < 2; c++) {
        uint16_t *out = c == 0 ? w : b;
        for (unsigned i = 0; i < feat[c].n_psq; i++)
            *out++ = feat[c].psq[i];
        *out++ = feat[c].n_threat;
        for (unsigned i = 0; i < feat[c].n_threat; i++)
            *out++ = feat[c].threat[i];
    }
}
