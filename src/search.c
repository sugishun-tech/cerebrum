/*
  Stockfish, a UCI chess playing engine derived from Glaurung 2.1
  Copyright (C) 2004-2026 The Stockfish developers
  Selective search adapted from Stockfish sf_19/src/search.cpp
  Copyright (C) 2026 The Cerebrum contributors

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
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "evaluate.h"
#include "kpk.h"
#include "params.h"
#include "misc.h"
#include "movegen.h"
#include "movepick.h"
#include "polybook.h"
#include "search.h"
#include "settings.h"
#include "tbprobe.h"
#include "timeman.h"
#include "thread.h"
#include "tt.h"
#include "uci.h"

#define load_rlx(x) atomic_load_explicit(&(x), memory_order_relaxed)
#define store_rlx(x,y) atomic_store_explicit(&(x), y, memory_order_relaxed)

LimitsType Limits;

int TB_Cardinality, TB_CardinalityDTM;
static bool TB_RootInTB, TB_UseRule50;
static Depth TB_ProbeDepth;

static int base_ct;

// A bounded residual per side and pawn structure. No corrected values
// are written back into the shared static-eval field of the TT.
INLINE int16_t *corr_slot(Position *pos) {
  return &pos->correction[stm()][pawn_key() & 16383];
}
// Keep independent estimates for the pawn skeleton and each side's
// non-pawns. Multiplication mixes files and ranks into the high bits.
// No new zobrist updates are needed on make/unmake.
INLINE int16_t *piece_corr_slot(Position *pos, Color c) {
  Bitboard ours = pieces_c(c) & ~pieces_p(PAWN);
  Key sig = ours ^ (pieces_cp(c, KNIGHT) << 1) ^ (pieces_cp(c, ROOK) >> 1);
  return &pos->pieceCorrection[stm()][c][(sig * UINT64_C(0x9e3779b97f4a7c15)) >> 52];
}
INLINE void learn_corr(int16_t *slot, int bonus) {
  *slot += bonus - *slot * abs(bonus) / 4096;
}
INLINE Value corrected(Position *pos, Value raw) {
  if (!PARAM(Correction)) return raw;
  int residual = 2 * *corr_slot(pos) + *piece_corr_slot(pos,WHITE) + *piece_corr_slot(pos,BLACK);
  int offset = residual * PARAM(Correction) / 6400;
  return clamp(raw+offset, VALUE_TB_LOSS_IN_MAX_PLY+1, VALUE_TB_WIN_IN_MAX_PLY-1);
}

// Different node types, used as template parameter
enum { NonPV, PV };

static const uint64_t ttHitAverageWindow     = 4096;
static const uint64_t ttHitAverageResolution = 1024;

INLINE int futility_margin(Depth d, bool improving) {
  return PARAM(FutilityMargin) * (d - improving);
}

// Reductions lookup tables, initialized at startup
static int Reductions[MAX_MOVES]; // [depth or moveNumber]

INLINE Depth reduction(int i, Depth d, int mn)
{
  int r = Reductions[d] * Reductions[mn] * PARAM(LMRScale) / 100;
  return (r + PARAM(LMROffset)) / 1024 + (!i && r > PARAM(LMRImproving));
}

INLINE int futility_move_count(bool improving, Depth depth)
{
//  return (PARAM(LateMoveBase) + depth * depth) / (2 - improving);
  return improving ? PARAM(LateMoveBase) + depth * depth : (PARAM(LateMoveBase) + depth * depth) / 2;
}

// History and stats update bonus, based on depth
static Value stat_bonus(Depth depth)
{
  int d = depth;
  return min(1650, PARAM(HistoryLinear) * d * 3 / 4 - 110);
}

// Add a small random component to draw evaluations to keep search dynamic
// and to avoid three-fold blindness. (Yucks, ugly hack)
static Value value_draw(Position *pos)
{
  return VALUE_DRAW + 2 * (pos->nodes & 1) - 1;
}

// Stockfish 19 skill polynomial. The achieved rating is engine-dependent.
static double skill_level(void)
{
  if (!option_value(OPT_LIMIT_STRENGTH)) return option_value(OPT_SKILL_LEVEL);
  double e = (option_value(OPT_ELO) - 1320) / 1870.0;
  return clamp(((37.2473*e - 40.8525)*e + 22.2943)*e - 0.311438, 0.0, 19.0);
}

static Move skill_pick(RootMoves *rm, int count, double level)
{
  static PRNG rng;
  if (!rng.s) prng_init(&rng, (uint64_t)now() | 1);
  int high = rm->move[0].score, low = high;
  for (int i=1;i<count;i++) {
    high=max(high,rm->move[i].score);
    low=min(low,rm->move[i].score);
  }
  int spread=min(high-low,PawnValueEg), best=INT_MIN;
  double weakness=120-2*level;
  Move chosen=rm->move[0].pv[0];
  for (int i=0;i<count;i++) {
    int score=rm->move[i].score;
    if (score == -VALUE_INFINITE) continue;
    int push=(int)(weakness*(high-score)+spread*(prng_rand(&rng)%(int)weakness))/128;
    if (score+push>=best) {
      best=score+push;
      chosen=rm->move[i].pv[0];
    }
  }
  return chosen;
}

// Material-conditioned Stockfish 19 model. Convert Cfish pawn units first.
static void print_wdl(const Position *pos, Value v)
{
  int material = popcount(pieces_p(PAWN)) + 3*popcount(pieces_pp(KNIGHT,BISHOP))
               + 5*popcount(pieces_p(ROOK)) + 9*popcount(pieces_p(QUEEN));
  double m=clamp(material,17,78)/58.0;
  double a=((-142.72052667*m+372.35176398)*m-340.71073572)*m+415.23490212;
  double b=((5.93832785*m+15.61267078)*m-30.57816876)*m+69.63866711;
  double x=v*a/PawnValueEg;
  int w=(int)(0.5+1000/(1+exp((a-x)/b)));
  int l=(int)(0.5+1000/(1+exp((a+x)/b)));
  printf(" wdl %d %d %d",w,1000-w-l,l);
}

static Value search_PV(Position *pos, Stack *ss, Value alpha, Value beta,
    Depth depth);
static Value search_NonPV(Position *pos, Stack *ss, Value alpha, Depth depth,
    bool cutNode);

static Value qsearch_PV_true(Position *pos, Stack *ss, Value alpha, Value beta,
    Depth depth);
static Value qsearch_PV_false(Position *pos, Stack *ss, Value alpha, Value beta,
    Depth depth);
static Value qsearch_NonPV_true(Position *pos, Stack *ss, Value alpha,
    Depth depth);
static Value qsearch_NonPV_false(Position *pos, Stack *ss, Value alpha,
    Depth depth);

static Value value_to_tt(Value v, int ply);
static Value value_from_tt(Value v, int ply, int r50c);
static void update_pv(Move *pv, Move move, Move *childPv);
static void update_cm_stats(Stack *ss, Piece pc, Square s, int bonus);
static void update_quiet_stats(const Position *pos, Stack *ss, Move move,
    int bonus, Depth depth);
static void update_capture_stats(const Position *pos, Move move, Move *captures,
    int captureCnt, int bonus);
static void check_time(void);
static void stable_sort(RootMove *rm, int num);
static void uci_print_pv(Position *pos, Depth depth, Value alpha, Value beta);
static int extract_ponder_from_tt(RootMove *rm, Position *pos);

// search_init() is called during startup to initialize various lookup tables

void search_init(void)
{
  for (int i = 1; i < MAX_MOVES; i++)
    Reductions[i] = (21.3 + 2 * log(Threads.numThreads)) * log(i + 0.25 * log(i));
}


// search_clear() resets search state to zero, to obtain reproducible results

void search_clear(void)
{
  if (!settings.ttSize) {
    delayedSettings.clear = true;
    return;
  }

  ++evalGeneration;

  tt_clear();
  for (int i = 0; i < numCmhTables; i++)
    if (cmhTables[i]) {
      stats_clear(cmhTables[i]);
      for (int chk = 0; chk < 2; chk++)
        for (int c = 0; c < 2; c++)
          for (int j = 0; j < 16; j++)
            for (int k = 0; k < 64; k++)
              (*cmhTables[i])[chk][c][0][0][j][k] = CounterMovePruneThreshold - 1;
    }

  for (int idx = 0; idx < Threads.numThreads; idx++) {
    Position *pos = Threads.pos[idx];
    stats_clear(pos->counterMoves);
    stats_clear(pos->mainHistory);
    stats_clear(pos->captureHistory);
    stats_clear(pos->lowPlyHistory);
    memset(pos->correction,0,sizeof pos->correction);
    memset(pos->pieceCorrection,0,sizeof pos->pieceCorrection);
  }

  TB_release();

  mainThread.previousScore = VALUE_INFINITE;
  mainThread.previousTimeReduction = 1;
}


// perft() is our utility to verify move generation. All the leaf nodes
// up to the given depth are generated and counted, and the sum is returned.

static uint64_t perft_helper(Position *pos, Depth depth);

INLINE uint64_t perft_node(Position *pos, Depth depth, const bool Root)
{
  uint64_t cnt, nodes = 0;
  const bool leaf = (depth == 2);

  ExtMove *m = Root ? pos->moveList : (pos->st-1)->endMoves;
  ExtMove *last = pos->st->endMoves = generate_legal(pos, m);
  for (; m < last; m++) {
    if (Root && depth <= 1) {
      cnt = 1;
      nodes++;
    } else {
      do_move(pos, m->move, gives_check(pos, pos->st, m->move));
      cnt = leaf ? count_legal(pos, last)
                 : perft_helper(pos, depth - 1);
      nodes += cnt;
      undo_move(pos, m->move);
    }
    if (Root) {
      char buf[16];
      printf("%s: %"PRIu64"\n", uci_move(buf, m->move, is_chess960()), cnt);
    }
  }
  return nodes;
}

static NOINLINE uint64_t perft_helper(Position *pos, Depth depth)
{
  return perft_node(pos, depth, false);
}

NOINLINE uint64_t perft(Position *pos, Depth depth)
{
  return perft_node(pos, depth, true);
}

// Only the main search thread writes UCI output, including for a winning helper.
static bool sentRootPv;

// A flight square rules out mate without visiting any child. Remove the
// king and the moving piece from the old occupancy and account separately
// for the new checker. EP and castling use the full evasion generator.
static bool has_flight(const Position *pos, Move move)
{
  if (type_of_m(move) == ENPASSANT || type_of_m(move) == CASTLING) return false;
  Color us = stm();
  Square king = square_of(!us, KING), to = to_sq(move);
  Bitboard origin = sq_bb(from_sq(move));
  Bitboard occ = (pieces() & ~origin & ~sq_bb(king)) | sq_bb(to);
  PieceType pt = type_of_m(move) == PROMOTION ? promotion_type(move)
                                              : type_of_p(moved_piece(move));
  Bitboard moved = pt == PAWN ? attacks_from_pawn(to, us) : attacks_bb(pt, to, occ);
  Bitboard flights = attacks_from_king(king) & ~(pieces_c(!us) & ~sq_bb(to)) & ~moved;
  while (flights) {
    Square target = pop_lsb(&flights);
    if (!(attackers_to_occ(pos, target, occ) & pieces_c(us) & ~origin))
      return true;
  }
  return false;
}

// Even when interrupted before completing the first iteration, prefer
// a proven mate to the arbitrary first generated move. Charge every
// evasion probe to the main worker, including unsuccessful probes.
static void prefer_mate(Position *pos)
{
  RootMoves *rm = pos->rootMoves;
  if (TB_RootInTB || rm->size < 2) return;
  for (int i = 0; i < rm->size && !load_rlx(Threads.stop); ++i) {
    Move m = rm->move[i].pv[0];
    if (!gives_check(pos, pos->st, m) || has_flight(pos, m)) continue;
    if (Limits.nodes && load_rlx(pos->nodes) >= Limits.nodes) break;
    ExtMove replies[MAX_MOVES];
    do_move(pos, m, true);
    bool mate = generate_legal(pos, replies) == replies;
    undo_move(pos, m);
    if (mate) {
      // Workers are asleep. The entries still have identical metadata.
      for (int t = 0; t < Threads.numThreads; ++t) {
        RootMove *moves = Threads.pos[t]->rootMoves->move;
        moves[i].pv[0] = moves[0].pv[0];
        moves[0].pv[0] = m;
      }
      return;
    }
  }
}

// mainthread_search() is called by the main thread when the program
// receives the UCI 'go' command. It searches from the root position and
// outputs the "bestmove".

void mainthread_search(void)
{
  Position *pos = Threads.pos[0];
  Color us = stm();
  int64_t savedClock = Time.availableNodes[us];
  time_init(us, game_ply());
  tt_new_search();
  char buf[16];
  bool playBookMove = false;
  sentRootPv = false;

#ifdef NNUE
  switch (useNNUE) {
  case EVAL_HYBRID:
    printf("info string Hybrid NNUE evaluation using %s enabled.\n", nnue_name());
    break;
  case EVAL_PURE:
    printf("info string Pure NNUE evaluation using %s enabled.\n", nnue_name());
    break;
  case EVAL_CLASSICAL:
    printf("info string Classical evaluation enabled.\n");
    break;
  }
#endif

  base_ct = option_value(OPT_CONTEMPT) * PawnValueEg / 100;

  const char *s = option_string_value(OPT_ANALYSIS_CONTEMPT);
  if (Limits.infinite || option_value(OPT_ANALYSE_MODE))
    base_ct =  strcmp(s, "off") == 0 ? 0
             : strcmp(s, "white") == 0 && us == BLACK ? -base_ct
             : strcmp(s, "black") == 0 && us == WHITE ? -base_ct
             : base_ct;

  if (pos->rootMoves->size > 0) {
    Move bookMove = 0;

    if (!Limits.infinite && !Limits.mate) {
      bookMove = pb_probe(&polybook, pos);
      if (!bookMove)
        bookMove = pb_probe(&polybook2, pos);
    }

    for (int i = 0; i < pos->rootMoves->size; i++)
      if (pos->rootMoves->move[i].pv[0] == bookMove) {
        RootMove tmp = pos->rootMoves->move[0];
        pos->rootMoves->move[0] = pos->rootMoves->move[i];
        pos->rootMoves->move[i] = tmp;
        playBookMove = true;
        break;
      }

    if (!playBookMove) {
      prefer_mate(pos);
      Threads.pos[0]->bestMoveChanges = 0;
      for (int idx = 1; idx < Threads.numThreads; idx++) {
        Threads.pos[idx]->bestMoveChanges = 0;
        thread_wake_up(Threads.pos[idx], THREAD_SEARCH);
      }

      thread_search(pos); // Let's start searching!
    }
  }

  // Stop can arrive before the main worker enters its PV loop. A helper
  // can also consume the budget first. Report a legal fallback without
  // inventing a depth, evaluation or WDL for a move we never searched.
  // Do this before parking on ponder/infinite so the GUI can see the limit.
  if (!playBookMove && pos->rootMoves->size && !sentRootPv) {
    RootMove *first = &pos->rootMoves->move[0];
    if (first->scoreDepth)
      uci_print_pv(pos, first->scoreDepth, -VALUE_INFINITE, VALUE_INFINITE);
    else {
      printf("info depth 0 multipv 1 nodes %" PRIu64 " pv %s\n",
             threads_nodes_searched(), uci_move(buf, first->pv[0], is_chess960()));
      fflush(stdout);
    }
  }

  uci_wait_bestmove(pos);

  // Stop the other threads if they have not stopped already
  Threads.stop = true;

  // Wait until all threads have finished
  if (pos->rootMoves->size > 0) {
    if (!playBookMove) {
      for (int idx = 1; idx < Threads.numThreads; idx++)
        thread_wait_until_sleeping(Threads.pos[idx]);
    }
  } else {
    pos->rootMoves->move[0].pv[0] = 0;
    pos->rootMoves->move[0].pvSize = 1;
    pos->rootMoves->size++;
    printf("info depth 0 score %s\n",
           uci_value(buf, checkers() ? -VALUE_MATE : VALUE_DRAW));
    fflush(stdout);
  }

  // A cancelled ponder, analysis or terminal position consumes no turn.
  // Do not grant an increment or even commit the initial clock in that case.
  if (Limits.npmsec) {
    if (Threads.ponder || Limits.infinite || !pos->rootMoves->move[0].pv[0])
      Time.availableNodes[us] = savedClock;
    else
      Time.availableNodes[us] = max((int64_t)0, Time.availableNodes[us] + Limits.inc[us]
                                    - (int64_t)(threads_nodes_searched() - Time.ponderNodes));
  }

  // Check if there are threads with a better score than main thread
  Position *bestThread = pos;
  if (    option_value(OPT_MULTI_PV) == 1
      && !playBookMove
      && !Limits.depth
      && skill_level() >= 20
      &&  pos->rootMoves->move[0].pv[0] != 0)
  {
    int i, num = 0, maxNum = min(pos->rootMoves->size, Threads.numThreads);
    Move mvs[maxNum];
    int64_t votes[maxNum];
    Value minScore = pos->rootMoves->move[0].score;
    for (int idx = 1; idx < Threads.numThreads; idx++)
      minScore = min(minScore, Threads.pos[idx]->rootMoves->move[0].score);
    for (int idx = 0; idx < Threads.numThreads; idx++) {
      Position *p = Threads.pos[idx];
      Move m = p->rootMoves->move[0].pv[0];
      for (i = 0; i < num; i++)
        if (mvs[i] == m) break;
      if (i == num) {
        num++;
        mvs[i] = m;
        votes[i] = 0;
      }
      votes[i] += (p->rootMoves->move[0].score - minScore + 14) * p->completedDepth;
    }
    int64_t bestVote = votes[0];
    for (int idx = 1; idx < Threads.numThreads; idx++) {
      Position *p = Threads.pos[idx];
      for (i = 0; mvs[i] != p->rootMoves->move[0].pv[0]; i++);
      if (abs(bestThread->rootMoves->move[0].score) >= VALUE_TB_WIN_IN_MAX_PLY) {
        // Make sure we pick the shortest mate
        if (p->rootMoves->move[0].score > bestThread->rootMoves->move[0].score)
          bestThread = p;
      } else if (p->rootMoves->move[0].score >= VALUE_TB_WIN_IN_MAX_PLY
          || (   p->rootMoves->move[0].score > VALUE_TB_LOSS_IN_MAX_PLY
              && votes[i] > bestVote))
      {
        bestVote = votes[i];
        bestThread = p;
      }
    }
  }

  Value selected = bestThread->rootMoves->move[0].score;
  mainThread.previousScore = selected == -VALUE_INFINITE ? VALUE_INFINITE : selected;

  // Send new PV when needed
  if (bestThread != pos)
    uci_print_pv(bestThread, bestThread->completedDepth,
                 -VALUE_INFINITE, VALUE_INFINITE);

  flockfile(stdout);
  printf("bestmove %s", uci_move(buf, bestThread->rootMoves->move[0].pv[0], is_chess960()));

  if (bestThread->rootMoves->move[0].pvSize > 1 || extract_ponder_from_tt(&bestThread->rootMoves->move[0], pos))
    printf(" ponder %s", uci_move(buf, bestThread->rootMoves->move[0].pv[1], is_chess960()));

  printf("\n");
  fflush(stdout);
  funlockfile(stdout);
}


// thread_search() is the main iterative deepening loop. It calls search()
// repeatedly with increasing depth until the allocated thinking time has
// been consumed, the user stops the search, or the maximum search depth is
// reached.

void thread_search(Position *pos)
{
  Value bestValue, alpha, beta, delta;
  Move pv[MAX_PLY + 1];
  Move lastBestMove = 0;
  Depth lastBestMoveDepth = 0;
  double timeReduction = 1.0, totBestMoveChanges = 0;
  int iterIdx = 0;

  Stack *ss = pos->st; // At least the seventh element of the allocated array.
  for (int i = -7; i < 3; i++) {
    memset(SStackBegin(ss[i]), 0, SStackSize);
#ifdef NNUE
    ss[i].accumulator.state[WHITE] = ACC_INIT;
    ss[i].accumulator.state[BLACK] = ACC_INIT;
#endif
  }
  (ss-1)->endMoves = pos->moveList;

  for (int i = -7; i < 0; i++)
    ss[i].history = &(*pos->counterMoveHistory)[0][0][0][0]; // Use as sentinel

  for (int i = 0; i <= MAX_PLY; i++)
    ss[i].ply = i;
  ss->pv = pv;

  bestValue = delta = alpha = -VALUE_INFINITE;
  beta = VALUE_INFINITE;
  pos->completedDepth = 0;

  if (pos->threadIdx == 0) {
    if (mainThread.previousScore == VALUE_INFINITE)
      for (int i = 0; i < 4; i++)
        mainThread.iterValue[i] = VALUE_ZERO;
    else
      for (int i = 0; i < 4; i++)
        mainThread.iterValue[i] = mainThread.previousScore;
  }

  memmove(&((*pos->lowPlyHistory)[0]), &((*pos->lowPlyHistory)[2]),
      (MAX_LPH - 2) * sizeof((*pos->lowPlyHistory)[0]));
  memset(&((*pos->lowPlyHistory)[MAX_LPH - 2]), 0, 2 * sizeof((*pos->lowPlyHistory)[0]));

  int multiPV = option_value(OPT_MULTI_PV);
  double level=skill_level();
  Move picked=0;
  if (level<20) multiPV=max(multiPV,4);
  int volatility=0;

  RootMoves *rm = pos->rootMoves;
  multiPV = min(multiPV, rm->size);
  pos->ttHitAverage = ttHitAverageWindow * ttHitAverageResolution / 2;
  int searchAgainCounter = 0;

  // Iterative deepening loop until requested to stop or the target depth
  // is reached.
  while (   ++pos->rootDepth < MAX_PLY
         && !Threads.stop
         && !(   Limits.depth
              && pos->threadIdx == 0
              && pos->rootDepth > Limits.depth))
  {
    // Age out PV variability metric
    if (pos->threadIdx == 0)
      totBestMoveChanges /= 2;

    // Save the last iteration's scores before first PV line is searched and
    // all the move scores except the (new) PV are set to -VALUE_INFINITE.
    for (int idx = 0; idx < rm->size; idx++)
      rm->move[idx].previousScore = rm->move[idx].score;

    pos->contempt = stm() == WHITE ?  make_score(base_ct, base_ct / 2)
                                   : -make_score(base_ct, base_ct / 2);

    int pvFirst = 0, pvLast = 0;

    if (!Threads.increaseDepth)
      searchAgainCounter++;

    // MultiPV loop. We perform a full root search for each PV line
    for (int pvIdx = 0; pvIdx < multiPV && !Threads.stop; pvIdx++) {
      pos->pvIdx = pvIdx;
      if (pvIdx == pvLast) {
        pvFirst = pvLast;
        for (pvLast++; pvLast < rm->size; pvLast++)
          if (rm->move[pvLast].tbRank != rm->move[pvFirst].tbRank)
            break;
        pos->pvLast = pvLast;
      }

      pos->selDepth = 0;

      // Skip the search if we have a mate value from DTM tables.
      if (abs(rm->move[pvIdx].tbRank) > 1000) {
        bestValue = rm->move[pvIdx].score = rm->move[pvIdx].tbScore;
        rm->move[pvIdx].scoreDepth = pos->rootDepth;
        alpha = -VALUE_INFINITE;
        beta = VALUE_INFINITE;
        goto skip_search;
      }

      // Reset aspiration window starting size
      if (pos->rootDepth >= 4) {
        Value previousScore = rm->move[pvIdx].previousScore;
        Value avg = rm->move[pvIdx].averageScore;
        // For volatile positions, use a wider window and an anchor
        // between the last two estimates. Never average a mate with cp.
        if (abs(avg) < VALUE_KNOWN_WIN && abs(previousScore) < VALUE_KNOWN_WIN)
          previousScore = (avg + previousScore) / 2;
        delta = PARAM(Aspiration) + PARAM(Volatility) * volatility / 100
              + (pos->threadIdx & 7);
        alpha = max(previousScore - delta, -VALUE_INFINITE);
        beta  = min(previousScore + delta,  VALUE_INFINITE);

        // Adjust contempt based on root move's previousScore
        int ct = base_ct + (113 - base_ct / 2) * previousScore / (abs(previousScore) + 147);
        pos->contempt = stm() == WHITE ?  make_score(ct, ct / 2)
                                       : -make_score(ct, ct / 2);
      }

      // Start with a small aspiration window and, in the case of a fail
      // high/low, re-search with a bigger window until we're not failing
      // high/low anymore.
      pos->failedHighCnt = 0;
      while (true) {
        Depth adjustedDepth = max(1, pos->rootDepth - pos->failedHighCnt - searchAgainCounter);
        bestValue = search_PV(pos, ss, alpha, beta, adjustedDepth);

        // Bring the best move to the front. It is critical that sorting
        // is done with a stable algorithm because all the values but the
        // first and eventually the new best one are set to -VALUE_INFINITE
        // and we want to keep the same order for all the moves except the
        // new PV that goes to the front. Note that in case of MultiPV
        // search the already searched PV lines are preserved.
        stable_sort(&rm->move[pvIdx], pvLast - pvIdx);

        // If search has been stopped, we break immediately. Sorting and
        // writing PV back to TT is safe because RootMoves is still
        // valid, although it refers to the previous iteration.
        if (Threads.stop)
          break;

        if (abs(bestValue) < VALUE_KNOWN_WIN) {
          Value *avg = &rm->move[pvIdx].averageScore;
          *avg = *avg == VALUE_NONE ? bestValue : (*avg + bestValue) / 2;
        }
        // When failing high/low give some update (without cluttering
        // the UI) before a re-search.
        if (   pos->threadIdx == 0
            && multiPV == 1
            && (bestValue <= alpha || bestValue >= beta)
            && now() - Time.startTime > 3000)
          uci_print_pv(pos, pos->rootDepth, alpha, beta);

        // In case of failing low/high increase aspiration window and
        // re-search, otherwise exit the loop.
        if (bestValue <= alpha) {
          // The previous alpha already failed. Revisit alternatives
          // before spending another wide search on the same move.
          beta = alpha;
          alpha = max(bestValue - delta, -VALUE_INFINITE);

          pos->failedHighCnt = 0;
          if (pos->threadIdx == 0)
            Threads.stopOnPonderhit = false;
        } else if (bestValue >= beta) {
          alpha = max(beta - delta, alpha);
          beta = min(bestValue + delta, VALUE_INFINITE);
          pos->failedHighCnt++;
        } else
          break;

        delta += delta / 2 + PARAM(AspirationGrowth);

        assert(alpha >= -VALUE_INFINITE && beta <= VALUE_INFINITE);
      }

      // Sort the PV lines searched so far and update the GUI
      stable_sort(&rm->move[pvFirst], pvIdx - pvFirst + 1);

skip_search:
      if (    pos->threadIdx == 0
          && (Threads.stop || pvIdx + 1 == multiPV || now() - Time.startTime > 3000))
        uci_print_pv(pos, pos->rootDepth, alpha, beta);
    }

    // Bounded EWMA of consecutive completed root score surprises.
    if (!Threads.stop && pos->rootDepth>1 && rm->move[0].previousScore!=-VALUE_INFINITE) {
      int surprise = min(240,abs(rm->move[0].score-rm->move[0].previousScore));
      volatility=(3*volatility+surprise+2)/4;
    }
    if (!Threads.stop)
      pos->completedDepth = pos->rootDepth;

    // With a live game clock spend no further iterations on a forced
    // reply or a mate in one. Finish the first iteration so the GUI
    // still gets a genuine score and PV. Respect explicit analysis
    // limits, filtered root moves, skill selection and pondering.
    if (!pos->threadIdx && !Threads.stop && use_time_management()
        && !Threads.ponder && !Limits.infinite && !Limits.depth
        && !Limits.nodes && !Limits.movetime && !Limits.mate
        && !Limits.numSearchmoves && multiPV == 1 && level >= 20
        && (rm->size == 1 || rm->move[0].score == mate_in(1)))
      break;

    // Every child (including capture of the last piece) is already
    // classified. Root move filtering and MultiPV have run normally.
    if (!Threads.stop && three_probe(pos, 0) != VALUE_NONE) break;

    if (rm->move[0].pv[0] != lastBestMove) {
      lastBestMove = rm->move[0].pv[0];
      lastBestMoveDepth = pos->rootDepth;
    }

    if (pos->threadIdx != 0)
      continue;

    // Helpers must not end a mate search before the main thread has
    // produced a move. MultiPV's last search need not be the best line.
    if (   Limits.mate && !Threads.stop
        && abs(rm->move[0].score) >= VALUE_MATE_IN_MAX_PLY
        && VALUE_MATE - abs(rm->move[0].score) <= 2 * Limits.mate)
      Threads.stop = true;

    if (!Threads.stop && level<20 && pos->rootDepth==1+(int)level)
      picked=skill_pick(rm,multiPV,level);


    // Do we have time for the next iteration? Can we stop searching now?
    if (    use_time_management()
        && !Threads.stop
        && !Threads.stopOnPonderhit)
    {
      // Only the first PV is the actual choice in a MultiPV search.
      bestValue = rm->move[0].score;
      double fallingEval = (440 + 5 * (mainThread.previousScore - bestValue)
                                + 5 * (mainThread.iterValue[iterIdx] - bestValue)) / 825.0;
      fallingEval = clamp(fallingEval, 0.5, 1.5);

      // If the best move is stable over several iterations, reduce time
      // accordingly
      timeReduction = clamp(0.75 + 0.60 * (pos->completedDepth - lastBestMoveDepth)
                                      / PARAM(TimeStable), 0.75, 1.60);
      double reduction = (1.47 + mainThread.previousTimeReduction) / (2.32 * timeReduction);

      // Use part of the gained time from a previous stable move for this move
      for (int i = 0; i < Threads.numThreads; i++) {
        totBestMoveChanges += atomic_exchange_explicit(&Threads.pos[i]->bestMoveChanges,0,memory_order_relaxed);
      }

      double bestMoveInstability = 1 + PARAM(TimeInstability) * 0.01 * totBestMoveChanges / Threads.numThreads;

      double totalTime = time_optimum() * fallingEval * reduction * bestMoveInstability
                       * (1 + PARAM(UncertaintyTime) * volatility / 24000.0);

      // A forced choice on which we already spent most of this
      // iteration seldom warrants another full iteration.
      double effort = (double)rm->move[0].effort / max(UINT64_C(1), load_rlx(pos->nodes));
      if (pos->completedDepth >= 8 && multiPV == 1)
        totalTime *= 1.0 - clamp((effort - 0.62) * 0.9, 0.0, 0.30);

      // Preserve clock for the next decision on forced replies.
      // This cap only applies to managed clocks outside ponder.
      if (rm->size == 1 && !Threads.ponder)
        totalTime = min(2.0 * max(1, Limits.npmsec), totalTime);

      // Stop the search if we have exceeded the totalTime
      if (time_elapsed() > totalTime) {
        // If we are allowed to ponder do not stop the search now but
        // keep pondering until the GUI sends "ponderhit" or "stop".
        if (Threads.ponder)
          Threads.stopOnPonderhit = true;
        else
          Threads.stop = true;
      }
      else if (   Threads.increaseDepth
               && !Threads.ponder
               && time_elapsed() > totalTime * PARAM(TimeDepth) * 0.01)
        Threads.increaseDepth = false;
      else
        Threads.increaseDepth = true;
    }

    mainThread.iterValue[iterIdx] = bestValue;
    iterIdx = (iterIdx + 1) & 3;
  }

  if (pos->threadIdx != 0)
    return;

  mainThread.previousTimeReduction = timeReduction;

  if (level<20) {
    if (!picked) picked=skill_pick(rm,multiPV,level);
    for (int i=1;i<rm->size;i++) if (rm->move[i].pv[0]==picked) {
      RootMove tmp=rm->move[0];
      rm->move[0]=rm->move[i];
      rm->move[i]=tmp;
      break;
    }
  }

}

// Count quiescence too. Poll each worker independently, avoiding an
// all-to-all invalidation of the workers' counters. In a single-worker
// search the node limit is exact, even during a long series of captures.
INLINE bool poll_search(Position *pos)
{
  if (unlikely(Limits.nodes && Threads.numThreads == 1 &&
               load_rlx(pos->nodes) >= Limits.nodes)) {
    store_rlx(Threads.stop, true);
    return true;
  }
  if (unlikely(--pos->callsCnt <= 0)) {
    pos->callsCnt = PARAM(TimePoll);
    if (Limits.nodes && Threads.numThreads > 1)
      pos->callsCnt = min((uint64_t)pos->callsCnt, 1 + Limits.nodes / (1024 * Threads.numThreads));
    check_time();
  }
  return load_rlx(Threads.stop);
}

// In a quiet position, prove there is a legal move cheaply. Only ask
// for full legal generation if no unpinned pawn or piece can move.
// This includes stalemates with a pinned rook/knight still on the board.
INLINE bool stalemate(Position *pos)
{
  Color us = stm();
  Bitboard freePieces = pieces_c(us) & ~blockers_for_king(pos, us);
  if (shift_bb(pawn_push(us), freePieces & pieces_p(PAWN)) & ~pieces())
    return false;
  Bitboard bb = freePieces & ~(pieces_p(KING) | pieces_p(PAWN));
  while (bb) {
    Square from = pop_lsb(&bb);
    if (attacks_from(type_of_p(piece_on(from)), from) & ~pieces_c(us))
      return false;
  }
  ExtMove *first = (pos->st - 1)->endMoves;
  return generate_legal(pos, first) == first;
}

// A three-piece table knows nothing about the moves before the root.
// On the losing side, an immediate reply completing a third occurrence
// overrides even an exact mate distance. Entering this table from a
// larger position resets reversible history on the final capture.
INLINE Value three_search(const Position *pos, int ply)
{
  Value v = three_probe(pos, ply);
  if (v < VALUE_DRAW && ply == 1 && pos->hasRepeated && has_game_cycle(pos, 1))
    return VALUE_DRAW;
  return v;
}

// search_node() is the main search function template for both PV
// and non-PV nodes
INLINE Value search_node(Position *pos, Stack *ss, Value alpha, Value beta,
    Depth depth, bool cutNode, const int NT)
{
  const bool PvNode = NT == PV;
  const bool rootNode = PvNode && ss->ply == 0;
  // Repeated positive extensions must never index reductions beyond MAX_MOVES.
  depth = min(depth, MAX_PLY - 1);
  const Depth maxNextDepth = rootNode ? depth : depth + 1;

  if (depth > 0 && poll_search(pos)) return 0;

  // Look for a possible draw by repetition. The quiescence path checks
  // separately, including recursive captures and evasions.
  if (   depth > 0 && pos->st->pliesFromNull >= 3
      && alpha < VALUE_DRAW
      && !rootNode
      && has_game_cycle(pos, ss->ply))
  {
    alpha = value_draw(pos);
    if (alpha >= beta)
      return alpha;
  }

  // Dive into quiescence search when the depth reaches zero
  if (depth <= 0)
    return  PvNode
          ?   checkers()
            ? qsearch_PV_true(pos, ss, alpha, beta, 0)
            : qsearch_PV_false(pos, ss, alpha, beta, 0)
          :   checkers()
            ? qsearch_NonPV_true(pos, ss, alpha, 0)
            : qsearch_NonPV_false(pos, ss, alpha, 0);

  assert(-VALUE_INFINITE <= alpha && alpha < beta && beta <= VALUE_INFINITE);
  assert(PvNode || (alpha == beta - 1));
  assert(0 < depth && depth < MAX_PLY);
  assert(!(PvNode && cutNode));

  Move pv[MAX_PLY+1], capturesSearched[32], quietsSearched[64];
  TTEntry snapshot, *tte = &snapshot;
  Key posKey;
  Move ttMove, move, excludedMove, bestMove;
  Depth extension, newDepth;
  Value bestValue, value, ttValue, eval, maxValue, probCutBeta;
  Value rawEval = VALUE_NONE;
  bool formerPv, givesCheck, improving, didLMR;
  bool captureOrPromotion, inCheck, doFullDepthSearch, moveCountPruning;
  bool ttCapture, singularQuietLMR;
  Piece movedPiece;
  int moveCount, captureCount, quietCount;

  // Step 1. Initialize node
  inCheck = checkers();
  moveCount = captureCount = quietCount =  ss->moveCount = 0;
  bestValue = -VALUE_INFINITE;
  maxValue = VALUE_INFINITE;

  // Used to send selDepth info to GUI
  if (PvNode && pos->selDepth < ss->ply)
    pos->selDepth = ss->ply;

  if (!rootNode) {
    // Step 2. Check for an immediate draw
    if (is_draw(pos) || ss->ply >= MAX_PLY)
      return  ss->ply >= MAX_PLY && !inCheck ? evaluate(pos)
                                             : value_draw(pos);

    if (!ss->excludedMove) {
      Value exact = three_search(pos, ss->ply);
      if (exact != VALUE_NONE) return exact;
    }

    // Step 3. Mate distance pruning. Even if we mate at the next move our
    // score would be at best mate_in(ss->ply+1), but if alpha is already
    // bigger because a shorter mate was found upward in the tree then
    // there is no need to search because we will never beat the current
    // alpha. Same logic but with reversed signs applies also in the
    // opposite condition of being mated instead of giving mate. In this
    // case return a fail-high score.
    if (PvNode) {
      alpha = max(mated_in(ss->ply), alpha);
      beta = min(mate_in(ss->ply+1), beta);
      if (alpha >= beta)
        return alpha;
    } else { // avoid assignment to beta (== alpha+1)
      if (alpha < mated_in(ss->ply))
        return mated_in(ss->ply);
      if (alpha >= mate_in(ss->ply+1))
        return alpha;
    }
  }

  assert(0 <= ss->ply && ss->ply < MAX_PLY);

  (ss+1)->ttPv = false;
  (ss+1)->excludedMove = bestMove = 0;
  (ss+2)->killers[0] = (ss+2)->killers[1] = 0;
  Square prevSq = to_sq((ss-1)->currentMove);

  // Initialize statScore to zero for the grandchildren of the current
  // position. So the statScore is shared between all grandchildren and only
  // the first grandchild starts with startScore = 0. Later grandchildren
  // start with the last calculated statScore of the previous grandchild.
  // This influences the reduction rules in LMR which are based on the
  // statScore of the parent position.
  if (!rootNode)
    (ss+2)->statScore = 0;

  // Step 4. Transposition table lookup. We don't want the score of a
  // partial search to overwrite a previous full search TT value, so we
  // use a different position key in case of an excluded move.
  excludedMove = ss->excludedMove;
  posKey = !excludedMove ? key() : key() ^ make_key(excludedMove);
  snapshot = tt_probe(posKey, &ss->ttHit);
  ttValue = ss->ttHit ? value_from_tt(tte_value(tte), ss->ply, rule50_count()) : VALUE_NONE;
  ttMove =  rootNode ? pos->rootMoves->move[pos->pvIdx].pv[0]
          : ss->ttHit    ? tte_move(tte) : 0;
  if (!excludedMove)
    ss->ttPv = PvNode || (ss->ttHit && tte_is_pv(tte));
  formerPv = ss->ttPv && !PvNode;

  if (   ss->ttPv && !rootNode
      && depth > 12
      && ss->ply - 1 < MAX_LPH
      && !captured_piece()
      && move_is_ok((ss-1)->currentMove))
    lph_update(*pos->lowPlyHistory, ss->ply - 1, (ss-1)->currentMove, stat_bonus(depth - 5));

  // pos->ttHitAverage can be used to approximate the running average of ttHit
  pos->ttHitAverage = (ttHitAverageWindow - 1) * pos->ttHitAverage / ttHitAverageWindow + ttHitAverageResolution * ss->ttHit;

  // At non-PV nodes we check for an early TT cutoff.
  if (  !PvNode
      && ss->ttHit
      && tte_depth(tte) >= depth
      && ttValue != VALUE_NONE // Possible in case of TT access race.
      && (ttValue >= beta ? (tte_bound(tte) & BOUND_LOWER)
                          : (tte_bound(tte) & BOUND_UPPER)))
  {
    // If ttMove is quiet, update move sorting heuristics on TT hit.
    if (ttMove) {
      if (ttValue >= beta) {
        if (!is_capture_or_promotion(pos, ttMove))
          update_quiet_stats(pos, ss, ttMove, stat_bonus(depth), depth);

        // Extra penalty for early quiet moves of the previous ply
        if ((ss-1)->moveCount <= 2 && !captured_piece())
          update_cm_stats(ss-1, piece_on(prevSq), prevSq, -stat_bonus(depth + 1));
      }
      // Penalty for a quiet ttMove that fails low
      else if (!is_capture_or_promotion(pos, ttMove)) {
        int penalty = -stat_bonus(depth);
        history_update(*pos->mainHistory, stm(), ttMove, penalty);
        update_cm_stats(ss, moved_piece(ttMove), to_sq(ttMove), penalty);
      }
    }
    if (rule50_count() < 90)
      return ttValue;
  }

  // Step 5. Tablebase probe
  if (!rootNode && TB_Cardinality) {
    int piecesCnt = popcount(pieces());

    if (    piecesCnt <= TB_Cardinality
        && (piecesCnt <  TB_Cardinality || depth >= TB_ProbeDepth)
        &&  rule50_count() == 0
        && !can_castle_any())
    {
      int found, wdl = TB_probe_wdl(pos, &found);

      if (found) {
        pos->tbHits++;

        int drawScore = TB_UseRule50 ? 1 : 0;

        value =  wdl < -drawScore ? VALUE_MATED_IN_MAX_PLY + ss->ply + 1
               : wdl >  drawScore ? VALUE_MATE_IN_MAX_PLY  - ss->ply - 1
                                  : VALUE_DRAW + 2 * wdl * drawScore;

        int b =  wdl < -drawScore ? BOUND_UPPER
               : wdl >  drawScore ? BOUND_LOWER : BOUND_EXACT;

        if (    b == BOUND_EXACT
            || (b == BOUND_LOWER ? value >= beta : value <= alpha))
        {
          tte_save(tte, posKey, value_to_tt(value, ss->ply), ss->ttPv, b,
              min(MAX_PLY - 1, depth + 6), 0, VALUE_NONE);
          return value;
        }

        if (piecesCnt <= TB_CardinalityDTM) {
          Value mate = TB_probe_dtm(pos, wdl, &found);
          if (found) {
            mate += wdl > 0 ? -ss->ply : ss->ply;
            tte_save(tte, posKey, value_to_tt(mate, ss->ply), ss->ttPv,
                BOUND_EXACT, min(MAX_PLY - 1, depth + 6), 0, VALUE_NONE);
            return mate;
          }
        }

        if (PvNode) {
          if (b == BOUND_LOWER) {
            bestValue = value;
            if (bestValue > alpha)
              alpha = bestValue;
          } else
            maxValue = value;
        }
      }
    }
  }

  // Step 6. Static evaluation of the position
  if (inCheck) {
    // Skip early pruning when in check
    ss->staticEval = eval = VALUE_NONE;
    improving = false;
    goto moves_loop;
  } else if (!rootNode && stalemate(pos)) {
    return VALUE_DRAW;
  } else if (excludedMove) {
    // The exclusion search shares its caller's position and stack frame.
    // It changes the legal choices, not the unadjusted neural evaluation.
    eval = ss->staticEval;
  } else if (ss->ttHit) {
    // Never assume anything about values stored in TT
    if ((eval = tte_eval(tte)) == VALUE_NONE)
      eval = evaluate(pos);
    rawEval = eval;
    ss->staticEval = eval = corrected(pos,rawEval);

    if (eval == VALUE_DRAW)
      eval = value_draw(pos);

    // Can ttValue be used as a better position evaluation?
    if (   ttValue != VALUE_NONE && abs(ttValue) < VALUE_TB_WIN_IN_MAX_PLY
        && (tte_bound(tte) & (ttValue > eval ? BOUND_LOWER : BOUND_UPPER)))
      eval = ttValue;
  } else {
    rawEval = ((ss-1)->currentMove != MOVE_NULL || PARAM(NullReeval) || PARAM(Correction))
            ? evaluate(pos) : -(ss-1)->staticEval + 2 * Tempo;
    ss->staticEval = eval = corrected(pos,rawEval);

    tte_save(tte, posKey, VALUE_NONE, ss->ttPv, BOUND_NONE, DEPTH_NONE, 0,
        rawEval);
  }

  if (   move_is_ok((ss-1)->currentMove)
      && !(ss-1)->checkersBB
      && !captured_piece() && !excludedMove)
  {
    int bonus = clamp(-depth * 4 * ((ss-1)->staticEval + ss->staticEval - 2 * Tempo), -1000, 1000);
    history_update(*pos->mainHistory, !stm(), (ss-1)->currentMove, bonus);
  }

  improving =  (ss-2)->staticEval == VALUE_NONE
             ? (ss->staticEval > (ss-4)->staticEval || (ss-4)->staticEval == VALUE_NONE)
             :  ss->staticEval > (ss-2)->staticEval;

  // The selective variant uses the change since our previous turn
  // and the available hash move. Keep the old path for paired ablation.
  if (PARAM(SearchSelective)) {
    if (!PvNode && !excludedMove && !ss->ttPv && abs(beta) < VALUE_KNOWN_WIN) {
      if (depth <= 3 && eval < alpha - PARAM(RazorQuadratic) * depth * depth)
        return qsearch_NonPV_false(pos, ss, alpha, 0);

      if (depth < PARAM(FutilityDepth) && eval >= beta && eval < VALUE_KNOWN_WIN
          && (!ttMove || is_capture_or_promotion(pos,ttMove))) {
        int unit = PARAM(FutilityMargin) * PARAM(RFPPercent) / 100;
        int margin = (unit + min(depth,10)*2 - (!ss->ttHit ? unit / 4 : 0)) * depth;
        margin -= 2 * improving * unit;
        if (eval - margin >= beta)
          return beta + (eval - beta) * PARAM(FailHighWeight) / 100;
      }
    }
  } else if (   !PvNode
      &&  depth < PARAM(FutilityDepth)
      &&  eval - futility_margin(depth, improving) >= beta
      &&  eval < VALUE_KNOWN_WIN)  // Do not return unproven wins
    return eval; // - futility_margin(depth); (do not do the right thing)

  // Step 8. Null move search with verification search (is omitted in PV nodes)
  if (   !PvNode
      && PARAM(NullMove)
      && (!PARAM(SearchSelective) || (cutNode && beta > -1500))
      && (ss-1)->currentMove != MOVE_NULL
      && (ss-1)->statScore < 24185
      && eval >= beta
      && eval >= ss->staticEval
      && ss->staticEval >= beta - 24 * depth - 34 * improving + 162 * ss->ttPv + PARAM(NullEval)
      && !excludedMove
      && non_pawn_material_c(stm())
      && (ss->ply >= pos->nmpMinPly || stm() != pos->nmpColor))
  {
    assert(eval - beta >= 0);

    // Null move dynamic reduction based on depth and value
    Depth R = (PARAM(NullBase) + PARAM(NullSlope) * depth) / 256 + min((eval - beta) / PARAM(NullDivisor), 3);

    if (PARAM(SearchSelective))
      R += 1 + (depth >= 9);
    ss->currentMove = MOVE_NULL;
    ss->history = &(*pos->counterMoveHistory)[0][0][0][0];

    do_null_move(pos);
    ss->endMoves = (ss-1)->endMoves;
    Value nullValue = -search_NonPV(pos, ss+1, -beta, depth-R, !cutNode);
    undo_null_move(pos);
    if (load_rlx(Threads.stop)) return 0;

    if (nullValue >= beta) {
      // Do not return unproven mate or TB scores
      if (nullValue >= VALUE_TB_WIN_IN_MAX_PLY)
        nullValue = beta;

      if (pos->nmpMinPly || (abs(beta) < VALUE_KNOWN_WIN && depth < PARAM(NullVerify)))
        return nullValue;

      assert(!pos->nmpMinPly);

      // Do verification search at high depths with null move pruning
      // disabled for us, until ply exceeds nmpMinPly.
      pos->nmpMinPly = ss->ply + 3 * (depth-R) / 4;
      pos->nmpColor = stm();

      Value v = search_NonPV(pos, ss, beta-1, depth-R, false);

      pos->nmpMinPly = 0;
      if (load_rlx(Threads.stop)) return 0;

      if (v >= beta)
        return nullValue;
    }
  }

  if (PARAM(SearchSelective) && ss->staticEval >= beta)
    improving = true;

  probCutBeta = beta + PARAM(ProbCutMargin) - PARAM(ProbCutImproving) * improving;

  // Step 9. ProbCut
  // If we have a good enough capture and a reduced search returns a value
  // much above beta, we can (almost) safely prune the previous move.
  if (   !PvNode && !excludedMove
      &&  PARAM(ProbCut) && depth > 4
      &&  abs(beta) < VALUE_TB_WIN_IN_MAX_PLY
      && !(   ss->ttHit
           && tte_depth(tte) >= depth - 3
           && ttValue != VALUE_NONE
           && ttValue < probCutBeta))
  {
    mp_init_pc(pos, ttMove, probCutBeta - ss->staticEval);
    int probCutCount = PARAM(ProbCutMoves) + 2 * cutNode;
    bool ttPv = ss->ttPv;
    ss->ttPv = false;

    while (  (move = next_move(pos, 0))
           && probCutCount)
      if (move != excludedMove && is_legal(pos, move)) {
        assert(is_capture_or_promotion(pos, move));
        assert(depth >= 5);

        captureOrPromotion = true;
        probCutCount--;

        ss->currentMove = move;
        ss->history = &(*pos->counterMoveHistory)[inCheck][captureOrPromotion][moved_piece(move)][to_sq(move)];
        givesCheck = gives_check(pos, ss, move);
        do_move(pos, move, givesCheck);

        // Perform a preliminary qsearch to verify that the move holds
        value =   givesCheck
               ? -qsearch_NonPV_true(pos, ss+1, -probCutBeta, 0)
               : -qsearch_NonPV_false(pos, ss+1, -probCutBeta, 0);

        // If the qsearch held, perform the regular search
        if (value >= probCutBeta)
          value = -search_NonPV(pos, ss+1, -probCutBeta, depth - 4, !cutNode);

        undo_move(pos, move);
        if (load_rlx(Threads.stop)) return 0;
        if (value >= probCutBeta) {
          if (!(   ss->ttHit
                && tte_depth(tte) >= depth - 3
                && ttValue != VALUE_NONE))
            tte_save(tte, posKey, value_to_tt(value, ss->ply), ttPv,
                BOUND_LOWER, depth - 3, move, rawEval);
          if (PARAM(SearchSelective) && abs(value) < VALUE_TB_WIN_IN_MAX_PLY)
            return value - (probCutBeta - beta);
          return value;
        }
      }
    ss->ttPv = ttPv;
  }

  // Step 10. Internal iterative reduction when no hash move is available.
  if (!excludedMove && depth >= PARAM(IIRDepth) && !ttMove && (PvNode || (PARAM(SearchSelective) && cutNode)))
    depth -= PARAM(SearchSelective) ? 1 : 2;

moves_loop: // When in check search starts from here

  ttCapture = ttMove && is_capture_or_promotion(pos, ttMove);

  // A strong capture lower bound may suffice even at a shallower depth.
  probCutBeta = beta + 400;
  if (   (inCheck || PARAM(SearchSelective))
      && !PvNode && !excludedMove
      && depth >= 4
      && ttCapture
      && (tte_bound(tte) & BOUND_LOWER)
      && tte_depth(tte) >= depth - 3
      && ttValue >= probCutBeta
      && abs(ttValue) <= VALUE_KNOWN_WIN
      && abs(beta) <= VALUE_KNOWN_WIN
     )
    return probCutBeta;

  PieceToHistory *cmh  = (ss-1)->history;
  PieceToHistory *fmh  = (ss-2)->history;
  PieceToHistory *fmh2 = (ss-4)->history;


  mp_init(pos, ttMove, depth, ss->ply);

  value = bestValue;
  singularQuietLMR = moveCountPruning = false;

  // Indicate PvNodes that will probably fail low if node was searched with
  // non-PV search at depth equal to or greater than current depth and the
  // result of the search was far below alpha
  bool likelyFailLow =   PvNode
                      && ttMove
                      && (tte_bound(tte) & BOUND_UPPER)
                      && tte_depth(tte) >= depth;

  // Step 12. Loop through moves
  // Loop through all pseudo-legal moves until no moves remain or a beta
  // cutoff occurs
  while ((move = next_move(pos, moveCountPruning))) {
    assert(move_is_ok(move));

    if (move == excludedMove)
      continue;

    // At root obey the "searchmoves" option and skip moves not listed
    // inRoot Move List. As a consequence any illegal move is also skipped.
    // In MultiPV mode we also skip PV moves which have been already
    // searched.
    if (rootNode) {
      int idx;
      for (idx = pos->pvIdx; idx < pos->pvLast; idx++)
        if (pos->rootMoves->move[idx].pv[0] == move)
          break;
      if (idx == pos->pvLast)
        continue;
    }

    // Check for legality just before making the move
    if (!rootNode && !is_legal(pos, move))
      continue;

    ss->moveCount = ++moveCount;

    if (rootNode && pos->threadIdx == 0 && now() - Time.startTime > 3000) {
      char buf[16];
      printf("info depth %d currmove %s currmovenumber %d\n",
             depth,
             uci_move(buf, move, is_chess960()),
             moveCount + pos->pvIdx);
      fflush(stdout);
    }

    if (PvNode)
      (ss+1)->pv = NULL;

    extension = 0;
    captureOrPromotion = is_capture_or_promotion(pos, move);
    movedPiece = moved_piece(move);

    givesCheck = gives_check(pos, ss, move);

    // Calculate new depth for this move
    newDepth = depth - 1;

    // Step 13. Pruning at shallow depth
    if (  !rootNode
        && non_pawn_material_c(stm())
        && bestValue > VALUE_TB_LOSS_IN_MAX_PLY)
    {
      // Skip quiet moves if movecount exceeds our FutilityMoveCount threshold
      moveCountPruning = PARAM(LateMovePruning) && moveCount >= futility_move_count(improving, depth);

      // Reduced depth of the next LMR search
      int lmrDepth = max(newDepth - reduction(improving, depth, moveCount), 0);

      if (   captureOrPromotion
          || givesCheck)
      {
        // Never discard a high-value capture solely on the basis of
        // its history. This applies to exchanges and defensive captures.
        if (!inCheck && !givesCheck && type_of_m(move) == NORMAL && lmrDepth < 1
            && type_of_p(piece_on(to_sq(move))) == PAWN
            && (*pos->captureHistory)[movedPiece][to_sq(move)][PAWN] < 0)
          continue;

        // SEE cannot price a forced reply to a protected contact check.
        // Keep knight forks and queen sacrifices against a boxed king.
        if (type_of_m(move) != PROMOTION
            && !(givesCheck && forcing_check(pos, move))
            && (alpha >= VALUE_DRAW || non_pawn_material_c(stm()) != PieceValue[MG][movedPiece])
            && !see_test(pos, move, -PARAM(SEEThreshold) * depth))
          continue;

      } else {

        int follow = (*cmh)[movedPiece][to_sq(move)] + (*fmh)[movedPiece][to_sq(move)];
        int history = follow + 2 * (*pos->mainHistory)[stm()][from_to(move)];
        if (!inCheck && follow < -3900 * depth) continue;
        lmrDepth = max(0, lmrDepth + history / 7500);

        // Futility pruning: parent node
        if (   lmrDepth < PARAM(FutilityParentDepth)
            && !inCheck
            && ss->staticEval + PARAM(FutilityParent) + PARAM(FutilitySlope) * lmrDepth <= alpha
            && history < 24000)
          continue;

        // Prune moves with negative SEE at low depths and below a decreasing
        // threshold at higher depths.
        if (!see_test(pos, move, -(PARAM(SEEQuiet) - min(lmrDepth, 18)) * lmrDepth * lmrDepth))
          continue;
      }
    }

    // Step 14. Extensions

    // Singular extension search. If all moves but one fail low on a search
    // of (alpha-s, beta-s), and just one fails high on (alpha, beta), then
    // that move is singular and should be extended. To verify this we do a
    // reduced search on all the other moves but the ttMove and if the
    // result is lower than ttValue minus a margin, then we extend the ttMove.
    if (    PARAM(Singular) && depth >= PARAM(SingularDepth)
        &&  move == ttMove
        && !rootNode && ss->ply < 2 * pos->rootDepth
        && !excludedMove // No recursive singular search
     /* &&  ttValue != VALUE_NONE implicit in the next condition */
        &&  abs(ttValue) < VALUE_KNOWN_WIN
        && (tte_bound(tte) & BOUND_LOWER)
        &&  tte_depth(tte) >= depth - 3)
    {
      Value singularBeta = ttValue - ((formerPv + 4) * depth) / 2;
      Depth singularDepth = (depth - 1 + 3 * formerPv) / 2;
      ss->excludedMove = move;
      Move cm = ss->countermove;
      Move k1 = ss->mpKillers[0], k2 = ss->mpKillers[1];
      value = search_NonPV(pos, ss, singularBeta - 1, singularDepth, cutNode);
      ss->excludedMove = 0;

      if (load_rlx(Threads.stop)) return 0;
      if (value < singularBeta) {
        extension = 1;
        singularQuietLMR = !ttCapture;
        if (!PvNode && value < singularBeta - PARAM(SingularDouble))
          extension = 2;
      }

      // Multi-cut pruning. Our ttMove is assumed to fail high, and now we
      // failed high also on a reduced search without the ttMove. So we
      // assume that this expected cut-node is not singular, i.e. multiple
      // moves fail high. We therefore prune the whole subtree by returning
      // a soft bound.
      else if (singularBeta >= beta)
        return singularBeta;

      // An alternative also exceeded the singular threshold. A
      // second exclusion search is expensive and reuses the same frame.
      else if (PARAM(SearchSelective) && ttValue >= beta)
        extension = cutNode ? -2 : -1;

      ss->moveCount = moveCount;
      ss->staticEval = inCheck ? VALUE_NONE : corrected(pos, rawEval);
      ss->ttHit = true;
      // The call to search_NonPV with the same value of ss messed up our
      // move picker data. So we fix it.
      mp_init(pos, ttMove, depth, ss->ply);
      ss->stage++;
      ss->countermove = cm; // pedantic
      ss->mpKillers[0] = k1; ss->mpKillers[1] = k2;

    }

    // Add extension to new depth
    newDepth += extension;

    // Speculative prefetch as early as possible
    prefetch(tt_first_entry(key_after(pos, move)));

    // Update the current move (this must be done after singular extension
    // search)
    ss->currentMove = move;
    ss->history = &(*pos->counterMoveHistory)[inCheck][captureOrPromotion][movedPiece][to_sq(move)];

    // Step 15. Make the move.
    uint64_t before = rootNode ? load_rlx(pos->nodes) : 0;
    do_move(pos, move, givesCheck);
    // Only include a root that already occurred earlier when checking repetition.
    if (rootNode) pos->st[-1].key ^= pos->rootKeyFlip;

    // Step 16. Late moves reduction / extension (LMR)
    // We use various heuristics for the children of a node after the first
    // child has been searched. In general we would like to reduce them, but
    // there are many cases where we extend a child if it has good chances
    // to be "interesting".
    if (    PARAM(LMR) && depth >= PARAM(LMRMinDepth)
        &&  moveCount > 1 + 2 * rootNode
        && (   !captureOrPromotion
            || moveCountPruning
            || ss->staticEval + PieceValue[EG][captured_piece()] <= alpha
            || cutNode
            || (!PvNode && !formerPv && (*pos->captureHistory)[movedPiece][to_sq(move)][type_of_p(captured_piece())] < 3678)
            || pos->ttHitAverage < 432 * ttHitAverageResolution * ttHitAverageWindow / 1024)
        && (!PvNode || ss->ply > 1 || pos->threadIdx % 4 != 3))
    {
      Depth r = reduction(improving, depth, moveCount);

      // Decrease reduction if the ttHit runing average is large
      if (pos->ttHitAverage > 537 * ttHitAverageResolution * ttHitAverageWindow / 1024)
        r--;

      // Decrease reduction if position is or has been on the PV and the node
      // is not likely to fail low
      if (ss->ttPv && !likelyFailLow)
        r -= PARAM(LMRPVBonus);

      // Increase reduction at root and non-PV nodes when the best move
      // does not change frequently
      if ((rootNode || !PvNode) && pos->rootDepth > 10 && pos->bestMoveChanges <= 2)
        r++;

      // Decrease reduction if opponent's move count is high
      if ((ss-1)->moveCount > 13)
        r--;

      // Decrease reduction if ttMove has been singularly extended
      if (singularQuietLMR)
        r--;

      if (!captureOrPromotion) {
        // Increase reduction if ttMove is a capture
        if (ttCapture)
          r++;

        // Increase reduction at root if failing high
        if (rootNode)
          r += pos->failedHighCnt * pos->failedHighCnt * moveCount / 512;

        // Increase reduction for cut nodes
        if (cutNode)
          r += PARAM(LMRCutBonus);

        ss->statScore =  (*cmh )[movedPiece][to_sq(move)]
                       + (*fmh )[movedPiece][to_sq(move)]
                       + (*fmh2)[movedPiece][to_sq(move)]
                       + (*pos->mainHistory)[!stm()][from_to(move)]
                       - PARAM(HistoryBias);

        if (!inCheck)
          r -= ss->statScore / PARAM(LMRHistory);
      }

      if (PARAM(DynamicLMR)) {
        if (cutNode && !ttMove) r++;
        // Revisit sound checking threats that could disappear behind
        // several plies of reduction, especially after a quiet hash move.
        if (givesCheck && !captureOrPromotion && r > 2) r = 2;
        if (givesCheck) r--;
        if (captureOrPromotion) {
          int hist = (*pos->captureHistory)[movedPiece][to_sq(move)][type_of_p(captured_piece())];
          r -= clamp(hist / 3400, -1, 1);
        } else if (!inCheck) {
          // Scale from the quiet history score, net of the existing term.
          r -= ss->statScore / max(PARAM(LMRHistory) / 2, 1)
             - ss->statScore / PARAM(LMRHistory);
        }
      }
      Depth d = clamp(newDepth - r, 1, newDepth + (r < -1 && moveCount <= 5 && ss->ply < 2 * pos->rootDepth));

      value = -search_NonPV(pos, ss+1, -(alpha+1), d, 1);

      if (PARAM(DynamicLMR) && value > alpha && d < newDepth && abs(bestValue) < VALUE_KNOWN_WIN) {
        if (value > bestValue + PARAM(LMRResearch) && ss->ply < 2 * pos->rootDepth)
          newDepth++;
        else if (value < bestValue + 7 && newDepth > 1)
          newDepth--;
      }
      doFullDepthSearch = value > alpha && d < newDepth;
      didLMR = true;
    } else {
      doFullDepthSearch = !PvNode || moveCount > 1;
      didLMR = false;
    }

    // Step 17. Full depth search when LMR is skipped or fails high.
    if (doFullDepthSearch) {
      value = -search_NonPV(pos, ss+1, -(alpha+1), newDepth, !cutNode);

      if (didLMR && !captureOrPromotion) {
        int bonus = value > alpha ?  stat_bonus(newDepth)
                                  : -stat_bonus(newDepth);

        update_cm_stats(ss, movedPiece, to_sq(move), bonus);
      }
    }

    // For PV nodes only, do a full PV search on the first move or after a fail
    // high (in the latter case search only if value < beta), otherwise let the
    // parent node fail low with value <= alpha and try another move.
    if (   PvNode
        && (moveCount == 1 || (value > alpha && (rootNode || value < beta))))
    {
      (ss+1)->pv = pv;
      (ss+1)->pv[0] = 0;

      value = -search_PV(pos, ss+1, -beta, -alpha, min(maxNextDepth, newDepth));
    }

    // Step 18. Undo move
    // Restore the root key for its next child.
    if (rootNode) pos->st[-1].key ^= pos->rootKeyFlip;
    undo_move(pos, move);

    assert(value > -VALUE_INFINITE && value < VALUE_INFINITE);

    // Step 19. Check for a new best move
    // Finished searching the move. If a stop occurred, the return value of
    // the search cannot be trusted, and we return immediately without
    // updating best move, PV and TT.
    if (load_rlx(Threads.stop))
      return 0;

    if (rootNode) {
      RootMove *rm = NULL;
      for (int idx = 0; idx < pos->rootMoves->size; idx++)
        if (pos->rootMoves->move[idx].pv[0] == move) {
          rm = &pos->rootMoves->move[idx];
          break;
        }

      rm->effort += load_rlx(pos->nodes) - before;
      // PV move or new best move ?
      if (moveCount == 1 || value > alpha) {
        rm->score = value;
        rm->scoreDepth = pos->rootDepth;
        rm->selDepth = pos->selDepth;
        rm->pvSize = 1;

        assert((ss+1)->pv);

        for (Move *m = (ss+1)->pv; *m; ++m)
          rm->pv[rm->pvSize++] = *m;

        // We record how often the best move has been changed in each
        // iteration. This information is used for time management: When
        // the best move changes frequently, we allocate some more time.
        if (moveCount > 1)
          pos->bestMoveChanges++;
      } else
        // All other moves but the PV are set to the lowest value: this is
        // not a problem when sorting because the sort is stable and the
        // move position in the list is preserved - just the PV is pushed up.
        rm->score = -VALUE_INFINITE;
    }

    if (value > bestValue) {
      bestValue = value;

      if (value > alpha) {
        bestMove = move;

        if (PvNode && !rootNode) // Update pv even in fail-high case
          update_pv(ss->pv, move, (ss+1)->pv);

        if (PvNode && value < beta) {
          alpha = value;
          // The first PV raised alpha. Spend progressively less on
          // alternatives when there is no mate or tablebase score.
          if (PARAM(SearchSelective) && !rootNode && depth >= 3 && depth <= 12
              && abs(value) < VALUE_KNOWN_WIN)
            --depth;
        }
        else {
          assert(value >= beta); // Fail high
          ss->statScore = 0;
          break;
        }
      }
    }

    if (move != bestMove) {
      if (captureOrPromotion && captureCount < 32)
        capturesSearched[captureCount++] = move;

      else if (!captureOrPromotion && quietCount < 64)
        quietsSearched[quietCount++] = move;
    }
  }

  // Step 20. Check for mate and stalemate
  // All legal moves have been searched and if there are no legal moves,
  // it must be a mate or a stalemate. If we are in a singular extension
  // search then return a fail low score.
  if (!moveCount)
    bestValue = excludedMove ? alpha
               :     inCheck ? mated_in(ss->ply) : VALUE_DRAW;
  else if (bestMove) {
    // Quiet best move: update move sorting heuristics
    if (!is_capture_or_promotion(pos, bestMove)) {
      int bonus =  bestValue > beta + PawnValueMg
                 ? stat_bonus(depth + 1)
                 : min(stat_bonus(depth+1), stat_bonus(depth));
      update_quiet_stats(pos, ss, bestMove, bonus, depth);

      // Decrease all the other played quiet moves
      for (int i = 0; i < quietCount; i++) {
        history_update(*pos->mainHistory, stm(), quietsSearched[i], -bonus);
        update_cm_stats(ss, moved_piece(quietsSearched[i]),
            to_sq(quietsSearched[i]), -bonus);
      }
    }

    update_capture_stats(pos, bestMove, capturesSearched, captureCount,
        stat_bonus(depth + 1));

    // Extra penalty for a quiet early move that was not a TT move or main
    // killer move in previous ply when it gets refuted
    if (  ((ss-1)->moveCount == 1 + (ss-1)->ttHit || (ss-1)->currentMove == (ss-1)->killers[0])
        && !captured_piece())
      update_cm_stats(ss-1, piece_on(prevSq), prevSq, -stat_bonus(depth + 1));
  }
  // Bonus for prior countermove that caused the fail low
  else if (   (depth >= 3 || PvNode)
           && !captured_piece())
    update_cm_stats(ss-1, piece_on(prevSq), prevSq, stat_bonus(depth));

  if (PvNode)
    bestValue = min(bestValue, maxValue);

  // A lower bound carries less information than an exact score.
  if (PARAM(SearchSelective) && bestValue > beta && abs(bestValue) < VALUE_KNOWN_WIN
      && abs(beta) < VALUE_KNOWN_WIN)
    bestValue -= (bestValue - beta) / (depth + 1);

  // If no good move is found and the previous position was ttPv, then the
  // previous opponent move is probably good and the new position is added
  // to the search tree
  if (bestValue <= alpha)
    ss->ttPv = ss->ttPv || ((ss-1)->ttPv && depth > 3);
  // Otherwise, a countermove has been found and if the position is in the
  // last leaf in the search tree, remove the position from the search tree.
  else if (depth > 3)
    ss->ttPv = ss->ttPv && (ss+1)->ttPv;

  // A restricted root is not a minimax result for the full position.
  if (!excludedMove && !(rootNode && (pos->pvIdx || Limits.numSearchmoves)))
    tte_save(tte, posKey, value_to_tt(bestValue, ss->ply), ss->ttPv,
        bestValue >= beta ? BOUND_LOWER :
        PvNode && bestMove ? BOUND_EXACT : BOUND_UPPER,
        depth, bestMove, rawEval);

  // Only learn when the bound supports the direction of the residual.
  if (PARAM(Correction) && !inCheck && !excludedMove && !rootNode && moveCount
      && abs(bestValue)<VALUE_KNOWN_WIN && abs(rawEval)<VALUE_KNOWN_WIN
      && (!bestMove || !is_capture_or_promotion(pos,bestMove))
      && (bestMove || bestValue < ss->staticEval)
      && (bestValue < beta || bestValue > ss->staticEval)) {
    int diff = bestValue - ss->staticEval;
    int bonus = clamp(diff * depth * PARAM(CorrectionRate) / 16, -768, 768);
    learn_corr(corr_slot(pos), bonus);
    learn_corr(piece_corr_slot(pos, WHITE), bonus);
    learn_corr(piece_corr_slot(pos, BLACK), bonus);
  }

  assert(bestValue > -VALUE_INFINITE && bestValue < VALUE_INFINITE);

  return bestValue;
}

