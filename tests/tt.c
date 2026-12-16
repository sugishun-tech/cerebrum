// SPDX-License-Identifier: GPL-3.0-or-later
// Run from the repository root (no network weights required).
// cc -std=c17 -O3 -D_GNU_SOURCE -DIS_64BIT -DUSE_SSE2 -DNNUE -pthread -Isrc -ffunction-sections -Wl,--gc-sections tests/tt.c src/tt.c -o /tmp/test-tt
// /tmp/test-tt
#ifdef NDEBUG
#error "Run this test with assertions enabled"
#endif
#include <assert.h>
#include <stdalign.h>
#include "tt.h"

ThreadPool Threads;
Parameters tuning;
alignas(64) static Cluster clusters[1];
static atomic_int hits;

enum { Workers = 4, Iterations = 750000 };

static void *hammer(void *arg)
{
  int id = (intptr_t)arg;
  for (int i = 0; i < Iterations; i++) {
    // Eight distinct signatures fighting for three slots. Every field
    // encodes its writer and key, so torn reads cause an assertion.
    int key = 1 + (i % 8);
    int code = key * 10 + id;
    bool found;
    TTEntry a = tt_probe(key, &found);
    tte_save(&a, key, code + 800, false, BOUND_EXACT, 1 + code, code, -code);
    if (found) {
      int x = tte_move(&a);
      assert(key == x / 10 && x + 800 == tte_value(&a));
      assert(-x == tte_eval(&a) && x + 1 == tte_depth(&a));
      assert(tte_bound(&a) == BOUND_EXACT);
      atomic_fetch_add_explicit(&hits, 1, memory_order_relaxed);
    }
  }
  return NULL;
}

int main(void)
{
  TT.table = clusters;
  TT.clusterCount = 1;
  Threads.numThreads = 1;

  // A zero signature is distinct from an empty slot. A recursive save
  // must not alter the parent's snapshot or discard its move on m=0.
  bool found;
  TTEntry empty = tt_probe(0, &found);
  assert(!found);
  tte_save(&empty, 0, 101, true, BOUND_EXACT, 5, 23, 65);
  TTEntry parent = tt_probe(0, &found);
  assert(found && tte_is_pv(&parent));
  tte_save(&parent, 0, 102, false, BOUND_EXACT, 6, 0, 45);
  TTEntry child = tt_probe(0, &found);
  assert(found && tte_move(&child) == 23 && tte_depth(&child) == 6);
  assert(tte_value(&child) == 102 && !tte_is_pv(&child));
  assert(tte_value(&parent) == 101 && tte_eval(&parent) == 65);
  assert(tte_depth(&parent) == 5 && tte_is_pv(&parent));

  Threads.numThreads = Workers;
  pthread_t workers[Workers];
  for (int i = 0; i < Workers; i++)
    assert(pthread_create(&workers[i], NULL, hammer, (void *)(intptr_t)i) == 0);
  for (int i = 0; i < Workers; i++)
    assert(pthread_join(workers[i], NULL) == 0);
  assert(hits > 0);
  printf("PASS TT %d probes and save attempts, %d snapshots checked\n",
         Workers * Iterations, (int)hits);
}
