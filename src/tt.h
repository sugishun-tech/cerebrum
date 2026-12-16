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

#ifndef TT_H
#define TT_H

#include "misc.h"
#include "params.h"
#include "thread.h"
#include <stdatomic.h>
#include "types.h"

// Each 32-byte cluster holds three 16-bit signatures and three 64-bit
// payloads.  Keeping a probe's payload on the caller's stack matters even
// with one thread: a recursive search can replace the slot before re-use.
enum { CacheLineSize = 64, ClusterSize = 3 };

typedef union {
  uint64_t bits;
  struct {
    uint8_t depth8, genBound8;
    uint16_t move16;
    int16_t value16, eval16;
  };
} TTData;

typedef struct {
  _Atomic uint64_t data[ClusterSize];
  _Atomic uint16_t key16[ClusterSize];
  _Atomic uint16_t sequence;
} Cluster;

typedef struct {
  _Atomic uint64_t *slot;
  TTData data;
} TTEntry;

_Static_assert(sizeof(TTData) == 8, "TT payload layout");
_Static_assert(sizeof(Cluster)==32,"TT cluster layout");

struct TranspositionTable {
  size_t clusterCount;
  Cluster *table;
  alloc_t alloc;
  uint8_t generation8;
};

typedef struct TranspositionTable TranspositionTable;

extern TranspositionTable TT;

INLINE void tte_save(TTEntry *tte, Key k, Value v, bool pv, int b, Depth d,
    Move m, Value ev)
{
  // The table is page aligned. A slot is one of the first three words.
  _Atomic uint64_t *slot = tte->slot;
  Cluster *cluster = (Cluster *)((uintptr_t)slot & ~(uintptr_t)(sizeof(Cluster)-1));
  unsigned i = slot - cluster->data;
  uint16_t seq = 0;
  bool shared = Threads.numThreads > 1;
  if (shared) {
    seq = atomic_load_explicit(&cluster->sequence, memory_order_relaxed);
    // Never wait for a racing writer. A missed save only costs a cache hit.
    if ((seq & 1) || !atomic_compare_exchange_strong_explicit(
          &cluster->sequence, &seq, (uint16_t)(seq + 1),
          memory_order_acquire, memory_order_relaxed))
      return;
  }

  // Recheck the slot before writing. It may no longer hold our position.
  TTData data = { .bits = atomic_load_explicit(slot, memory_order_relaxed) };
  bool replace = !data.depth8 ||
      (uint16_t)k != atomic_load_explicit(&cluster->key16[i], memory_order_relaxed);
  if (m || replace)
    data.move16 = (uint16_t)m;

  if (replace || b == BOUND_EXACT
      || d - DEPTH_OFFSET + (pv ? PARAM(TTPV) : 0) > data.depth8 - PARAM(TTDepthBonus)
      || (PARAM(TTFresh) && (data.genBound8 & 0xf8) != TT.generation8))
  {
    assert(d > DEPTH_OFFSET && d < 256 + DEPTH_OFFSET);
    data.depth8 = d - DEPTH_OFFSET;
    data.genBound8 = TT.generation8 | (pv << 2) | b;
    data.value16 = v;
    data.eval16 = ev;
    if (replace)
      atomic_store_explicit(&cluster->key16[i], (uint16_t)k, memory_order_release);
  }

  atomic_store_explicit(slot, data.bits, memory_order_release);
  if (shared)
    atomic_store_explicit(&cluster->sequence, (uint16_t)(seq + 2), memory_order_release);
}

INLINE Move tte_move(TTEntry *tte)
{
  return tte->data.move16;
}

INLINE Value tte_value(TTEntry *tte)
{
  return tte->data.value16;
}

INLINE Value tte_eval(TTEntry *tte)
{
  return tte->data.eval16;
}

INLINE Depth tte_depth(TTEntry *tte)
{
  return tte->data.depth8 + DEPTH_OFFSET;
}

INLINE bool tte_is_pv(TTEntry *tte)
{
  return tte->data.genBound8 & 0x4;
}

INLINE int tte_bound(TTEntry *tte)
{
  return tte->data.genBound8 & 0x3;
}

void tt_free(void);

INLINE void tt_new_search(void)
{
  TT.generation8 += 8; // Lower 3 bits are used by PvNode and Bound
}

INLINE Cluster *tt_first_entry(Key key)
{
  return &TT.table[mul_hi64(key, TT.clusterCount)];
}

TTEntry tt_probe(Key key, bool *found);
int tt_hashfull(void);
void tt_allocate(size_t mbSize);
void tt_clear(void);
void tt_clear_worker(int idx);

#endif
