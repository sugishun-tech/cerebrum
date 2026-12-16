/*
  Cerebrum. SF19 NNUE feature extraction for the Cfish board representation.
  Derived from src/nnue/features of Stockfish sf_19, in particular
  full_threats, half_ka_v2_hm and pp_3wide.
  Copyright (C) 2004-2026 The Stockfish developers (see AUTHORS file)

  Stockfish is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  Stockfish is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program. If not, see <https://www.gnu.org/licenses/>.
*/

#include "sf_features.h"

enum { PAIR_BASE = 59808 };
static Bitboard bands[8];
static uint16_t pairs[96][96];
static uint16_t psq_xor[2][64][16];
static uint16_t base[16][16][2];
// Empty-board attack offsets. Non-pawns share both colors. A pawn's
// direction chooses row 0 or 1 instead of the usual piece type.
static uint16_t edge[6][64][64];

void sf_features_init(void)
{
    static const int targets[6] = {0, 4, 10, 8, 8, 10};
    static const int target_id[6][6] = {
        {-1,-1,-1,-1,-1,-1},
        {-1,-1, 0,-1, 1,-1},
        {-1, 0, 1, 2, 3, 4},
        {-1, 0, 1, 2, 3,-1},
        {-1, 0, 1, 2, 3,-1},
        {-1, 0, 1, 2, 3, 4},
    };

    for (int f = 0; f < 8; f++)
        bands[f] = file_bb(f) | adjacent_files_bb(f);

    // A king's relative rank and mirrored file select one of 32 buckets.
    // All offsets are multiples of 64. Include the low six orientation
    // bits in the same table and a single XOR finishes the calculation.
    for (unsigned c = 0; c < 2; c++)
        for (unsigned k = 0; k < 64; k++) {
            unsigned flip = c * 56 + ((k & 4) ? 0 : 7);
            unsigned bucket = 4 * (7 - rank_of(k ^ flip)) + (7 - file_of(k ^ flip));
            for (unsigned pc = 1; pc <= B_KING; pc++) {
                unsigned pt = type_of_p(pc);
                if (!pt || pt > KING)
                    continue;
                unsigned group = pt == KING ? 10 : 2 * (pt - 1) + (color_of(pc) ^ c);
                psq_xor[c][k][pc] = (bucket * 11 + group) * 64 + flip;
            }
        }

    for (unsigned i = 0; i < 96; i++)
        for (unsigned j = 0; j < i; j++)
            pairs[i][j] = pairs[j][i] = PAIR_BASE + i * (i - 1) / 2 + j;

    unsigned offset = 0;
    for (unsigned c = 0; c < 2; c++)
        for (unsigned pt = PAWN; pt <= QUEEN; pt++) {
            unsigned pc = make_piece(c, pt);
            unsigned row = pt == PAWN ? c : pt;
            unsigned stride = 0;
            for (unsigned from = 0; from < 64; from++) {
                if (pt == PAWN && (from < 8 || from >= 56))
                    continue;
                Bitboard attacks = pt == PAWN ? PawnAttacks[c][from] : PseudoAttacks[pt][from];
                while (attacks) {
                    unsigned to = pop_lsb(&attacks);
                    edge[row][from][to] = stride++;
                }
            }
            for (unsigned tc = 0; tc < 2; tc++)
                for (unsigned tt = PAWN; tt <= QUEEN; tt++) {
                    int group = target_id[pt][tt];
                    if (group < 0)
                        continue;
                    unsigned victim = make_piece(tc, tt);
                    unsigned value = offset + (tc * (targets[pt] / 2) + group) * stride;
                    base[pc][victim][0] = value;
                    // Equal piece types can reach each other. Retain
                    // exactly one direction after mirroring the board.
                    base[pc][victim][1] = pt == tt ? PAIR_BASE : value;
                }
            offset += stride * targets[pt];
        }
    assert(offset == PAIR_BASE);
}

INLINE void add_edges(const Position *pos, SFFeatures out[2], const unsigned orient[2],
                      unsigned pc, unsigned from, Bitboard attacks)
{
    unsigned pt = type_of_p(pc);
    while (attacks) {
        unsigned to = pop_lsb(&attacks);
        unsigned target = piece_on(to);
        for (unsigned c = 0; c < 2; c++) {
            unsigned a = from ^ orient[c];
            unsigned b = to ^ orient[c];
            unsigned p = pc ^ (8 * c);
            unsigned row = pt == PAWN ? color_of(p) : pt;
            unsigned idx = base[p][target ^ (8 * c)][a < b] + edge[row][a][b];
            out[c].threat[out[c].n_threat] = idx;
            out[c].n_threat += idx < PAIR_BASE;
        }
    }
}

