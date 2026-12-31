// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <hivedb/geometry.h>
#include <tuple>

namespace hivedb::plugins::distance {
using Match = hivedb_neighbor_v1;

inline bool nearer(const Match &a, const Match &b) noexcept {
  return std::tie(a.distance_high, a.distance_middle, a.distance_low, a.first_seq) <
         std::tie(b.distance_high, b.distance_middle, b.distance_low, b.first_seq);
}

// Unsigned differences cover the entire int64 interval. For d = a*2^32 + b,
// d² = a²*2^64 + ab*2^33 + b². Split at bit 64 and carry into the next word.
// Even 64 maximal differences have a sum of squares strictly below 2^134.
inline void accumulate(Match &m, int64_t x, int64_t y) noexcept {
  const uint64_t d = x < y ? uint64_t(y) - uint64_t(x) : uint64_t(x) - uint64_t(y);
  const uint64_t a = d >> 32, b = d & UINT32_MAX;
  const uint64_t cross = a * b;
  const uint64_t low = b * b + (cross << 33);
  const uint64_t high = a * a + (cross >> 31) + (low < b * b);
  m.distance_low += low;
  const uint64_t add = high + (m.distance_low < low); // high <= 2^64 - 2
  m.distance_middle += add;
  m.distance_high += m.distance_middle < add;
}

} // namespace hivedb::plugins::distance
