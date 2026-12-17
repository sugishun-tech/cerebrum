/*
  Stockfish, a UCI chess playing engine derived from Glaurung 2.1
  Copyright (C) 2004-2008 Tord Romstad (Glaurung author)
  Copyright (C) 2008-2015 Marco Costalba, Joona Kiiski, Tord Romstad
  Copyright (C) 2015-2016 Marco Costalba, Joona Kiiski, Gary Linscott, Tord Romstad

  Stockfish is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  Stockfish is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <assert.h>

#include "bitboard.h"
#include "types.h"

#include "kpk.h"
#include "kpk_data.h"

// A KPK bitbase index is an integer in [0, 196608).
//
// Information is mapped in a way that minimizes the number of iterations:
//
// bit  0- 5: white king square (from SQ_A1 to SQ_H8)
// bit  6-11: black king square (from SQ_A1 to SQ_H8)
// bit    12: side to move (WHITE or BLACK)
// bit 13-14: white pawn file (from FILE_A to FILE_D)
// bit 15-17: white pawn RANK_7 - rank
//            (from RANK_7 - RANK_7 to RANK_7 - RANK_2)
static unsigned bb_index(unsigned us, Square bksq, Square wksq, Square psq)
{
  return wksq | (bksq << 6) | (us << 12) | (file_of(psq) << 13) | ((RANK_7 - rank_of(psq)) << 15);
}

enum { INVALID = 126, DRAW = 127, DIST_MASK = 127 };

// The build-time table replaces the old startup retrograde pass.
void bitbases_init(void) {}

bool bitbases_probe(Square wksq, Square wpsq, Square bksq, Color us)
{
    assert(file_of(wpsq) <= FILE_D);
    return (progress[bb_index(us, bksq, wksq, wpsq)] & DIST_MASK) < INVALID;
}

// progress[i] = (least budget for optimal mate << 7) | distance.
// A shorter clock can sometimes force an earlier pawn push, which
// preserves the win at the cost of a longer mate. The sparse array
// contains every such improvement, sorted by (index, budget).
static int distance_with_clock(unsigned i, unsigned halfmoves)
{
    unsigned entry = progress[i];
    if (halfmoves <= 100 - KPK_MAX_HORIZON || (entry & DIST_MASK) >= INVALID)
        return entry & DIST_MASK;
    if (halfmoves >= 100) return DRAW;
    unsigned left = 100 - halfmoves;
    if ((entry >> 7) <= left) return entry & DIST_MASK;

    unsigned target = (i << 14) | (left << 7) | DIST_MASK;
    unsigned lo = 0, hi = sizeof slower / sizeof *slower;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (slower[mid] <= target) lo = mid + 1;
        else hi = mid;
    }
    if (!lo || (slower[lo - 1] >> 14) != i) return DRAW;
    return slower[lo - 1] & DIST_MASK;
}

Value kpk_lookup(const Position *pos, int ply)
{
    Square pawn = lsb(pieces_p(PAWN));
    Color strong = color_of(piece_on(pawn));
    int mirror = (strong == BLACK ? 56 : 0) ^ (file_of(pawn) > FILE_D ? 7 : 0);
    bool defend = stm() != strong;
    unsigned i = bb_index(defend, square_of(!strong,KING) ^ mirror,
                          square_of(strong,KING) ^ mirror, pawn ^ mirror);
    int d = distance_with_clock(i, rule50_count());
    if (d == DRAW) return VALUE_DRAW;
    if (d == INVALID || ply + d > MAX_MATE_PLY) return VALUE_NONE;
    return defend ? mated_in(ply+d) : mate_in(ply+d);
}
