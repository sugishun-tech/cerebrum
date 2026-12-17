/* polybook.h from BrainFish, Copyright (C) 2016-2017 Thomas Zipproth */

#ifndef POLYBOOK_H_INCLUDED
#define POLYBOOK_H_INCLUDED

#include "bitboard.h"
#include "misc.h"
#include "position.h"

struct PolyBook {
  size_t keycount;
  const struct PolyHash *polyhash;
  map_t mapping;
};

typedef struct PolyBook PolyBook;

extern PolyBook polybook, polybook2;

void pb_init(PolyBook *pb, const char *bookfile);
void pb_free(void);
void pb_set_best_book_move(bool best_book_move);
void pb_set_book_depth(int book_depth);
Move pb_probe(const PolyBook *pb, const Position *pos);

#endif
