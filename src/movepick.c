/*
  Stockfish, a UCI chess playing engine derived from Glaurung 2.1
  Copyright (C) 2004-2008 Tord Romstad (Glaurung author)
  Copyright (C) 2008-2015 Marco Costalba, Joona Kiiski, Tord Romstad
  Copyright (C) 2015-2018 Marco Costalba, Joona Kiiski, Gary Linscott, Tord Romstad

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
#if defined(__AVX512F__) && !defined(CEREBRUM_SCALAR_SORT)
#include <immintrin.h>
#include <limits.h>
#endif

#include "movepick.h"
#include "thread.h"

// An insertion sort which sorts moves in descending order up to and
// including a given limit. The order of moves smaller than the limit is
// left unspecified.

INLINE void partial_insertion_sort(ExtMove *begin, ExtMove *end, int limit)
{
  if (end - begin < 2)
    return;
  ExtMove *sortedEnd = begin, *p = begin + 1;
#if defined(__AVX512F__) && !defined(CEREBRUM_SCALAR_SORT)
  // Stable insertion into two 16-lane registers. Adapted from Stockfish 19
  // src/movepick.cpp, (C) 2004-2026 The Stockfish developers (see AUTHORS).
  // The comparison produces a suffix of one bits. Subtracting one leaves a
  // single zero at the insertion point, so expand shifts the old tail right.
  if (end - begin >= 8) {
    _Static_assert(sizeof(ExtMove) == 8 && offsetof(ExtMove, value) == 4, "ExtMove layout");
    __m512i scores = _mm512_mask_set1_epi32(_mm512_set1_epi32(INT_MIN), 1, begin->value);
    __m512i moves = _mm512_set1_epi32(begin->move);
    for (; p < end && sortedEnd - begin < 15; p++)
      if (p->value >= limit) {
        __m512i score = _mm512_set1_epi32(p->value);
        __m512i move = _mm512_set1_epi32(p->move);
        __mmask16 keep = (__mmask16)(_mm512_cmplt_epi32_mask(scores, score) - 1);
        scores = _mm512_mask_expand_epi32(score, keep, scores);
        moves = _mm512_mask_expand_epi32(move, keep, moves);
        *p = *++sortedEnd;
      }
    unsigned n = sortedEnd - begin + 1;
    __m512i idx = _mm512_setr_epi32(0,16,1,17,2,18,3,19,4,20,5,21,6,22,7,23);
    __m512i lo = _mm512_permutex2var_epi32(moves, idx, scores);
    _mm512_mask_storeu_epi64(begin, (__mmask8)((1u << n) - 1), lo);
    if (n > 8) {
      idx = _mm512_add_epi32(idx, _mm512_set1_epi32(8));
      __m512i hi = _mm512_permutex2var_epi32(moves, idx, scores);
      _mm512_mask_storeu_epi64(begin + 8, (__mmask8)((1u << (n-8)) - 1), hi);
    }
  }
#endif
  for (; p < end; p++)
    if (p->value >= limit) {
      ExtMove tmp = *p, *q;
      *p = *++sortedEnd;
      for (q = sortedEnd; q != begin && (q-1)->value < tmp.value; q--)
        *q = *(q-1);
      *q = tmp;
    }
}


// pick_best() finds the best move in the range (begin, end).

static Move pick_best(ExtMove *begin, ExtMove *end)
{
  ExtMove *p, *q;

  for (p = begin, q = begin + 1; q < end; q++)
    if (q->value > p->value)
      p = q;
  Move m = p->move;
  int v = p->value;
  *p = *begin;
  begin->value = v;

  return m;
}


// score() assigns a numerical value to each move in a move list. The moves with
// highest values will be picked first.

static void score_captures(const Position *pos)
{
  Stack *st = pos->st;
  CapturePieceToHistory *history = pos->captureHistory;

  // Price en passant and promotion gains even when the target is empty.
  for (ExtMove *m = st->cur; m < st->endMoves; m++) {
    Move move = m->move;
    PieceType victim = victim_type(pos, move);
    int gain = PieceValue[MG][victim];
    if (type_of_m(move) == PROMOTION)
      gain += PieceValue[MG][promotion_type(move)] - PawnValueMg;
    m->value = 7 * gain + (*history)[moved_piece(move)][to_sq(move)][victim];
  }
}

SMALL
static void score_quiets(const Position *pos)
{
  Stack *st = pos->st;
  ButterflyHistory *history = pos->mainHistory;
  LowPlyHistory *lph = pos->lowPlyHistory;

  PieceToHistory *cmh = (st-1)->history;
  PieceToHistory *fmh = (st-2)->history;
  PieceToHistory *fmh2 = (st-4)->history;
  PieceToHistory *fmh3 = (st-6)->history;

  Color c = stm();
  // Threat ordering adapted from Stockfish sf_19, movepick.cpp.
  // A queen should escape a rook, but rooks do not flee other rooks.
  Bitboard danger[KING + 1] = {0};
  Bitboard attacked = pawn_attacks_bb(pieces_cp(!c, PAWN), !c);
  danger[BISHOP] = danger[KNIGHT] = attacked;
  Bitboard bb = pieces_cp(!c, KNIGHT);
  while (bb) attacked |= attacks_from_knight(pop_lsb(&bb));
  bb = pieces_cp(!c, BISHOP);
  while (bb) {
    Square from = pop_lsb(&bb);
    attacked |= attacks_from_bishop(from);
  }
  danger[ROOK] = attacked;
  bb = pieces_cp(!c, ROOK);
  while (bb) {
    Square from = pop_lsb(&bb);
    attacked |= attacks_from_rook(from);
  }
  danger[QUEEN] = attacked;

  for (ExtMove *m = st->cur; m < st->endMoves; m++) {
    uint32_t move = m->move & 4095;
    Square to = move & 63;
    Square from = move >> 6;
    Piece pc = piece_on(from);
    int pt = type_of_p(pc);
    int escape = !!(danger[pt] & sq_bb(from)) - !!(danger[pt] & sq_bb(to));
    int check = 0;
    if (st->checkSquares[pt] & sq_bb(to)) {
      if (see_test(pos, m->move, -75)) check = 1;
      // Offset the heavy penalty for stepping onto an attacked square.
      else if (forcing_check(pos, m->move)) check = 6;
    }
    m->value =  2 * (*history)[c][move]
              +     (*cmh)[pc][to] + (*fmh)[pc][to]
              +     (*fmh2)[pc][to] + (*fmh3)[pc][to]
              + 14 * PieceValue[MG][pc] * escape + 12000 * check
              + (st->mp_ply < MAX_LPH ? min(4, st->depth / 3) * (*lph)[st->mp_ply][move] : 0);
  }
}

static void score_evasions(const Position *pos)
{
  Stack *st = pos->st;
  // Try captures ordered by MVV/LVA, then non-captures ordered by
  // stats heuristics.

  ButterflyHistory *history = pos->mainHistory;
  PieceToHistory *cmh = (st-1)->history;
  Color c = stm();

  for (ExtMove *m = st->cur; m < st->endMoves; m++)
    if (is_capture(pos, m->move))
      m->value =  PieceValue[MG][victim_type(pos, m->move)]
                - type_of_p(moved_piece(m->move));
    else
      m->value =      (*history)[c][from_to(m->move)]
                + 2 * (*cmh)[moved_piece(m->move)][to_sq(m->move)]
                - (1 << 28);
}


// next_move() returns the next pseudo-legal move to be searched.

Move next_move(const Position *pos, bool skipQuiets)
{
  Stack *st = pos->st;
  Move move;

  switch (st->stage) {

  case ST_MAIN_SEARCH: case ST_EVASION: case ST_QSEARCH: case ST_PROBCUT:
    st->endMoves = (st-1)->endMoves;
    st->stage++;
    return st->ttMove;

  case ST_CAPTURES_INIT:
    st->endBadCaptures = st->cur = (st-1)->endMoves;
    st->endMoves = generate_captures(pos, st->cur);
    score_captures(pos);
    st->stage++;
    /* fallthrough */

  case ST_GOOD_CAPTURES:
    while (st->cur < st->endMoves) {
      move = pick_best(st->cur++, st->endMoves);
      if (move != st->ttMove) {
        if (see_test(pos, move, -(st->cur-1)->value / 18))
          return move;

        // Losing capture, move it to the beginning of the array.
        (st->endBadCaptures++)->move = move;
      }
    }
    st->stage++;

    // First killer move.
    move = st->mpKillers[0];
    if (move && move != st->ttMove && is_pseudo_legal(pos, move)
             && !is_capture(pos, move))
      return move;
    /* fallthrough */

  case ST_KILLERS:
    st->stage++;
    move = st->mpKillers[1]; // Second killer move.
    if (move && move != st->ttMove && is_pseudo_legal(pos, move)
             && !is_capture(pos, move))
      return move;
    /* fallthrough */

  case ST_KILLERS_2:
    st->stage++;
    move = st->countermove;
    if (move && move != st->ttMove && move != st->mpKillers[0]
             && move != st->mpKillers[1] && is_pseudo_legal(pos, move)
             && !is_capture(pos, move))
      return move;
    /* fallthrough */

  case ST_QUIET_INIT:
    if (!skipQuiets) {
      st->cur = st->endBadCaptures;
      st->endMoves = generate_quiets(pos, st->cur);
      score_quiets(pos);
      partial_insertion_sort(st->cur, st->endMoves, -3000 * st->depth);
    }
    st->stage++;
    /* fallthrough */

  case ST_QUIET:
    if (!skipQuiets)
      while (st->cur < st->endMoves) {
        move = (st->cur++)->move;
        if (   move != st->ttMove && move != st->mpKillers[0]
            && move != st->mpKillers[1] && move != st->countermove)
          return move;
      }
    st->stage++;
    st->cur = (st-1)->endMoves; // Return to bad captures.
    /* fallthrough */

  case ST_BAD_CAPTURES:
    if (st->cur < st->endBadCaptures)
      return (st->cur++)->move;
    break;

  case ST_EVASIONS_INIT:
    st->cur = (st-1)->endMoves;
    st->endMoves = generate_evasions(pos, st->cur);
    score_evasions(pos);
    st->stage++;

  case ST_ALL_EVASIONS:
    while (st->cur < st->endMoves) {
      move = pick_best(st->cur++, st->endMoves);
      if (move != st->ttMove)
        return move;
    }
    break;

  case ST_QCAPTURES_INIT:
    st->cur = (st-1)->endMoves;
    st->endMoves = generate_captures(pos, st->cur);
    score_captures(pos);
    st->stage++;

  case ST_QCAPTURES:
    while (st->cur < st->endMoves) {
      move = pick_best(st->cur++, st->endMoves);
      if (move != st->ttMove && (st->depth > DEPTH_QS_RECAPTURES
              || to_sq(move) == st->recaptureSquare))
        return move;
    }
    if (st->depth <= DEPTH_QS_NO_CHECKS)
      break;
    st->cur = (st-1)->endMoves;
    st->endMoves = generate_quiet_checks(pos, st->cur);
    st->stage++;
    /* fallthrough */

  case ST_QCHECKS:
    while (st->cur < st->endMoves) {
      move = (st->cur++)->move;
      if (move != st->ttMove)
        return move;
    }
    break;

  case ST_PROBCUT_INIT:
    st->cur = (st-1)->endMoves;
    st->endMoves = generate_captures(pos, st->cur);
    score_captures(pos);
    st->stage++;
    /* fallthrough */

  case ST_PROBCUT_2:
    while (st->cur < st->endMoves) {
      move = pick_best(st->cur++, st->endMoves);
      if (move != st->ttMove && see_test(pos, move, st->threshold))
        return move;
    }
    break;

  default:
    assume(false);

  }

  return 0;
}
