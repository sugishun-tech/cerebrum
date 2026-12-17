// SPDX-License-Identifier: GPL-3.0-or-later
#include "kpk.h"
#include "kxk_data.h"

static unsigned transpose(unsigned s) {
    return (s >> 3) | ((s & 7) << 3);
}

Value kxk_lookup(const Position *pos, int ply, Square major) {
    Color strong = color_of(piece_on(major));
    unsigned a = square_of(strong, KING);
    unsigned mirror = ((a & 4) ? 7 : 0) ^ ((a & 32) ? 56 : 0);
    a ^= mirror;
    unsigned b = square_of(!strong, KING) ^ mirror;
    unsigned p = major ^ mirror;
    if ((a >> 3) > (a & 7)) {
        a = transpose(a);
        b = transpose(b);
        p = transpose(p);
    }
    unsigned group = (a & 7) * ((a & 7) + 1) / 2 + (a >> 3);
    bool defend = stm() != strong;
    unsigned index = (p << 7) | (b << 1) | defend;
    int d = distances[pieces_p(QUEEN) != 0][group][index];
    if (d == 254) return VALUE_NONE;
    // No winning line has a zeroing move. Mate on halfmove 100
    // takes precedence over the opponent's draw claim.
    if (d == 255 || (d && rule50_count() + d > 100)) return VALUE_DRAW;
    if (ply + d > MAX_MATE_PLY) return VALUE_NONE;
    return defend ? mated_in(ply + d) : mate_in(ply + d);
}

// Reconstruct a principal variation for the GUI on a private position.
// Continue across KPK promotion. The longest KPK DTM is 56 half-moves;
// leave extra room for clock-constrained wins.
// These lookups do not count as searched nodes. Only follow moves that
// keep the distance-to-mate score, with alternating sign, unchanged.
#include "movegen.h"
int kxk_extend(const Position *root, Move *pv, Value score) {
    int end = VALUE_MATE - abs(score);
    if (end < 2 || end > 64 || three_probe(root, 0) == VALUE_NONE) return 1;
    Stack states[65];
    Position copy = {0};
    memcpy(&copy, root, offsetof(Position, moveList));
    Position *pos = &copy;
    pos->st = states;
    memcpy(states, root->st, StateSize);
    pos_set_check_info(pos);
    do_move(pos, pv[0], gives_check(pos, pos->st, pv[0]));
    if (three_probe(pos, 1) != -score) return 1;
    int n = 1;
    while (n < end) {
        ExtMove list[MAX_MOVES], *last = generate_legal(pos, list);
        ExtMove *m = list;
        for (; m < last; m++) {
            do_move(pos, m->move, gives_check(pos, pos->st, m->move));
            if (three_probe(pos, n + 1) == (n & 1 ? score : -score)) break;
            undo_move(pos, m->move);
        }
        if (m == last) break;
        pv[n++] = m->move;
    }
    return n;
}
