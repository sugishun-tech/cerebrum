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

#include <inttypes.h>
#include <stdio.h>
#include <string.h>   // For memset
#ifndef _WIN32
#include <sys/mman.h>
#endif

#include "bitboard.h"
#include "numa.h"
#include "settings.h"
#include "thread.h"
#include "tt.h"
#include "types.h"
#include "uci.h"

TranspositionTable TT; // Our global transposition table

// tt_free() frees the allocated transposition table memory.

void tt_free(void)
{
  if (TT.table)
    free_memory(&TT.alloc);
  TT.table = NULL;
}


// tt_allocate() allocates the transposition table, measured in megabytes.

void tt_allocate(size_t mbSize)
{
  TT.clusterCount = mbSize * 1024 * 1024 / sizeof(Cluster);
  size_t size = TT.clusterCount * sizeof(Cluster);

  TT.table = NULL;
  if (settings.largePages) {
    TT.table = allocate_memory(size, true, &TT.alloc);
#if !defined(__linux__)
    if (!TT.table)
      printf("info string Unable to allocate large pages for the "
             "transposition table.\n");
    else
      printf("info string Transposition table allocated using large pages.\n");
    fflush(stdout);
#endif
  }
  if (!TT.table)
    TT.table = allocate_memory(size, false, &TT.alloc);
#ifndef _WIN32
  if (TT.table == MAP_FAILED) TT.table = NULL; // unaligned mmap fallback
#endif
  if (!TT.table)
    goto failed;

  // Clear the TT table to page in the memory immediately. This avoids
  // an initial slow down during the first second or minutes of the search.
  tt_clear();
  return;

failed:
  fprintf(stderr, "Failed to allocate %"PRIu64"MB for "
                  "transposition table.\n", (uint64_t)mbSize);
  exit(EXIT_FAILURE);
}


// tt_clear() initialises the entire transposition table to zero.

void tt_clear(void)
{
  // We let search threads clear the table in parallel. In NUMA mode,
  // this has the beneficial effect of spreading the TT over all nodes.

  if (TT.table) {
    for (int idx = 0; idx < Threads.numThreads; idx++)
      thread_wake_up(Threads.pos[idx], THREAD_TT_CLEAR);
    for (int idx = 0; idx < Threads.numThreads; idx++)
      thread_wait_until_sleeping(Threads.pos[idx]);
  }
}

void tt_clear_worker(int idx)
{
  // Find out which part of the TT this thread should clear.
  // To each thread we assign a number of 2MB blocks.

  size_t total = TT.clusterCount * sizeof(Cluster);
  size_t slice = (total + Threads.numThreads - 1) / Threads.numThreads;
  size_t blocks = (slice + (2 * 1024 * 1024) - 1) / (2 * 1024 * 1024);
  size_t begin = idx * blocks * (2 * 1024 * 1024);
  size_t end = begin + blocks * (2 * 1024 * 1024);
  begin = min(begin, total);
  end = min(end, total);

  // Now clear that part
  memset((uint8_t *)TT.table + begin, 0, end - begin);
}


// The payload is always one atomic load. For shared tables a sequence
// counter also protects the signature/payload pair. A racing write is a
// miss. No lock or retry is needed on reads.
TTEntry tt_probe(Key key, bool *found)
{
  Cluster *c = tt_first_entry(key);
  const bool shared = Threads.numThreads > 1;
  uint16_t seq = shared ? atomic_load_explicit(&c->sequence, memory_order_acquire) : 0;
  TTData data[ClusterSize];
  *found = false;
  for (int i = 0; i < ClusterSize; i++) {
    data[i].bits = atomic_load_explicit(&c->data[i], memory_order_acquire);
    if (!data[i].depth8)
      return (TTEntry){ .slot = &c->data[i] };
    if (atomic_load_explicit(&c->key16[i], memory_order_acquire) == (uint16_t)key) {
      if ((seq & 1) || (shared && seq != atomic_load_explicit(&c->sequence, memory_order_relaxed)))
        return (TTEntry){ .slot = &c->data[i] };
      *found = true;
      return (TTEntry){ &c->data[i], data[i] };
    }
  }

  int lowest = INT_MAX, replace = 0;
  for (int i = 0; i < ClusterSize; i++) {
    int age = (uint8_t)(TT.generation8 - (data[i].genBound8 & 0xf8)) >> 3;
    int priority = data[i].depth8 - age * PARAM(TTAge);
    if (priority < lowest) {
      lowest = priority;
      replace = i;
    }
  }
  return (TTEntry){ .slot = &c->data[replace] };
}

// Returns an approximation of the hashtable occupation during a search. The
// hash is x permill full, as per UCI protocol.

int tt_hashfull(void)
{
  int cnt = 0;
  for (int i = 0; i < 1000 / ClusterSize; i++) {
    for (int j = 0; j < ClusterSize; j++) {
      TTData data = { .bits = atomic_load_explicit(&TT.table[i].data[j], memory_order_relaxed) };
      cnt += data.depth8 && (data.genBound8 & 0xf8) == TT.generation8;
    }
  }
  return cnt * 1000 / (ClusterSize * (1000 / ClusterSize));
}
