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

#include <float.h>
#include <math.h>

#include "search.h"
#include "params.h"
#include "timeman.h"
#include "uci.h"

struct TimeManagement Time; // Our global time management struct

// tm_init() is called at the beginning of the search and calculates the
// time bounds allowed for the current game ply. We currently support:
// 1) x basetime (+z increment)
// 2) x moves in y seconds (+z increment)

void time_init(Color us, int ply)
{
  int moveOverhead    = option_value(OPT_MOVE_OVERHEAD);
  int slowMover       = option_value(OPT_SLOW_MOVER);
  int npmsec          = option_value(OPT_NODES_TIME);

  // optScale is a percentage of available time to use for the current move.
  // maxScale is a multiplier applied to optimumTime.
  double optScale, maxScale;

  // If we have to play in 'nodes as time' mode, then convert from time
  // to nodes, and use resulting values in time management formulas.
  // WARNING: Given npms (nodes per millisecond) must be much lower then
  // the real engine speed to avoid time losses.
  // A fixed depth or node limit must not start a game clock. A fixed
  // movetime can instead be converted directly into a 64-bit node limit.
  if (npmsec && Limits.movetime) {
    uint64_t budget = (uint64_t)npmsec * Limits.movetime;
    if (!Limits.nodes || budget < Limits.nodes)
      Limits.nodes = budget;
    Limits.movetime = 0;
  }
  if (!Limits.time[us])
    Limits.time[!us] = 0; // no clock for the moving side
  if (npmsec && Limits.time[us]) {
    if (Time.availableNodes[us] < 0) // Once per side at game start
      Time.availableNodes[us] = npmsec * Limits.time[us]; // Time is in msec

    // Convert from millisecs to nodes
    // Bound carry-over after repeated increments by the maximum UCI
    // input in milliseconds, not by the range of a 32-bit node counter.
    Time.availableNodes[us] = min(Time.availableNodes[us], (int64_t)INT_MAX * npmsec);
    Limits.time[us] = max(Time.availableNodes[us], 1);
    Limits.inc[us] *= npmsec;
    Limits.npmsec = npmsec;
  }

  Time.startTime = Limits.startTime;

  // Scale the planning horizon for sub-second clocks. Preserve the
  // GUI's explicit moves-to-go horizon for cyclic time controls.
  const int unit = max(1,npmsec);
  const int ms = (int)max(Limits.time[us] / unit, 1);
  int mtg = Limits.movestogo ? min(Limits.movestogo, PARAM(TimeHorizon)) : PARAM(TimeHorizon);
  if (!Limits.movestogo && ms < PARAM(TimePanic))
    mtg = max(1, mtg * ms / max(1, PARAM(TimePanic)));

  // An overhead estimate larger than the increment should not cancel
  // the entire planning budget for small but nonzero increments.
  const int64_t overhead = (int64_t)moveOverhead * unit;
  const int64_t reserve = Limits.inc[us]
      ? min(overhead,(int64_t)Limits.inc[us] * PARAM(TimeIncrement) / 100)
      : min(overhead,(int64_t)Limits.time[us]/(3*mtg));
  int64_t timeLeft = max((int64_t)1,(int64_t)Limits.time[us] - overhead
                            + ((int64_t)Limits.inc[us]-reserve)*(mtg-1));
  // In the worst case timeLeft is 90 * INT_MAX * 10000. Split the
  // quotient and remainder before multiplying by up to 200000.
  const int64_t scale = slowMover * PARAM(TimeScale);
  timeLeft = max((int64_t)1, (timeLeft / 10000) * scale
                           + (timeLeft % 10000) * scale / 10000);

  if (!Limits.movestogo) {
    double logSec = log10(ms*0.001);
    double slope = min(0.0029869 + 0.00033554 * logSec,0.004905);
    optScale = min(0.012112 + pow(ply+3.22713,0.46866)*slope,
                   0.19404*Limits.time[us]/timeLeft);
    maxScale = min(6.873, max(3.3744+3.0608*logSec,3.1441)+ply/12.352);
  } else {
    optScale = min((0.88+ply/116.4)/mtg,0.88*Limits.time[us]/timeLeft);
    maxScale = 1.3+0.11*mtg;
  }
  Time.optimumTime = max(1.0, optScale*timeLeft);
  Time.maximumTime = max(1.0,min(0.01*PARAM(TimeCap)*Limits.time[us]-overhead,
                                 maxScale*Time.optimumTime));

  if (use_time_management()) {
    // check_time() gives an exhausted real clock one tick. For a
    // synthetic clock the next poll could overshoot the whole budget,
    // so apply a tight node cap, preserving any smaller explicit limit.
    int margin = PARAM(TimeReserve) * unit;
    int64_t remaining = Time.maximumTime - margin;
    if (Limits.npmsec && !Threads.ponder && remaining < PARAM(TimePoll)) {
      uint64_t budget = remaining > 0 ? remaining : min(Time.maximumTime, PARAM(TimePoll));
      if (!Limits.nodes || budget < Limits.nodes)
        Limits.nodes = budget;
    }

    int strength = log(max(1.0, Time.optimumTime * (double)Threads.numThreads / 10)) * 60;
    Time.tempoNNUE = clamp((strength + 264) / 24, 18, 30);
  } else
    Time.tempoNNUE = 28; // default for no time given

  if (option_value(OPT_PONDER))
    Time.optimumTime += Time.optimumTime / 4;
}
