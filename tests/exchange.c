// SPDX-License-Identifier: GPL-3.0-or-later
// cc -std=c17 -O3 -D_GNU_SOURCE -DIS_64BIT -DUSE_SSE2 -DNNUE -pthread -Isrc -ffunction-sections -Wl,--gc-sections tests/exchange.c src/position.c src/bitboard.c src/movegen.c src/psqt.c src/misc.c -o /tmp/exchange
// python3 tests/board.py --corpus | /tmp/exchange
#include <stdio.h>
#include <string.h>
#include "movegen.h"
#include "position.h"
#include "tt.h"

// Only the null-move prefetch needs a table in this standalone test.
static Cluster cluster;
TranspositionTable TT = {.clusterCount = 1, .table = &cluster};

static Position board;
static Stack stack[34]; // initial move plus at most 30 captures
static unsigned failures;
static unsigned checked, swaps;

// Slow independent reference for the SEE convention. Rebuild the list
// of legal recaptures after every move, using the least valuable piece,
// the lowest origin square for ties and a queen on promotion. Either
// side may stop the exchange. This is not a minimax search of the game.
static int exchange(Position *pos, Move move) {
    if (type_of_m(move) == CASTLING) return 0;
    Square to = to_sq(move);
    int gain = type_of_m(move) == ENPASSANT ? PawnValueMg : PieceValue[MG][piece_on(to)];
    if (type_of_m(move) == PROMOTION)
        gain += PieceValue[MG][promotion_type(move)] - PawnValueMg;
    do_move(pos, move, gives_check(pos, pos->st, move));
    ExtMove list[MAX_MOVES], *end = generate_legal(pos, list);
    Move chosen = 0;
    int best = 64 * (KING + 1);
    for (ExtMove *p = list; p != end; ++p) {
        Move next = p->move;
        if (to_sq(next) != to || !is_capture(pos, next)) continue;
        if (type_of_m(next) == PROMOTION && promotion_type(next) != QUEEN) continue;
        int rank = type_of_p(moved_piece(next)) * 64 + from_sq(next);
        if (rank < best) {
            best = rank;
            chosen = next;
        }
    }
    int cost = chosen ? exchange(pos, chosen) : 0;
    undo_move(pos, move);
    return gain - (cost > 0 ? cost : 0);
}

static void verify_swaps(Position *pos, const char *fen) {
    ExtMove list[MAX_MOVES], *end = generate_legal(pos, list);
    for (ExtMove *p = list; p != end; ++p) {
        int score = exchange(pos, p->move);
        if (!see_test(pos, p->move, score) || see_test(pos, p->move, score + 1)) {
            if (failures < 10)
                fprintf(stderr, "Wrong SEE %04x, expected %d in %s\n", p->move, score, fen);
            failures++;
        }
        swaps++;
    }
}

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
    // Compare the quiet-check phase with the full (legal) list. This
    // includes rook checks delivered by Chess960 and orthodox castling.
    end = generate_quiet_checks(pos, list);
    for (p = list; p < end; ++p) {
        if (seen[p->move] || is_capture_or_promotion(pos, p->move)
            || (is_legal(pos, p->move) && !gives_check(pos, pos->st, p->move))) {
            fprintf(stderr, "Spurious quiet check %04x in %s\n", p->move, fen);
            failures++;
        }
        seen[p->move] = 1;
    }
    end = generate_quiets(pos, list);
    for (p = list; p < end; ++p) {
        if (!seen[p->move] && is_legal(pos, p->move) && gives_check(pos, pos->st, p->move)) {
            fprintf(stderr, "Missing quiet check %04x in %s\n", p->move, fen);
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
        // Vacating e4 creates a pin on the e5 rook or discovers check
        // against the king, so neither rook can play ...Rxd5.
        {"4k3/8/8/3pr3/4B3/8/8/K3R3 w - - 0 1",
         make_move(SQ_E4, SQ_D5), PawnValueMg},
        {"4k3/8/8/3p1r2/4B3/8/8/K3R3 w - - 0 1",
         make_move(SQ_E4, SQ_D5), PawnValueMg},
        // Here a second blocker remains, so ...Rxd5 is legal.
        {"4k3/8/4p3/3pr3/4B3/8/8/K3R3 w - - 0 1",
         make_move(SQ_E4, SQ_D5), PawnValueMg - BishopValueMg},
        // Castling can give a direct check with the rook on f1.
        {"5k2/8/8/8/8/8/8/4K2R w K - 0 1",
         make_castling(SQ_E1, SQ_H1), 0},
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
    // A pass changes the side, breaks repetition and preserves the
    // draw budget. A real non-zeroing move consumes the last halfmove.
    pos_set(pos, "4k3/8/8/8/8/8/8/K2RN3 w - - 99 1", false);
    pos->st->pliesFromNull = 3;
    Key original = raw_key();
    do_null_move(pos);
    if (rule50_count() != 99 || pos->st->pliesFromNull || stm() != BLACK
        || raw_key() != (original ^ zob.side)) {
        fprintf(stderr, "Wrong null-move state at halfmove 99\n");
        failures++;
    }
    undo_null_move(pos);
    Move quiet = make_move(SQ_E1, SQ_F3);
    do_move(pos, quiet, gives_check(pos, pos->st, quiet));
    if (rule50_count() != 100 || pos->st->pliesFromNull != 4) failures++;
    undo_move(pos, quiet);
    if (rule50_count() != 99 || raw_key() != original) failures++;
    char fen[256];
    while (fgets(fen, sizeof fen, stdin)) {
        pos_set(pos, fen, true);
        partition(pos, fen);
        verify_swaps(pos, fen);
    }
    if (failures || ferror(stdin)) {
        fprintf(stderr, "FAILED %u errors, %u legal-move SEE comparisons\n", failures, swaps);
        return 1;
    }
    printf("OK %u legal-move SEE comparisons via recursive recaptures\n", swaps);
    printf("OK %zu SEE thresholds, 100 TT predictions and %u move-picker partitions with quiet checks\n",
           sizeof cases / sizeof cases[0], checked);
}
