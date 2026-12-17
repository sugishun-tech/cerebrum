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

#include "movegen.h"
#include "position.h"
#include "types.h"

enum { CAPTURES, QUIETS, QUIET_CHECKS, EVASIONS, NON_EVASIONS, LEGAL };


INLINE ExtMove *make_promotions(ExtMove *list, Square to, Square ksq, const int D)
{
  // Keep the order of the full legal list, including checking knights.
  (list++)->move = make_promotion(to - D, to, QUEEN);
  bool knightCheck = attacks_from_knight(to) & sq_bb(ksq);
  if (knightCheck)
    (list++)->move = make_promotion(to - D, to, KNIGHT);
  (list++)->move = make_promotion(to - D, to, ROOK);
  (list++)->move = make_promotion(to - D, to, BISHOP);
  if (!knightCheck)
    (list++)->move = make_promotion(to - D, to, KNIGHT);
  return list;
}


INLINE ExtMove *generate_pawn_moves(const Position *pos, ExtMove *list,
    Bitboard target, const Color Us, const int Type)
{
  // Compute our parametrized parameters at compile time, named according to
  // the point of view of white side.
  const Color    Them     = Us == WHITE ? BLACK      : WHITE;
  const Bitboard TRank8BB = Us == WHITE ? Rank8BB    : Rank1BB;
  const Bitboard TRank7BB = Us == WHITE ? Rank7BB    : Rank2BB;
  const Bitboard TRank3BB = Us == WHITE ? Rank3BB    : Rank6BB;
  const int      Up       = Us == WHITE ? NORTH      : SOUTH;
  const int      Right    = Us == WHITE ? NORTH_EAST : SOUTH_WEST;
  const int      Left     = Us == WHITE ? NORTH_WEST : SOUTH_EAST;

  const Bitboard emptySquares =  Type == QUIETS || Type == QUIET_CHECKS
                               ? target : ~pieces();
  const Bitboard enemies =  Type == EVASIONS ? checkers()
                          : Type == CAPTURES ? target : pieces_c(Them);

  Bitboard pawnsOn7    = pieces_cp(Us, PAWN) &  TRank7BB;
  Bitboard pawnsNotOn7 = pieces_cp(Us, PAWN) & ~TRank7BB;

  // Single and double pawn pushes, no promotions
  if (Type != CAPTURES) {
    Bitboard b1 = shift_bb(Up, pawnsNotOn7)   & emptySquares;
    Bitboard b2 = shift_bb(Up, b1 & TRank3BB) & emptySquares;

    if (Type == EVASIONS) { // Consider only blocking squares
      b1 &= target;
      b2 &= target;
    }

    if (Type == QUIET_CHECKS) {
      Stack *st = pos->st;

      // A quiet check is either a direct check or a discovered check.
      Bitboard dcCandidatePawns = blockers_for_king(pos, Them) & ~file_bb_s(st->ksq);
      b1 &= attacks_from_pawn(st->ksq, Them) | shift_bb(Up, dcCandidatePawns);
      b2 &= attacks_from_pawn(st->ksq, Them) | shift_bb(Up+Up, dcCandidatePawns);
    }

    while (b1) {
      Square to = pop_lsb(&b1);
      (list++)->move = make_move(to - Up, to);
    }

    while (b2) {
      Square to = pop_lsb(&b2);
      (list++)->move = make_move(to - Up - Up, to);
    }
  }

  // Promotions and underpromotions
  if (Type != QUIETS && Type != QUIET_CHECKS && pawnsOn7
      && (Type != EVASIONS || (target & TRank8BB))) {
    Bitboard b1 = shift_bb(Right, pawnsOn7) & enemies;
    Bitboard b2 = shift_bb(Left , pawnsOn7) & enemies;
    Bitboard b3 = shift_bb(Up   , pawnsOn7) & emptySquares;

    if (Type == EVASIONS)
      b3 &= target;

    while (b1)
      list = make_promotions(list, pop_lsb(&b1), pos->st->ksq, Right);

    while (b2)
      list = make_promotions(list, pop_lsb(&b2), pos->st->ksq, Left);

    while (b3)
      list = make_promotions(list, pop_lsb(&b3), pos->st->ksq, Up);
  }

  // Standard and en-passant captures
  if (Type == CAPTURES || Type == EVASIONS || Type == NON_EVASIONS) {
    Bitboard b1 = shift_bb(Right, pawnsNotOn7) & enemies;
    Bitboard b2 = shift_bb(Left , pawnsNotOn7) & enemies;

    while (b1) {
      Square to = pop_lsb(&b1);
      (list++)->move = make_move(to - Right, to);
    }

    while (b2) {
      Square to = pop_lsb(&b2);
      (list++)->move = make_move(to - Left, to);
    }

    if (ep_square() != 0) {
      assert(rank_of(ep_square()) == relative_rank(Us, RANK_6));

      // An en passant capture can be an evasion only if the checking piece
      // is the double pushed pawn and so is in the target. Otherwise this
      // is a discovered check and we are forced to do otherwise.
      if (Type == EVASIONS && (target & sq_bb(ep_square() + Up)))
        return list;

      b1 = pawnsNotOn7 & attacks_from_pawn(ep_square(), Them);

      assert(b1);

      while (b1)
        (list++)->move = make_enpassant(pop_lsb(&b1), ep_square());
    }
  }

  return list;
}


