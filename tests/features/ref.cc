// SPDX-License-Identifier: GPL-3.0-or-later
// Test driver only. Cerebrum itself does not link to this C++ program.
#include <algorithm>
#include <cstdio>
#include <random>
#include <vector>
#include "position.h"
#include "nnue/features/full_threats.h"
#include "nnue/features/pp_3wide.h"
#include "nnue/features/half_ka_v2_hm.h"

using namespace Stockfish;
using namespace Stockfish::Eval::NNUE::Features;
extern "C" void features_test_init();
extern "C" void test_sf(const uint8_t*, uint16_t*, uint16_t*);

int main() {
    Attacks::init();
    features_test_init();
    std::mt19937 g(4321);
    int loc[64];
    for (int i = 0; i < 64; i++)
        loc[i] = i;
    for (int iter = 0; iter < 100000; iter++) {
        std::shuffle(loc, loc + 64, g);
        Position p{};
        uint8_t board[64] = {};
        int n = g() % 31 + 2, np = 0;
        for (int i = 0; i < n; i++) {
            int a = loc[i];
            int piece;
            if (i < 2)
                piece = i == 0 ? W_KING : B_KING;
            else {
                int pt = 1 + g() % 5;
                piece = pt + 8 * (g() % 2);
            }
            if ((piece & 7) == PAWN) {
                if (a < 8 || a >= 56 || np == 16)
                    piece++;
                else
                    np++;
            }
            board[a] = piece;
            p.put_piece(Piece(piece), Square(a));
        }
        uint16_t white[1024], black[1024];
        test_sf(board, white, black);
        for (Color c : {WHITE, BLACK}) {
            uint16_t *arr = c == WHITE ? white : black;
            FullThreats::IndexList active;
            FullThreats::append_active_indices(c, p, active);
            PP_3Wide::append_active_indices(c, p, active);
            std::vector<uint16_t> idx(active.begin(), active.end());
            std::vector<uint16_t> out(arr + n + 1, arr + n + 1 + arr[n]);
            std::sort(idx.begin(), idx.end());
            std::sort(out.begin(), out.end());
            if (out != idx) {
                std::printf("Threat or pawn-pair difference at iteration %d color %d\n", iter, int(c));
                return 1;
            }
            int j = 0;
            for (int a = 0; a < 64; a++)
                if (board[a]) {
                    auto ref = HalfKAv2_hm::make_index(c, Square(a), Piece(board[a]), p.square<KING>(c));
                    if (arr[j++] != ref) {
                        std::printf("PSQ difference at iteration %d color %d\n", iter, int(c));
                        return 2;
                    }
                }
        }
    }
    std::puts("100000 synthetic boards matched for both perspectives");
}