// search_PV() is the main search function for PV nodes
static NOINLINE Value search_PV(Position *pos, Stack *ss, Value alpha,
    Value beta, Depth depth)
{
  return search_node(pos, ss, alpha, beta, depth, 0, PV);
}

// search_NonPV is the main search function for non-PV nodes
static NOINLINE Value search_NonPV(Position *pos, Stack *ss, Value alpha,
    Depth depth, bool cutNode)
{
  return search_node(pos, ss, alpha, alpha+1, depth, cutNode, NonPV);
}

// qsearch_node() is the quiescence search function template, which is
// called by the main search function with zero depth, or recursively with
// further decreasing depth per call.
INLINE Value qsearch_node(Position *pos, Stack *ss, Value alpha, Value beta,
    Depth depth, const int NT, const bool InCheck)
{
  const bool PvNode = NT == PV;

  assert(InCheck == (bool)checkers());
  assert(alpha >= -VALUE_INFINITE && alpha < beta && beta <= VALUE_INFINITE);
  assert(PvNode || (alpha == beta - 1));
  assert(depth <= 0);

  Move pv[MAX_PLY+1];
  TTEntry snapshot, *tte = &snapshot;
  Key posKey;
  Move ttMove, move, bestMove;
  Value bestValue, value, ttValue, futilityValue, futilityBase, oldAlpha;
  bool pvHit, givesCheck;
  Depth ttDepth;
  int moveCount;

  if (PvNode) {
    oldAlpha = alpha; // To flag BOUND_EXACT when eval above alpha and no available moves
    (ss+1)->pv = pv;
    ss->pv[0] = 0;
  }

  bestMove = 0;
  moveCount = 0;

  if (poll_search(pos)) return 0;
  if (pos->st->pliesFromNull >= 3 && alpha < VALUE_DRAW && has_game_cycle(pos, ss->ply)) {
    alpha = value_draw(pos);
    if (alpha >= beta) return alpha;
  }
  if (PvNode && pos->selDepth < ss->ply) pos->selDepth = ss->ply;
  // Check for an instant draw or if the maximum ply has been reached
  if (is_draw(pos) || ss->ply >= MAX_PLY)
    return ss->ply >= MAX_PLY && !InCheck ? evaluate(pos) : VALUE_DRAW;

  assert(0 <= ss->ply && ss->ply < MAX_PLY);

  Value exact = three_search(pos, ss->ply);
  if (exact != VALUE_NONE) return exact;

  // In sparse endings a quiet rook or queen check can start a forcing
  // sequence even when no capture is available. Include these checks
  // at the first quiescence ply.
  bool checks = PARAM(QSelective) && !InCheck && depth == 0 &&
                popcount(pieces()) <= 9 && pieces_cpp(stm(), ROOK, QUEEN);
  // A protected contact check can force a smothered mate even
  // in a crowded position. Only open the quiet-check phase for a
  // boxed-in king, and only at the first quiescence ply.
  if (PARAM(QSelective) && !InCheck && depth == 0 && !checks && pieces_cp(stm(), QUEEN)) {
    Bitboard flights = attacks_from_king(ss->ksq) & ~pieces_c(!stm())
                     & ~pawn_attacks_bb(pieces_cp(stm(), PAWN), stm());
    checks = !more_than_one(flights);
  }
  // A queen sacrifice can force a defender to occupy the king's
  // last flight square. Allow the knight follow-up after the evasion.
  // A new budget requires the loss of another queen, so a cycle of
  // quiet checks cannot renew it indefinitely.
  if (PARAM(QSelective) && !InCheck && depth < 0 && type_of_p(captured_piece()) == QUEEN
      && (ss-1)->checkersBB && pieces_cp(stm(), KNIGHT)
      && !(attacks_from_king(ss->ksq) & ~pieces_c(!stm())
           & ~pawn_attacks_bb(pieces_cp(stm(), PAWN), stm())))
    checks = true;
  if (PARAM(QSelective) && !InCheck)
    depth = checks ? DEPTH_QS_CHECKS : DEPTH_QS_NO_CHECKS;
  // Decide whether or not to include checks: this fixes also the type of
  // TT entry depth that we are going to use. Note that in qsearch we use
  // only two types of depth in TT: DEPTH_QS_CHECKS or DEPTH_QS_NO_CHECKS.
  ttDepth = InCheck || depth >= DEPTH_QS_CHECKS ? DEPTH_QS_CHECKS
                                                : DEPTH_QS_NO_CHECKS;

  // Transposition table lookup
  posKey = key();
  snapshot = tt_probe(posKey, &ss->ttHit);
  ttValue = ss->ttHit ? value_from_tt(tte_value(tte), ss->ply, rule50_count()) : VALUE_NONE;
  ttMove = ss->ttHit ? tte_move(tte) : 0;
  pvHit = ss->ttHit && tte_is_pv(tte);

  if (  !PvNode
      && ss->ttHit
      && rule50_count() < 90
      && tte_depth(tte) >= ttDepth
      && ttValue != VALUE_NONE // Only in case of TT access race
      && (ttValue >= beta ? (tte_bound(tte) &  BOUND_LOWER)
                          : (tte_bound(tte) &  BOUND_UPPER)))
    return ttValue;

  // A TT cutoff above was already checked for legal moves on insertion.
  if (!InCheck && stalemate(pos)) return VALUE_DRAW;
  Value rawEval = VALUE_NONE;
  // Evaluate the position statically
  if (InCheck) {
    ss->staticEval = VALUE_NONE;
    bestValue = futilityBase = -VALUE_INFINITE;
  } else {
    if (ss->ttHit) {
      // Never assume anything about values stored in TT
      if ((rawEval = tte_eval(tte)) == VALUE_NONE) rawEval = evaluate(pos);
      ss->staticEval = bestValue = corrected(pos,rawEval);

      // Can ttValue be used as a better position evaluation?
      if (    ttValue != VALUE_NONE && abs(ttValue) < VALUE_TB_WIN_IN_MAX_PLY
          && (tte_bound(tte) & (ttValue > bestValue ? BOUND_LOWER : BOUND_UPPER)))
        bestValue = ttValue;
    } else {
      rawEval = ((ss-1)->currentMove != MOVE_NULL || PARAM(NullReeval) || PARAM(Correction))
              ? evaluate(pos) : -(ss-1)->staticEval + 2 * Tempo;
      ss->staticEval = bestValue = corrected(pos,rawEval);
    }

    // Stand pat. Return immediately if static value is at least beta
    if (bestValue >= beta) {
      if (!ss->ttHit)
        tte_save(tte, posKey, value_to_tt(bestValue, ss->ply), false,
            BOUND_LOWER, DEPTH_NONE, 0, rawEval);

      if (PARAM(QSelective) && abs(bestValue) < VALUE_KNOWN_WIN && abs(beta) < VALUE_KNOWN_WIN)
        return beta + (bestValue - beta) * PARAM(FailHighWeight) / 100;
      return bestValue;
    }

    if (PvNode && bestValue > alpha)
      alpha = bestValue;

    futilityBase = (PARAM(QSelective) ? ss->staticEval : bestValue) + PARAM(QMargin);
  }

  ss->history = &(*pos->counterMoveHistory)[0][0][0][0];

  // Initialize move picker data for the current position, and prepare
  // to search the moves. Because the depth is <= 0 here, only captures,
  // promotions and checks (only if depth >= DEPTH_QS_CHECKS) will
  // be generated.
  if (!InCheck && ttMove && !is_capture_or_promotion(pos,ttMove))
    ttMove = 0;
  mp_init_q(pos, ttMove, depth, to_sq((ss-1)->currentMove));

  // Loop through the moves until no moves remain or a beta cutoff occurs
  while ((move = next_move(pos, 0))) {
    assert(move_is_ok(move));

    if (PARAM(QSelective) && !is_legal(pos, move))
      continue;
    givesCheck = gives_check(pos, ss, move);

    moveCount++;

    // Futility pruning and moveCount pruning
    if (    bestValue > VALUE_TB_LOSS_IN_MAX_PLY
        && !givesCheck
        && (!PARAM(QSelective) || to_sq(move) != to_sq((ss-1)->currentMove))
        &&  futilityBase > -VALUE_KNOWN_WIN
        && type_of_m(move) != PROMOTION)
    {
      if (moveCount > 2)
        continue;

      futilityValue = futilityBase + PieceValue[EG][victim_type(pos, move)];

      if (futilityValue <= alpha) {
        bestValue = max(bestValue, futilityValue);
        continue;
      }

      if (PARAM(QSelective) ? !see_test(pos, move, alpha - futilityBase)
                            : (futilityBase <= alpha && !see_test(pos, move, 1))) {
        bestValue = max(bestValue, min(alpha, futilityBase));
        continue;
      }
    }

    // Do not search moves with negative SEE values
    if (    bestValue > VALUE_TB_LOSS_IN_MAX_PLY
        && !(InCheck && PvNode) && type_of_m(move) != PROMOTION
        && !(givesCheck && forcing_check(pos, move))
        && !see_test(pos, move, PARAM(QSelective) ? -PARAM(QSeeMargin) : 0))
      continue;

    // Speculative prefetch as early as possible
    prefetch(tt_first_entry(key_after(pos, move)));

    // Check for legality just before making the move
    if (!PARAM(QSelective) && !is_legal(pos, move)) {
      moveCount--;
      continue;
    }

    ss->currentMove = move;
    bool captureOrPromotion = is_capture_or_promotion(pos, move);
    ss->history = &(*pos->counterMoveHistory)[InCheck]
                                           [captureOrPromotion]
                                           [moved_piece(move)]
                                           [to_sq(move)];

    if (  !captureOrPromotion && !checks && !givesCheck && !(InCheck && PvNode)
        && bestValue > VALUE_TB_LOSS_IN_MAX_PLY
        && (*(ss-1)->history)[moved_piece(move)][to_sq(move)] < CounterMovePruneThreshold
        && (*(ss-2)->history)[moved_piece(move)][to_sq(move)] < CounterMovePruneThreshold)
      continue;

    // Make and search the move
    do_move(pos, move, givesCheck);
    value = PvNode ? givesCheck
                     ? -qsearch_PV_true(pos, ss+1, -beta, -alpha, depth - 1)
                     : -qsearch_PV_false(pos, ss+1, -beta, -alpha, depth - 1)
                   : givesCheck
                     ? -qsearch_NonPV_true(pos, ss+1, -beta, depth - 1)
                     : -qsearch_NonPV_false(pos, ss+1, -beta, depth - 1);
    undo_move(pos, move);
    if (load_rlx(Threads.stop)) return 0;

    assert(value > -VALUE_INFINITE && value < VALUE_INFINITE);

    // Check for a new best move
    if (value > bestValue) {
      bestValue = value;

      if (value > alpha) {
        bestMove = move;

        if (PvNode) // Update pv even in fail-high case
          update_pv(ss->pv, move, (ss+1)->pv);

        if (PvNode && value < beta) // Update alpha here!
          alpha = value;
        else
          break; // Fail high
      }
    }
  }

  // All legal moves have been searched. A special case: If we're in check
  // and no legal moves were found, it is checkmate.
  if (InCheck && bestValue == -VALUE_INFINITE)
    return mated_in(ss->ply); // Plies to mate from the root

  tte_save(tte, posKey, value_to_tt(bestValue, ss->ply), pvHit,
      bestValue >= beta ? BOUND_LOWER :
      PvNode && bestValue > oldAlpha  ? BOUND_EXACT : BOUND_UPPER,
      ttDepth, bestMove, rawEval);

  assert(bestValue > -VALUE_INFINITE && bestValue < VALUE_INFINITE);

  return bestValue;
}