INLINE ExtMove *generate_moves(const Position *pos, ExtMove *list,
    Bitboard target, const Color Us, const int Pt, const bool Checks)
{
  assert(Pt != KING && Pt != PAWN);

  Bitboard bb = pieces_cp(Us, Pt);

  while (bb) {
    Square from = pop_lsb(&bb);
    Bitboard b = attacks_bb(Pt, from, pieces()) & target;

    if (Checks && (Pt == QUEEN || !(blockers_for_king(pos, !Us) & sq_bb(from))))
      b &= pos->st->checkSquares[Pt];

    while (b)
      (list++)->move = make_move(from, pop_lsb(&b));
  }

  return list;
}


INLINE ExtMove *generate_all(const Position *pos, ExtMove *list, const Color Us,
  const int Type)
{
  const bool Checks = Type == QUIET_CHECKS;
  const Square ksq = square_of(Us, KING);
  Bitboard target;

  if (Type == EVASIONS && more_than_one(checkers()))
    goto kingMoves; // Double check, only a king move can save the day

  target =  Type == EVASIONS     ? between_bb(ksq, lsb(checkers()))
          : Type == NON_EVASIONS ? ~pieces_c(Us)
          : Type == CAPTURES     ? pieces_c(!Us) : ~pieces();

  list = generate_pawn_moves(pos, list, target, Us, Type);
  list = generate_moves(pos, list, target, Us, KNIGHT, Checks);
  list = generate_moves(pos, list, target, Us, BISHOP, Checks);
  list = generate_moves(pos, list, target, Us,   ROOK, Checks);
  list = generate_moves(pos, list, target, Us,  QUEEN, Checks);

kingMoves:
  if (!Checks || blockers_for_king(pos, !Us) & sq_bb(ksq)) {
    Bitboard b = attacks_from(KING, ksq) & (Type == EVASIONS ? ~pieces_c(Us) : target);
    if (Checks)
      b &= ~PseudoAttacks[QUEEN][square_of(!Us, KING)];

    while (b)
      (list++)->move = make_move(ksq, pop_lsb(&b));
  }

  // A castling rook may give check even if the king was not blocking
  // a discovered check. Test its final square with both pieces relocated.
  if ((Type == QUIETS || Type == NON_EVASIONS || Checks) && can_castle_c(Us)) {
    for (int side = KING_SIDE; side <= QUEEN_SIDE; ++side) {
      const int right = make_castling_right(Us, side);
      if (can_castle_cr(right) && !castling_impeded(right)) {
        Move m = make_castling(ksq, castling_rook_square(right));
        if (!Checks || gives_check_special(pos, pos->st, m))
          (list++)->move = m;
      }
    }
  }

  return list;
}


// generate_captures() includes every promotion. Classifying e.g. a rook
// promotion as quiet can miss a stalemate resource in quiescence.
//
// generate_quiets() generates all other pseudo-legal non-captures.
//
// generate_evasions() generates all pseudo-legal check evasions
//
// generate_quiet_checks() generates all pseudo-legal non-captures giving
// check, including castling
//
// generate_non_evasions() generates all pseudo-legal captures and
// non-captures.

INLINE ExtMove *generate(const Position *pos, ExtMove *list, const int Type)
{
  assert(Type != LEGAL);
  assert((Type == EVASIONS) == (bool)checkers());

  Color us = stm();

  return us == WHITE ? generate_all(pos, list, WHITE, Type)
                     : generate_all(pos, list, BLACK, Type);
}

// "template" instantiations

NOINLINE ExtMove *generate_captures(const Position *pos, ExtMove *list)
{
  return generate(pos, list, CAPTURES);
}

NOINLINE ExtMove *generate_quiets(const Position *pos, ExtMove *list)
{
  return generate(pos, list, QUIETS);
}

