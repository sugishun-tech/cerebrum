// SPDX-License-Identifier: GPL-3.0-or-later
// Single-thread kernel timings, using the same C objects as the engine.
// Some seed positions come from Stockfish sf_19 bench (see src/benchmark.c).
// Copyright (C) 2004-2026 The Stockfish developers and Cerebrum contributors.
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "position.h"
#include "movegen.h"
#include "sfnet.h"
#include "uci.h"
#include "tbprobe.h"
#include "polybook.h"

static char seeds[][128] = {
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 10",
    "r1bq1rk1/ppp1nppp/4n3/3p3Q/3P4/1BP1B3/PP1N2PP/R4RK1 w - - 1 16",
    "4r1k1/r1q2ppp/ppp2n2/4P3/5Rb1/1N1BQ3/PPP3PP/R5K1 w - - 1 17",
    "4k2r/1pb2ppp/1p2p3/1R1p4/3P4/2r1PN2/P4PPP/1R4K1 b - - 3 22",
    "3q2k1/pb3p1p/4pbp1/2r5/PpN2N2/1P2P2P/5PP1/Q2R2K1 b - - 4 26",
    "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 11",
    "8/6pk/1p6/8/PP3p1p/5P2/4KP1q/3Q4 w - - 0 1",
    "8/8/8/3pP3/8/8/8/4K2k w - d6 0 30",
    "4k3/P7/8/8/8/8/7p/4K3 w - - 0 41",
    "5k2/7R/4P2p/5K2/p1r2P1p/8/8/8 b - - 0 1",
    "r3k2r/8/8/8/8/8/4r3/R3K2R w KQkq - 0 1"
};
enum { COUNT = sizeof seeds / sizeof *seeds };
typedef struct { Position board; Stack state[2]; } Snapshot;
static Snapshot roots[COUNT], children[COUNT * MAX_MOVES];
static ExtMove legal[COUNT][MAX_MOVES];
static bool gives[COUNT][MAX_MOVES];
static int widths[COUNT], nchildren, nmoves;

static uint64_t nano(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) abort();
    return (uint64_t)t.tv_sec * 1000000000u + t.tv_nsec;
}

static void prepare(void) {
    for (int i = 0; i < COUNT; ++i) {
        Position *pos = &roots[i].board;
        pos->st = roots[i].state;
        pos_set(pos, seeds[i], false);
        widths[i] = (int)(generate_legal(pos, legal[i]) - legal[i]);
        nmoves += widths[i];
        for (int j = 0; j < widths[i]; ++j) {
            Move m = legal[i][j].move;
            gives[i][j] = gives_check(pos, pos->st, m);
            do_move(pos, m, gives[i][j]);
            if (!checkers()) {
                Snapshot *s = &children[nchildren++];
                s->board = *pos;
                s->state[0] = *pos->st;
                s->board.st = s->state;
            }
            undo_move(pos, m);
        }
    }
}

static uint64_t gen(int reps) {
    uint64_t sum = 0;
    ExtMove list[MAX_MOVES];
    for (int n = 0; n < reps; ++n)
        for (int i = 0; i < COUNT; ++i) {
            ExtMove *end = generate_legal(&roots[i].board, list);
            sum += (uint64_t)(end - list);
            if (end != list) sum += (end-1)->move;
        }
    return sum;
}

static uint64_t play(int reps) {
    uint64_t sum = 0;
    for (int n = 0; n < reps; ++n)
        for (int i = 0; i < COUNT; ++i) {
            Position *pos = &roots[i].board;
            for (int j = 0; j < widths[i]; ++j) {
                Move m = legal[i][j].move;
                do_move(pos, m, gives[i][j]);
                sum += pos->st->key;
                undo_move(pos, m);
            }
        }
    return sum;
}

static uint64_t evaluate_children(int reps) {
    uint64_t sum = 0;
    for (int n = 0; n < reps; ++n)
        for (int i = 0; i < nchildren; ++i)
            sum += (uint64_t)(sfnet_eval(&children[i].board) + VALUE_MATE);
    return sum;
}

static void measure(const char *name, uint64_t (*kernel)(int), int batch, int reps, int runs) {
    uint64_t check = kernel(1);
    uint64_t ops = (uint64_t)batch * reps;
    for (int i = 1; i <= runs; ++i) {
        uint64_t start = nano();
        uint64_t checksum = kernel(reps);
        uint64_t elapsed = nano() - start;
        if (!elapsed || checksum != check * (uint64_t)reps) {
            fprintf(stderr, "Invalid timing or non-repeatable result in %s\n", name);
            exit(EXIT_FAILURE);
        }
        printf("%s,%d,%d,%" PRIu64 ",%" PRIu64 ",%.3f,%.1f,%" PRIu64 "\n",
               name, i, batch, ops, elapsed, (double)elapsed/ops, ops*1e9/elapsed, checksum);
    }
}

int main(int argc, char **argv) {
    char *end = NULL;
    long runs = argc == 2 ? strtol(argv[1], &end, 10) : 5;
    if (argc > 2 || (end && *end) || runs < 1 || runs > 1000) {
        fprintf(stderr, "Usage: %s [runs: 1..1000]\n", argv[0]);
        return 2;
    }
    psqt_init(); bitboards_init(); zob_init();
    options_init(); nnue_init();
    if (!sfnet_loaded()) return 1;
    prepare();
    if (nmoves != 326 || nchildren != 311) {
        fprintf(stderr, "Unexpected move totals %d and %d\n", nmoves, nchildren);
        return EXIT_FAILURE;
    }
    puts("kernel,run,batch_size,operations,elapsed_ns,ns_per_operation,operations_per_second,checksum");
    measure("generate_legal", gen, COUNT, 30000, runs);
    measure("make_undo_pair", play, nmoves, 3000, runs);
    measure("sfnet_eval", evaluate_children, nchildren, 60, runs);
    nnue_free(); options_free(); TB_free(); pb_free();
    return 0;
}