static NOINLINE Value qsearch_PV_true(Position *pos, Stack *ss, Value alpha,
    Value beta, Depth depth)
{
  return qsearch_node(pos, ss, alpha, beta, depth, PV, true);
}

static NOINLINE Value qsearch_PV_false(Position *pos, Stack *ss, Value alpha,
    Value beta, Depth depth)
{
  return qsearch_node(pos, ss, alpha, beta, depth, PV, false);
}

static NOINLINE Value qsearch_NonPV_true(Position *pos, Stack *ss, Value alpha,
    Depth depth)
{
  return qsearch_node(pos, ss, alpha, alpha+1, depth, NonPV, true);
}

static NOINLINE Value qsearch_NonPV_false(Position *pos, Stack *ss, Value alpha,
    Depth depth)
{
  return qsearch_node(pos, ss, alpha, alpha+1, depth, NonPV, false);
}

#define rm_lt(m1,m2) ((m1).tbRank != (m2).tbRank ? (m1).tbRank < (m2).tbRank : (m1).score != (m2).score ? (m1).score < (m2).score : (m1).previousScore < (m2).previousScore)

// stable_sort() sorts RootMoves from highest-scoring move to lowest-scoring
// move while preserving order of equal elements.
static void stable_sort(RootMove *rm, int num)
{
  int i, j;

  for (i = 1; i < num; i++)
    if (rm_lt(rm[i - 1], rm[i])) {
      RootMove tmp = rm[i];
      rm[i] = rm[i - 1];
      for (j = i - 1; j > 0 && rm_lt(rm[j - 1], tmp); j--)
        rm[j] = rm[j - 1];
      rm[j] = tmp;
    }
}

