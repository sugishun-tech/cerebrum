// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CEREBRUM_KXK_H
#define CEREBRUM_KXK_H
#include "position.h"

Value kxk_lookup(const Position *pos, int ply, Square major);
int kxk_extend(const Position *root, Move *pv, Value score);

// Fast rejection outside the exact three-man domain. The caller handles
// repetitions first and only passes legal positions with both kings.
INLINE Value kxk_probe(const Position *pos, int ply) {
    if (likely(pieces_p(PAWN) | pieces_pp(BISHOP, KNIGHT))) return VALUE_NONE;
    Bitboard majors = pieces_pp(QUEEN, ROOK);
    if (!majors || more_than_one(majors) || can_castle_any()) return VALUE_NONE;
    return kxk_lookup(pos, ply, lsb(majors));
}
#endif
