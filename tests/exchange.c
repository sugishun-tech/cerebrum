// SPDX-License-Identifier: GPL-3.0-or-later
// cc -std=c17 -O3 -D_GNU_SOURCE -DIS_64BIT -DUSE_SSE2 -DNNUE -pthread -Isrc -ffunction-sections -Wl,--gc-sections tests/exchange.c src/position.c src/bitboard.c src/movegen.c src/psqt.c src/misc.c -o /tmp/exchange
// python3 tests/board.py --corpus | /tmp/exchange
#include <stdio.h>
#include <string.h>
#include "movegen.h"
#include "position.h"

static Position board;
static Stack stack[2];
static unsigned failures;
static unsigned checked;

// At a non-check node the two move-picker phases must be disjoint and
// complete. In particular, none of the promotions can be skipped when
// the search omits quiet moves.
static void partition(const Position *pos, const char *fen) {
    if (checkers()) return;
    static unsigned char seen[65536];
    ExtMove list[MAX_MOVES], *p;
    ExtMove *all = generate_non_evasions(pos, list);
    size_t count = all - list;
    for (p = list; p < all; p++) seen[p->move] = 1;
    ExtMove *split = generate_captures(pos, list);
    ExtMove *end = generate_quiets(pos, split);
    if (end - list != (ptrdiff_t)count) {
        fprintf(stderr, "Wrong total for %s\n", fen);
        failures++;
    }
    for (p = list; p < end; p++) {
        if (!seen[p->move] || (p < split) != is_capture_or_promotion(pos, p->move)) {
            fprintf(stderr, "Wrong stage or duplicate %04x in %s\n", p->move, fen);
            failures++;
        }
        seen[p->move] = 0;
    }
    checked++;
}

int main(void) {
    Position *pos = &board;
    psqt_init();
    bitboards_init();
    zob_init();
    pos->st = stack;
    struct Case { char *fen; Move move; int expected; };
    struct Case cases[] = {
        // The pinned rook can recapture on the e-file but not the d-file.
        {"4k3/4r3/8/8/3Q4/8/8/K3R3 w - - 0 1",
         make_move(SQ_D4, SQ_E5), -QueenValueMg + RookValueMg},
        {"4k3/8/8/4r3/8/8/8/K2QR3 w - - 0 1",
         make_move(SQ_D1, SQ_D5), 0},
        // EP can win a pawn or expose the x-ray of a rook via its victim.
        {"4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1",
         make_enpassant(SQ_E5, SQ_D6), PawnValueMg},
        {"4k3/8/8/3pP3/8/8/K7/3r4 w - d6 0 1",
         make_enpassant(SQ_E5, SQ_D6), 0},
        // Promotion gain, promotion capture, immediate recapture.
        {"7k/P7/8/8/8/8/8/4K3 w - - 0 1",
         make_promotion(SQ_A7, SQ_A8, QUEEN), QueenValueMg - PawnValueMg},
        {"r6k/1P6/8/8/8/8/8/4K3 w - - 0 1",
         make_promotion(SQ_B7, SQ_A8, KNIGHT), RookValueMg + KnightValueMg - PawnValueMg},
        {"8/Pk6/8/8/8/8/8/4K3 w - - 0 1",
         make_promotion(SQ_A7, SQ_A8, QUEEN), -PawnValueMg},
        {"6k1/8/8/8/8/8/2p5/K7 b - - 0 1",
         make_promotion(SQ_C2, SQ_C1, BISHOP), BishopValueMg - PawnValueMg},
        // A recapturing pawn can also promote.
        {"7k/8/8/8/8/8/1p6/n1R4K w - - 0 1",
         make_move(SQ_C1, SQ_A1), KnightValueMg - RookValueMg - QueenValueMg + PawnValueMg},
        {"7k/8/8/8/8/8/1p6/q1R4K w - - 0 1",
         make_move(SQ_C1, SQ_A1), PawnValueMg - RookValueMg},
        // White's queen can capture after the pawn promotes. The bonus
        // cancels when the new piece is immediately lost.
        {"7k/8/8/8/8/8/1p6/q1R1Q2K w - - 0 1",
         make_move(SQ_C1, SQ_A1), QueenValueMg - RookValueMg + PawnValueMg},
    };
    for (unsigned i = 0; i < sizeof cases/sizeof cases[0]; ++i) {
        struct Case *c = &cases[i];
        pos_set(pos, c->fen, false);
        if (!is_pseudo_legal(pos, c->move) || !is_legal(pos, c->move)
            || (attackers_to(square_of(!stm(), KING)) & pieces_c(stm()))) {
            fprintf(stderr, "Illegal fixture %u\n", i);
            failures++;
            continue;
        }
        partition(pos, c->fen);
        if (!see_test(pos, c->move, c->expected) || see_test(pos, c->move, c->expected + 1)) {
            fprintf(stderr, "Wrong SEE, expected %d in %s\n", c->expected, c->fen);
            failures++;
        }
    }
    // A quiet, reversible move changes the TT key at bucket boundaries.
    // No special moves, EP fields or castling rights in these fixtures.
    pos_set(pos, "4k3/8/8/8/8/8/8/K2RN3 w - - 0 1", false);
    for (int n = 0; n < 100; ++n) {
        pos->st->rule50 = n;
        Move m = make_move(SQ_E1, SQ_F3);
        Key expected = key_after(pos, m);
        do_move(pos, m, gives_check(pos, pos->st, m));
        if (key() != expected) {
            fprintf(stderr, "Wrong prefetch key after halfmove %d\n", n);
            failures++;
        }
        undo_move(pos, m);
    }
    char fen[256];
    while (fgets(fen, sizeof fen, stdin)) {
        pos_set(pos, fen, true);
        partition(pos, fen);
    }
    if (failures || ferror(stdin)) return 1;
    printf("OK %zu SEE thresholds, 100 TT predictions and %u disjoint move-picker partitions\n",
           sizeof cases / sizeof cases[0], checked);
}