// value_to_tt() adjusts a mate score from "plies to mate from the root" to
// "plies to mate from the current position". Non-mate scores are unchanged.
// The function is called before storing a value in the transposition table.

static Value value_to_tt(Value v, int ply)
{
  assert(v != VALUE_NONE);

  return  v >= VALUE_TB_WIN_IN_MAX_PLY  ? v + ply
        : v <= VALUE_TB_LOSS_IN_MAX_PLY ? v - ply : v;
}


// value_from_tt() is the inverse of value_to_tt(): It adjusts a mate score
// from the transposition table (which refers to the plies to mate/be mated
// from current position) to "plies to mate/be mated from the root".

static Value value_from_tt(Value v, int ply, int r50c)
{
  if (v == VALUE_NONE)
    return VALUE_NONE;

  if (v >= VALUE_TB_WIN_IN_MAX_PLY) {
    if (v >= VALUE_MATE_IN_MAX_PLY && VALUE_MATE - v > 100 - r50c)
      return VALUE_MATE_IN_MAX_PLY - 1;
    return v - ply;
  }

  if (v <= VALUE_TB_LOSS_IN_MAX_PLY) {
    if (v <= VALUE_MATED_IN_MAX_PLY && VALUE_MATE + v > 100 - r50c)
      return VALUE_MATED_IN_MAX_PLY + 1;
    return v + ply;
  }

  return v;
}