NOINLINE ExtMove *generate_evasions(const Position *pos, ExtMove *list)
{
  return generate(pos, list, EVASIONS);
}

NOINLINE ExtMove *generate_quiet_checks(const Position *pos, ExtMove *list)
{
  return generate(pos, list, QUIET_CHECKS);
}

NOINLINE ExtMove *generate_non_evasions(const Position *pos, ExtMove *list)
{
  return generate(pos, list, NON_EVASIONS);
}


// generate_legal() generates all the legal moves in the given position
NOINLINE ExtMove *generate_legal(const Position *pos, ExtMove *list)
{
  Color us = stm();
  Bitboard pinned = blockers_for_king(pos, us) & pieces_c(us);
  Square ksq = square_of(us, KING);
  ExtMove *cur = list;

  list = checkers() ? generate_evasions(pos, list)
                    : generate_non_evasions(pos, list);
  if (likely(!pinned && !ep_square())) {
    // generate_all emits king moves (including castling) last. With no
    // pins or en passant, every non-king move is already legal, including
    // generated blocks and captures of a checking piece. Keep move order.
    ExtMove *king = list;
    while (king != cur && from_sq(king[-1].move) == ksq)
      --king;
    Bitboard occupied = pieces() ^ sq_bb(ksq);
    while (king != list) {
      Move m = king->move;
      Square to = to_sq(m);
      bool legal = type_of_m(m) == CASTLING
                 ? is_legal(pos, m)
                 : !(attackers_to_occ(pos, to, occupied) & pieces_c(!us));
      if (!legal)
        king->move = (--list)->move;
      else
        ++king;
    }
  } else {
    Bitboard needsTest = pinned | sq_bb(ksq);
    while (cur != list)
      if (((needsTest & sq_bb(from_sq(cur->move))) || type_of_m(cur->move) == ENPASSANT)
          && !is_legal(pos, cur->move))
        cur->move = (--list)->move;
      else
        ++cur;
  }

  return list;
}

// Perft only needs the number of moves at the last ply. In a quiet
// position without pins a non-king move is legal unless it is en passant.
// Leave exceptional positions to the regular generator, including all
// promotions. Keep both pawn diagonals separate: two captures can land
// on the same square.
INLINE unsigned count_unpinned(const Position *pos, Color us)
{
  Bitboard own = pieces_c(us), enemy = pieces_c(!us), target = ~own;
  Bitboard pawns = pieces_cp(us, PAWN);
  int up = pawn_push(us);
  Bitboard single = shift_bb(up, pawns) & ~pieces();
  Bitboard third = us == WHITE ? Rank3BB : Rank6BB;
  unsigned n = popcount(single)
             + popcount(shift_bb(up, single & third) & ~pieces())
             + popcount(shift_bb(up + 1, pawns) & enemy)
             + popcount(shift_bb(up - 1, pawns) & enemy);
  for (Bitboard bb = pieces_cp(us, KNIGHT); bb; )
    n += popcount(attacks_from_knight(pop_lsb(&bb)) & target);
  for (Bitboard bb = pieces_cpp(us, BISHOP, QUEEN); bb; ) {
    Square s = pop_lsb(&bb);
    n += popcount(attacks_from_bishop(s) & target);
  }
  for (Bitboard bb = pieces_cpp(us, ROOK, QUEEN); bb; ) {
    Square s = pop_lsb(&bb);
    n += popcount(attacks_from_rook(s) & target);
  }
  Square ksq = square_of(us, KING);
  Bitboard occupied = pieces() ^ sq_bb(ksq);
  for (Bitboard bb = attacks_from_king(ksq) & target; bb; ) {
    Square s = pop_lsb(&bb);
    n += !(attackers_to_occ(pos, s, occupied) & enemy);
  }
  if (can_castle_c(us))
    for (int side = KING_SIDE; side <= QUEEN_SIDE; ++side) {
      int right = make_castling_right(us, side);
      if (can_castle_cr(right) && !castling_impeded(right))
        n += is_legal(pos, make_castling(ksq, castling_rook_square(right)));
    }
  return n;
}

unsigned count_legal(const Position *pos, ExtMove *scratch)
{
  Color us = stm();
  if (checkers() || ep_square() || (blockers_for_king(pos, us) & pieces_c(us))
      || (pieces_cp(us, PAWN) & (us == WHITE ? Rank7BB : Rank2BB)))
    return generate_legal(pos, scratch) - scratch;
  return us == WHITE ? count_unpinned(pos, WHITE) : count_unpinned(pos, BLACK);
}
