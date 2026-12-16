/*
  Cerebrum. SF19 NNUE feature extraction for the Cfish board representation.
  Derived from Stockfish, Copyright (C) 2004-2026 The Stockfish developers.
  SPDX-License-Identifier: GPL-3.0-or-later
*/
#ifndef CEREBRUM_SF_FEATURES_H
#define CEREBRUM_SF_FEATURES_H

#include "position.h"

typedef struct {
    uint16_t psq[64];       // HalfKAv2_hm
    uint16_t threat[512];   // FullThreats followed by PP_3Wide at index 59808
    unsigned n_psq, n_threat;
} SFFeatures;

// Called after bitboards_init and before starting workers.
void sf_features_init(void);
void sf_features(const Position *pos, SFFeatures out[2]);
// Both positions must be valid, with both kings present. A successful
// return fills both incremental lists. False requests a full refresh.
bool sf_feature_delta(const Position *old, const Position *pos,
                      SFFeatures sub[2], SFFeatures add[2]);
#endif