// update_pv() adds current move and appends child pv[]

static void update_pv(Move *pv, Move move, Move *childPv)
{
  for (*pv++ = move; childPv && *childPv; )
    *pv++ = *childPv++;
  *pv = 0;
}


// update_cm_stats() updates countermove and follow-up move history.

static void update_cm_stats(Stack *ss, Piece pc, Square s, int bonus)
{
  if (move_is_ok((ss-1)->currentMove))
    cms_update(*(ss-1)->history, pc, s, bonus);

  if (move_is_ok((ss-2)->currentMove))
    cms_update(*(ss-2)->history, pc, s, bonus);

  if (ss->checkersBB)
    return;

  if (move_is_ok((ss-4)->currentMove))
    cms_update(*(ss-4)->history, pc, s, bonus);

  if (move_is_ok((ss-6)->currentMove))
    cms_update(*(ss-6)->history, pc, s, bonus);
}

// update_capture_stats() updates move sorting heuristics when a new capture
// best move is found

static void update_capture_stats(const Position *pos, Move move, Move *captures,
    int captureCnt, int bonus)
{
  Piece moved_piece = moved_piece(move);
  int captured = victim_type(pos, move);

  if (is_capture_or_promotion(pos, move))
    cpth_update(*pos->captureHistory, moved_piece, to_sq(move), captured, bonus);

  // Decrease all the other played capture moves
  for (int i = 0; i < captureCnt; i++) {
    moved_piece = moved_piece(captures[i]);
    captured = victim_type(pos, captures[i]);
    cpth_update(*pos->captureHistory, moved_piece, to_sq(captures[i]), captured, -bonus);
  }
}