void sf_features(const Position *pos, SFFeatures out[2])
{
    unsigned wk = square_of(WHITE, KING), bk = square_of(BLACK, KING);
    // Threats and pawn pairs use the opposite horizontal mirror to PSQ.
    const unsigned orient[2] = {wk & 4 ? 7 : 0, bk & 4 ? 63 : 56};
    const uint16_t *wp = psq_xor[0][wk], *bp = psq_xor[1][bk];
    unsigned n = 0;
    for (Bitboard b = pieces(); b;) {
        unsigned s = pop_lsb(&b), pc = piece_on(s);
        out[0].psq[n] = wp[pc] ^ s;
        out[1].psq[n++] = bp[pc] ^ s;
    }
    out[0].n_psq = out[1].n_psq = n;
    out[0].n_threat = out[1].n_threat = 0;

    const Bitboard pawn_targets = pieces_pp(KNIGHT, ROOK);
    const Bitboard all_targets = pieces() & ~pieces_p(KING);
    const Bitboard minor_targets = all_targets & ~pieces_p(QUEEN);
    const Bitboard pawns = pieces_p(PAWN) & ~(Rank1BB | Rank8BB);
    // Each attacker reaches at most eight occupied squares and there are
    // at most 120 pawn pairs. This guard keeps all writes below 512 even
    // when processing synthetic or corrupted positions.
    if (n > 32 || popcount(pawns) > 16)
        return;
    for (unsigned c = 0; c < 2; c++) {
        Bitboard cp = pawns & pieces_c(c);
        for (unsigned dir = 0; dir < 2; dir++) {
            int d = (c == WHITE ? 8 : -8) + (dir ? 1 : -1);
            Bitboard attacks = shift_bb(d, cp) & pawn_targets;
            while (attacks) {
                unsigned to = pop_lsb(&attacks);
                add_edges(pos, out, orient, make_piece(c, PAWN), to - d, sq_bb(to));
            }
        }
    }
    for (unsigned pt = KNIGHT; pt <= QUEEN; pt++) {
        Bitboard targets = pt == KNIGHT || pt == QUEEN ? all_targets : minor_targets;
        for (Bitboard b = pieces_p(pt); b;) {
            unsigned from = pop_lsb(&b);
            add_edges(pos, out, orient, piece_on(from), from, attacks_bb(pt, from, pieces()) & targets);
        }
    }

    // Enumerate all unordered pawn pairs in the same or an adjacent file.
    // The two triangular indices differ by perspective and king side.
    for (Bitboard b = pawns; b;) {
        unsigned a = pop_lsb(&b), ca = color_of(piece_on(a));
        for (Bitboard partners = bands[file_of(a)] & b; partners;) {
            unsigned j = pop_lsb(&partners), cb = color_of(piece_on(j));
            for (unsigned c = 0; c < 2; c++) {
                unsigned x = (a ^ orient[c]) - 8 + 48 * (ca ^ c);
                unsigned y = (j ^ orient[c]) - 8 + 48 * (cb ^ c);
                out[c].threat[out[c].n_threat++] = pairs[x][y];
            }
        }
    }
}

