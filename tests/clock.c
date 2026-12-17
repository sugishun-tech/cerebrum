// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the time planner without actually searching billions of nodes.
#include <assert.h>
#include <stdio.h>
#include "params.h"
#include "timeman.h"
#include "uci.h"

Parameters tuning = {
#define P(k,d,l,h,r,g,t) .k = d,
#include "params.def"
#undef P
};
LimitsType Limits;
ThreadPool Threads = { .numThreads = 1 };
static int nodesPerMs, slowMover = 100;

int option_value(int index)
{
    switch (index) {
    case OPT_NODES_TIME: return nodesPerMs;
    case OPT_MOVE_OVERHEAD: return 10;
    case OPT_SLOW_MOVER: return slowMover;
    case OPT_PONDER: return 0;
    default: assert(false); return 0;
    }
}

static void plan(Color us, int ms, int inc, int scale)
{
    Limits = (LimitsType){ .movestogo = 1 };
    Limits.time[us] = ms;
    Limits.inc[us] = inc;
    nodesPerMs = scale;
    reset_node_clocks();
    time_init(us, 40);
    int64_t unit = scale ? scale : 1;
    assert(Limits.time[us] == (int64_t)ms * unit);
    assert(Limits.inc[us] == (int64_t)inc * unit);
    if (scale) assert(Time.availableNodes[us] == Limits.time[us]);
    assert(Time.availableNodes[!us] == -1);
    assert(Time.optimumTime > 0);
    assert(Time.maximumTime == (int64_t)ms * unit * 80 / 100 - 10 * unit);
    assert(!Limits.nodes); // A narrowing conversion can look like a tiny budget.
}

int main(void)
{
    plan(WHITE, 600000, 5000, 10000);
    plan(BLACK, 1800000, 30000, 1000);
    plan(WHITE, INT_MAX, INT_MAX, 0);
    plan(BLACK, INT_MAX, INT_MAX, 10000);

    slowMover = 1000;
    tuning.TimeScale = 200;
    tuning.TimeHorizon = 90;
    Limits = (LimitsType){ .time = { INT_MAX }, .inc = { INT_MAX }, .movestogo = 90 };
    Time.availableNodes[WHITE] = INT64_MAX;
    time_init(WHITE, 65535);
    assert(Time.availableNodes[WHITE] == (int64_t)INT_MAX * nodesPerMs);
    assert(Time.optimumTime > INT_MAX && Time.maximumTime > INT_MAX);
    assert(!Limits.nodes);
    puts("OK long synthetic and real clocks, increments, carry-over and maximum time scaling");
}