// update_quiet_stats() updates killers, history, countermove and countermove
// plus follow-up move history when a new quiet best move is found.

static void update_quiet_stats(const Position *pos, Stack *ss, Move move,
    int bonus, Depth depth)
{
  if (ss->killers[0] != move) {
    ss->killers[1] = ss->killers[0];
    ss->killers[0] = move;
  }

  Color c = stm();
  history_update(*pos->mainHistory, c, move, bonus);
  update_cm_stats(ss, moved_piece(move), to_sq(move), bonus);

  if (type_of_p(moved_piece(move)) != PAWN)
    history_update(*pos->mainHistory, c, reverse_move(move), -bonus);

  if (move_is_ok((ss-1)->currentMove)) {
    Square prevSq = to_sq((ss-1)->currentMove);
    (*pos->counterMoves)[piece_on(prevSq)][prevSq] = move;
  }

  if (depth > 11 && ss->ply < MAX_LPH)
    lph_update(*pos->lowPlyHistory, ss->ply, move, stat_bonus(depth - 7));
}




// check_time() is used to print debug info and, more importantly, to detect
// when we are out of available time and thus stop the search.

static void check_time(void)
{
  TimePoint elapsed = time_elapsed();

  // Node budgets also apply to ponder. A separate UCI gate controls
  // when we can publish the move after finishing a bounded search.
  if (Limits.nodes && threads_nodes_searched() >= Limits.nodes) {
    Threads.stop = true;
    return;
  }
  if (Threads.ponder)
    return;
  int reserve = PARAM(TimeReserve) * max(1, Limits.npmsec);
  if ((use_time_management() && elapsed > max((int64_t)0, time_maximum() - reserve))
      || (Limits.movetime && elapsed >= Limits.movetime))
    Threads.stop = true;
}