// Append the features contributed by pieces which entered or left the
// position. All their outgoing edges change. Edges of unchanged attackers
// are handled separately below, including rays uncovered by a capture.
INLINE void changed_pieces(const Position *pos, SFFeatures out[2],
                           const unsigned orient[2], unsigned wk, unsigned bk,
                           Bitboard changed)
{
    const uint16_t *wp = psq_xor[0][wk], *bp = psq_xor[1][bk];
    Bitboard occ = pieces();
    Bitboard targets = occ & ~pieces_p(KING);
    Bitboard pawn_targets = pieces_pp(KNIGHT, ROOK);
    Bitboard minor_targets = targets & ~pieces_p(QUEEN);
    unsigned n = 0;
    out[0].n_threat = out[1].n_threat = 0;
    for (Bitboard b = changed & occ; b;) {
        unsigned s = pop_lsb(&b), pc = piece_on(s), pt = type_of_p(pc);
        out[0].psq[n] = wp[pc] ^ s;
        out[1].psq[n++] = bp[pc] ^ s;
        Bitboard attacks = pt == PAWN ? PawnAttacks[color_of(pc)][s] & pawn_targets
            : attacks_bb(pt, s, occ) & ((pt == KNIGHT || pt == QUEEN) ? targets : minor_targets);
        add_edges(pos, out, orient, pc, s, attacks);
    }
    out[0].n_psq = out[1].n_psq = n;

    // Pair each changed pawn with all unchanged partners and those
    // changed partners which have not been processed yet.
    Bitboard pawns = pieces_p(PAWN) & ~(Rank1BB | Rank8BB);
    for (Bitboard b = pawns & changed; b;) {
        unsigned a = pop_lsb(&b), ca = color_of(piece_on(a));
        for (Bitboard partners = bands[file_of(a)] & ((pawns & ~changed) | b); partners;) {
            unsigned j = pop_lsb(&partners), cb = color_of(piece_on(j));
            for (unsigned c = 0; c < 2; c++) {
                unsigned x = (a ^ orient[c]) - 8 + 48 * (ca ^ c);
                unsigned y = (j ^ orient[c]) - 8 + 48 * (cb ^ c);
                out[c].threat[out[c].n_threat++] = pairs[x][y];
            }
        }
    }
}

bool sf_feature_delta(const Position *old, const Position *pos,
                      SFFeatures sub[2], SFFeatures add[2])
{
    // A different king square changes a PSQ bucket or reflection.
    Bitboard changed = old->byColorBB[WHITE] ^ pieces_c(WHITE);
    if ((old->byTypeBB[KING] ^ pieces_p(KING)) | (changed & pieces_p(KING)))
        return false;
    for (unsigned pt = PAWN; pt <= QUEEN; pt++)
        changed |= old->byTypeBB[pt] ^ pieces_p(pt);
    if (popcount(changed) > 14)
        return false;

    const unsigned wk = square_of(WHITE, KING), bk = square_of(BLACK, KING);
    const unsigned orient[2] = {wk & 4 ? 7 : 0, bk & 4 ? 63 : 56};
    changed_pieces(old, sub, orient, wk, bk, changed);
    changed_pieces(pos, add, orient, wk, bk, changed);

    // An unmoved pawn or knight can only change its edges to squares
    // whose target changed. Sliders additionally react to blockers.
    Bitboard leaps = 0, diag = 0, orth = 0;
    for (Bitboard b = changed; b;) {
        unsigned s = pop_lsb(&b);
        leaps |= PseudoAttacks[KNIGHT][s];
        diag |= PseudoAttacks[BISHOP][s];
        orth |= PseudoAttacks[ROOK][s];
    }
    Bitboard before = old->byTypeBB[0], after = pieces();
    Bitboard old_targets = before & ~pieces_p(KING);
    Bitboard new_targets = after & ~pieces_p(KING);
    Bitboard attackers = ((pieces_p(KNIGHT) & leaps)
                       | (pieces_pp(BISHOP, QUEEN) & diag)
                       | (pieces_pp(ROOK, QUEEN) & orth)) & ~changed;
    while (attackers) {
        unsigned s = pop_lsb(&attackers), pc = piece_on(s), pt = type_of_p(pc);
        Bitboard was = attacks_bb(pt, s, before) & old_targets;
        Bitboard now = attacks_bb(pt, s, after) & new_targets;
        if (pt == BISHOP || pt == ROOK) {
            was &= ~old->byTypeBB[QUEEN];
            now &= ~pieces_p(QUEEN);
        }
        Bitboard diff = (was ^ now) | changed;
        add_edges(old, sub, orient, pc, s, was & diff);
        add_edges(pos, add, orient, pc, s, now & diff);
    }
    Bitboard prev_kr = (old->byTypeBB[KNIGHT] | old->byTypeBB[ROOK]) & changed;
    Bitboard next_kr = pieces_pp(KNIGHT, ROOK) & changed;
    if (prev_kr | next_kr) {
        for (unsigned c = 0; c < 2; c++) {
            Bitboard b = pawn_attacks_bb(prev_kr | next_kr, !c) & pieces_cp(c, PAWN) & ~changed;
            while (b) {
                unsigned s = pop_lsb(&b), pc = make_piece(c, PAWN);
                add_edges(old, sub, orient, pc, s, PawnAttacks[c][s] & prev_kr);
                add_edges(pos, add, orient, pc, s, PawnAttacks[c][s] & next_kr);
            }
        }
    }
    return true;
}
