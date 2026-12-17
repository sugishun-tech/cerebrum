// SPDX-License-Identifier: GPL-3.0-or-later
// Compile from the repository root, without the network or search objects:
// cc -std=c17 -O3 -D_GNU_SOURCE -DIS_64BIT -DUSE_SSE2 -DNNUE -pthread -Isrc -ffunction-sections -Wl,--gc-sections tests/move_validity.c src/position.c src/bitboard.c src/movegen.c src/psqt.c src/misc.c -o /tmp/move_validity
// python3 tests/board.py --corpus | /tmp/move_validity
//
// The input must be valid FEN (prefer Shredder-FEN for Chess960).
// The normal UCI FEN checks are deliberately not part of this test.
#include <stdio.h>
#include <string.h>
#include "position.h"
#include "movegen.h"

static Position board;
static Stack stack[2];
static ExtMove moves[MAX_MOVES];
static uint8_t legal[65536];

int main(void)
{
  char fen[256];
  size_t positions = 0, counts = 0;
  ExtMove scratch[MAX_MOVES], reference[MAX_MOVES];
  Position *pos = &board;
  psqt_init();
  bitboards_init();
  zob_init();
  pos->st = stack;

  while (fgets(fen, sizeof fen, stdin)) {
    pos_set(pos, fen, true);
    const ExtMove *end = generate_legal(pos, moves);
    if (count_legal(pos, scratch) != end - moves) {
      fprintf(stderr, "Wrong root count: %s", fen);
      return 1;
    }
    ++counts;
    memset(legal, 0, sizeof legal);
    for (ExtMove *p = moves; p != end; ++p)
      legal[p->move] = 1;

    // Move picker filters first, search then checks pins and king safety.
    for (Move m = 0; m <= UINT16_MAX; ++m) {
      bool accepted = is_pseudo_legal(pos, m) && is_legal(pos, m);
      if (accepted != legal[m]) {
        fprintf(stderr, "Mismatch: %s move %04x accepted %d legal %d\n",
                fen, m, accepted, legal[m]);
        return 1;
      }
    }
    for (ExtMove *p = moves; p != end; ++p) {
      Key before = raw_key();
      do_move(pos, p->move, gives_check(pos, pos->st, p->move));
      if ((attackers_to(square_of(stm(), KING)) & pieces_c(!stm())) != checkers()) {
        fprintf(stderr, "Wrong checkers: %s move %04x\n", fen, p->move);
        return 1;
      }
      if (count_legal(pos, scratch) != generate_legal(pos, reference) - reference) {
        fprintf(stderr, "Wrong child count: %s move %04x\n", fen, p->move);
        return 1;
      }
      ++counts;
      undo_move(pos, p->move);
      if (raw_key() != before) {
        fprintf(stderr, "Wrong restored key: %s move %04x\n", fen, p->move);
        return 1;
      }
    }
    positions++;
  }
  if (!positions || ferror(stdin))
    return 1;
  printf("Compared %zu leaf counts with legal lists\n", counts);
  printf("Checked %zu positions and %zu 16-bit move candidates\n",
         positions, positions * 65536);
  return 0;
}