// uci_print_pv() prints PV information according to the UCI protocol.
// UCI requires that all (if any) unsearched PV lines are sent with a
// previous search score.

static void uci_print_pv(Position *pos, Depth depth, Value alpha, Value beta)
{
  TimePoint elapsed = now() - Time.startTime + 1;
  RootMoves *rm = pos->rootMoves;
  int pvIdx = pos->pvIdx;
  int multiPV = min(option_value(OPT_MULTI_PV), rm->size);
  uint64_t nodes_searched = threads_nodes_searched();
  uint64_t tbhits = threads_tb_hits();
  char buf[16];

  flockfile(stdout);
  for (int i = 0; i < multiPV; i++) {
    bool updated = rm->move[i].score != -VALUE_INFINITE;

    if (depth == 1 && !updated && i > 0)
      continue;

    // A stop during the first root move leaves the last iteration's
    // score in place. Never present it as a newly completed search.
    Depth d = max(1, rm->move[i].scoreDepth);
    Value v = updated ? rm->move[i].score : rm->move[i].previousScore;

    if (v == -VALUE_INFINITE)
      continue;
    sentRootPv = true;

    bool tb = TB_RootInTB && abs(v) < VALUE_MATE_IN_MAX_PLY;
    if (tb)
      v = rm->move[i].tbScore;

    if (rm->move[i].pvSize == 1 && abs(v) >= VALUE_MATE_IN_MAX_PLY)
      rm->move[i].pvSize = kxk_extend(pos, rm->move[i].pv, v);

    // An incomplete mate PV may be caused by cutoffs in qsearch() and
    // by TB cutoffs. We try to complete the mate PV if we may be in the
    // latter case.
    if (   abs(v) > VALUE_MATE - MAX_MATE_PLY
        && rm->move[i].pvSize < VALUE_MATE - abs(v)
        && TB_MaxCardinalityDTM > 0)
      TB_expand_mate(pos, &rm->move[i]);

    printf("info depth %d seldepth %d multipv %d score %s",
           d, rm->move[i].selDepth + 1, i + 1,
           uci_value(buf, v));

    if (!tb && i == pvIdx && updated && rm->move[i].scoreDepth == depth)
      printf("%s", v >= beta ? " lowerbound" : v <= alpha ? " upperbound" : "");

    if (option_value(OPT_SHOW_WDL)) print_wdl(pos,v);

    printf(" nodes %"PRIu64" nps %"PRIu64, nodes_searched,
                              nodes_searched * 1000 / elapsed);

    if (elapsed > 1000)
      printf(" hashfull %d", tt_hashfull());

    printf(" tbhits %"PRIu64" time %"PRIi64" pv", tbhits, elapsed);

    for (int idx = 0; idx < rm->move[i].pvSize; idx++)
      printf(" %s", uci_move(buf, rm->move[i].pv[idx], is_chess960()));
    printf("\n");
  }
  fflush(stdout);
  funlockfile(stdout);
}


