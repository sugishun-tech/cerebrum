// SPDX-License-Identifier: GPL-3.0-or-later
// Exhaustive forward verification of the retrograde tables. Uses the
// engine's legal move generator, not the generator's predecessor masks.
#include <stdio.h>
#include "kxk.h"
#include "movegen.h"

static Position board;
static Stack stack[2];

static int check(int pt, int strong) {
    Position *pos = &board;
    int positions = 0, won = 0, longest = 0;
    for (int a = 0; a < 64; a++)
        for (int b = 0; b < 64; b++) {
            if (distance(a, b) <= 1) continue;
            for (int p = 0; p < 64; p++) {
                if (p == a || p == b) continue;
                for (int defend = 0; defend <= 1; defend++) {
                    char fen[] = "11111111/11111111/11111111/11111111/11111111/11111111/11111111/11111111 w - - 0 1";
                    fen[9*(7-a/8)+a%8] = strong ? 'k' : 'K';
                    fen[9*(7-b/8)+b%8] = strong ? 'K' : 'k';
                    fen[9*(7-p/8)+p%8] = PieceToChar[make_piece(strong, pt)];
                    fen[72] = strong != defend ? 'b' : 'w';
                    if (!defend && (attacks_bb(pt, p, sq_bb(a)) & sq_bb(b))) continue;
                    pos_set(pos, fen, false);
                    Value actual = kxk_probe(pos, 0);
                    ExtMove moves[MAX_MOVES];
                    ExtMove *end = generate_legal(pos, moves);
                    Value best = end == moves ? (checkers() ? mated_in(0) : VALUE_DRAW)
                                              : -VALUE_INFINITE;
                    for (ExtMove *m = moves; m < end; ++m) {
                        do_move(pos, m->move, gives_check(pos, pos->st, m->move));
                        Value child = captured_piece() ? VALUE_DRAW : kxk_probe(pos, 1);
                        undo_move(pos, m->move);
                        if (child == VALUE_NONE) return 1;
                        best = max(best, -child);
                    }
                    if (actual != best) {
                        fprintf(stderr, "%s: got %d want %d\n", fen, actual, best);
                        return 1;
                    }
                    positions++;
                    if (actual) {
                        int d = VALUE_MATE - abs(actual);
                        won++;
                        longest = max(longest, d);
                        if (d) {
                            pos->st->rule50 = 100 - d;
                            if (kxk_probe(pos, 0) != actual) return 1;
                            pos->st->rule50++;
                            if (kxk_probe(pos, 0) != VALUE_DRAW) return 1;
                        }
                    }
                }
            }
        }
    printf("K%cvK: %d legal, %d forced wins, %d draws, longest DTM %d plies\n",
           PieceToChar[make_piece(strong, pt)], positions, won, positions-won, longest);
    return longest != (pt == QUEEN ? 20 : 32);
}

int main(void) {
    psqt_init();
    bitboards_init();
    zob_init();
    board.st = stack;
    return check(ROOK, WHITE) || check(ROOK, BLACK) ||
           check(QUEEN, WHITE) || check(QUEEN, BLACK);
}
