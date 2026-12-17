// SPDX-License-Identifier: GPL-3.0-or-later
// Verify the recurrence using the engine's legal move generator, including
// capture of the pawn, underpromotion and every clock near the draw limit.
#include <stdio.h>
#include "kpk.h"
#include "movegen.h"

static Position board;
static Stack stack[2];

static int check(Color strong) {
    Position *pos = &board;
    int legal = 0, won = 0, longest = 0, slower = 0;
    for (int a = 0; a < 64; ++a)
        for (int b = 0; b < 64; ++b) {
            if (distance(a, b) <= 1) continue;
            for (int p = 8; p < 56; ++p) {
                if (p == a || p == b) continue;
                for (int defend = 0; defend <= 1; ++defend) {
                    if (!defend && (attacks_from_pawn(p, strong) & sq_bb(b))) continue;
                    char fen[] = "11111111/11111111/11111111/11111111/11111111/11111111/11111111/11111111 w - - 0 1";
                    fen[9*(7-a/8)+a%8] = strong ? 'k' : 'K';
                    fen[9*(7-b/8)+b%8] = strong ? 'K' : 'k';
                    fen[9*(7-p/8)+p%8] = strong ? 'p' : 'P';
                    fen[72] = strong != defend ? 'b' : 'w';
                    pos_set(pos, fen, false);
                    ++legal;
                    Value normal = three_probe(pos, 0);
                    if (normal == VALUE_NONE) return 1;
                    if (normal) {
                        ++won;
                        longest = max(longest, VALUE_MATE-abs(normal));
                    }
                    ExtMove moves[MAX_MOVES];
                    ExtMove *end = generate_legal(pos, moves);
                    // h=0 represents a fresh clock, 75..99 cover all
                    // near-deadline transitions (maximum horizon 24).
                    Value best[26];
                    for (int j = 0; j < 26; ++j)
                        best[j] = end == moves ? (checkers() ? mated_in(0) : VALUE_DRAW)
                                               : -VALUE_INFINITE;
                    for (ExtMove *m = moves; m < end; ++m) {
                        bool pushes = type_of_p(moved_piece(m->move)) == PAWN;
                        do_move(pos, m->move, gives_check(pos, pos->st, m->move));
                        bool drawn = captured_piece() || pieces_pp(BISHOP, KNIGHT);
                        for (int j = 0; j < 26; ++j) {
                            pos->st->rule50 = pushes ? 0 : j ? 75+j : 1;
                            Value v = drawn ? VALUE_DRAW : three_probe(pos, 1);
                            if (v == VALUE_NONE) return 1;
                            best[j] = max(best[j], -v);
                        }
                        undo_move(pos, m->move);
                    }
                    for (int j = 0; j < 26; ++j) {
                        pos->st->rule50 = j ? 74+j : 0;
                        Value v = three_probe(pos, 0);
                        if (v != best[j]) {
                            fprintf(stderr, "%s, halfmoves %d, got %d want %d\n",
                                    fen, rule50_count(), v, best[j]);
                            return 1;
                        }
                        if (v && abs(v) < abs(normal)) ++slower;
                    }
                }
            }
        }
    printf("K%cvK: %d legal x 26 clocks, %d forced wins, %d draws, "
           "longest DTM %d plies, %d clock-sensitive longer wins\n",
           strong ? 'p' : 'P', legal, won, legal-won, longest, slower);
    return longest != 56 || won != 222564 || !slower;
}

int main(void) {
    psqt_init();
    bitboards_init();
    zob_init();
    bitbases_init();
    board.st = stack;
    return check(WHITE) || check(BLACK);
}
