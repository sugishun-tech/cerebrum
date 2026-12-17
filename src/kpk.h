// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CEREBRUM_KPK_H
#define CEREBRUM_KPK_H
#include "kxk.h"

Value kpk_lookup(const Position *pos, int ply);

// As with KXK the caller checks history-dependent draws first.
INLINE Value three_probe(const Position *pos, int ply) {
    if (likely(pieces_pp(BISHOP, KNIGHT))) return VALUE_NONE;
    if (!pieces_p(PAWN)) return kxk_probe(pos, ply);
    if (pieces_pp(ROOK, QUEEN) || more_than_one(pieces_p(PAWN)) || can_castle_any())
        return VALUE_NONE;
    return kpk_lookup(pos, ply);
}
#endif