// extract_ponder_from_tt() is called in case we have no ponder move
// before exiting the search, for instance, in case we stop the search
// during a fail high at root. We try hard to have a ponder move to
// return to the GUI, otherwise in case of 'ponder on' we have nothing
// to think on.

static int extract_ponder_from_tt(RootMove *rm, Position *pos)
{
  bool ttHit;

  assert(rm->pvSize == 1);

  if (!rm->pv[0])
    return 0;

  do_move(pos, rm->pv[0], gives_check(pos, pos->st, rm->pv[0]));
  TTEntry snapshot = tt_probe(key(), &ttHit), *tte = &snapshot;

  if (ttHit) {
    Move m = tte_move(tte); // Local copy to be SMP safe
    ExtMove list[MAX_MOVES];
    ExtMove *last = generate_legal(pos, list);
    for (ExtMove *p = list; p < last; p++)
      if (p->move == m) {
        rm->pv[rm->pvSize++] = m;
        break;
      }
  }

  undo_move(pos, rm->pv[0]);
  return rm->pvSize > 1;
}

static void TB_rank_root_moves(Position *pos, RootMoves *rm)
{
  TB_RootInTB = false;
  TB_UseRule50 = option_value(OPT_SYZ_50_MOVE);
  TB_ProbeDepth = option_value(OPT_SYZ_PROBE_DEPTH);
  TB_Cardinality = option_value(OPT_SYZ_PROBE_LIMIT);
  bool dtz_available = true, dtm_available = false;

  if (TB_Cardinality > TB_MaxCardinality) {
    TB_Cardinality = TB_MaxCardinality;
    TB_ProbeDepth = 0;
  }

  TB_CardinalityDTM =  option_value(OPT_SYZ_USE_DTM)
                     ? min(TB_Cardinality, TB_MaxCardinalityDTM)
                     : 0;

  if (TB_Cardinality >= popcount(pieces()) && !can_castle_any()) {
    // Try to rank moves using DTZ tables.
    TB_RootInTB = TB_root_probe_dtz(pos, rm);

    if (!TB_RootInTB) {
      // DTZ tables are missing.
      dtz_available = false;

      // Try to rank moves using WDL tables as fallback.
      TB_RootInTB = TB_root_probe_wdl(pos, rm);
    }

    // If ranking was successful, try to obtain mate values from DTM tables.
    if (TB_RootInTB && TB_CardinalityDTM >= popcount(pieces()))
      dtm_available = TB_root_probe_dtm(pos, rm);
  }

  if (TB_RootInTB) { // Ranking was successful.
    // Sort moves according to TB rank.
    stable_sort(rm->move, rm->size);

    // Probe during search only if DTM and DTZ are not available and winning.
    if (dtm_available || dtz_available || rm->move[0].tbRank <= 0)
      TB_Cardinality = 0;
  }
  else // Ranking was not successful.
    for (int i = 0; i < rm->size; i++)
      rm->move[i].tbRank = 0;
}


// start_thinking() wakes up the main thread to start a new search,
// then returns immediately.

void start_thinking(Position *root, bool ponderMode)
{
  if (Threads.searching)
    thread_wait_until_sleeping(threads_main());

  Threads.stopOnPonderhit = false;
  Threads.stop = false;
  Threads.increaseDepth = true;
  Time.ponderNodes = 0;
  Threads.ponder = ponderMode;

  // Generate all legal moves.
  ExtMove list[MAX_MOVES];
  ExtMove *end = generate_legal(root, list);

  // Implement searchmoves option.
  if (Limits.numSearchmoves) {
    ExtMove *p = list;
    for (ExtMove *m = p; m < end; m++)
      for (int i = 0; i < Limits.numSearchmoves; i++)
        if (m->move == Limits.searchmoves[i]) {
          (p++)->move = m->move;
          break;
        }
    end = p;
  }

  RootMoves *moves = Threads.pos[0]->rootMoves;
  moves->size = end - list;
  for (int i = 0; i < moves->size; i++) {
    moves->move[i].pv[0] = list[i].move;
    moves->move[i].score = moves->move[i].previousScore = -VALUE_INFINITE;
    moves->move[i].tbScore = VALUE_ZERO;
  }

  // Rank root moves if root position is a TB position.
  if (moves->size) TB_rank_root_moves(root, moves);
  else TB_RootInTB = false;

  for (int idx = 0; idx < Threads.numThreads; idx++) {
    Position *pos = Threads.pos[idx];
    pos->selDepth = 0;
    pos->callsCnt = 1;
    pos->pvIdx = 0;
    pos->completedDepth = 0;
    pos->nmpMinPly = 0;
    pos->rootDepth = 0;
    pos->nodes = pos->tbHits = 0;
    RootMoves *rm = pos->rootMoves;
    rm->size = end - list;
    for (int i = 0; i < rm->size; i++) {
      rm->move[i].pvSize = 1;
      rm->move[i].effort = 0;
      rm->move[i].averageScore = VALUE_NONE;
      rm->move[i].pv[0] = moves->move[i].pv[0];
      rm->move[i].score = -VALUE_INFINITE;
      rm->move[i].previousScore = -VALUE_INFINITE;
      rm->move[i].scoreDepth = rm->move[i].selDepth = 0;
      rm->move[i].tbRank = moves->move[i].tbRank;
      rm->move[i].tbScore = moves->move[i].tbScore;
    }
    memcpy(pos, root, offsetof(Position, moveList));
    // Copy enough of the root State buffer.
    int n = max(7, root->st->pliesFromNull);
    for (int i = 0; i <= n; i++)
      memcpy(&pos->stack[i], &root->st[i - n], StateSize);
    pos->st = pos->stack + n;
    (pos->st-1)->endMoves = pos->moveList;
    pos_set_check_info(pos);
  }

  if (TB_RootInTB)
    Threads.pos[0]->tbHits = end - list;

  Threads.searching = true;
  thread_wake_up(threads_main(), THREAD_SEARCH);
}
