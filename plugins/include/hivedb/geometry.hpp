// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <hivedb/geometry.h>
#include <hivedb/runtime.hpp>

#include <algorithm>
#include <cstring>
#include <tuple>

namespace hivedb::plugins {
// Returns owned matches. The caller selects and pins the provider via its lease.
[[nodiscard]] inline std::vector<hivedb_neighbor_v1>
nearest_values(const Lease &provider, std::span<const std::int64_t> values, std::uint32_t k,
               std::int64_t exchange_ns, std::uint64_t known_through) {
  const auto info = provider.info();
  if (info.capability != HIVEDB_NEAREST_VALUES_V1 ||
      info.request_size != sizeof(hivedb_nearest_query_v1) ||
      info.result_size != sizeof(hivedb_nearest_result_v1))
    throw Error(Errc::invalid_input, "incompatible nearest values provider");
  if (values.empty() || values.size() > HIVEDB_GEOMETRY_MAX_DIMENSIONS_V1 || !k ||
      k > HIVEDB_GEOMETRY_MAX_MATCHES_V1)
    throw Error(Errc::invalid_input, "invalid vector dimension or match limit");

  hivedb_nearest_query_v1 query{
      exchange_ns, known_through, static_cast<std::uint32_t>(values.size()), k, {}};
  std::copy(values.begin(), values.end(), query.values);
  std::array<std::uint8_t, sizeof query> input;
  std::memcpy(input.data(), &query, sizeof query);
  const auto bytes = provider.invoke(input);
  if (!bytes)
    return {};
  hivedb_nearest_result_v1 result;
  if (bytes->size() != sizeof result)
    throw Error(Errc::corrupt, "incorrect nearest values result size");
  std::memcpy(&result, bytes->data(), sizeof result);
  if (!result.count || result.count > k)
    throw Error(Errc::corrupt, "invalid nearest values result count");
  const auto key = [](const hivedb_neighbor_v1 &m) {
    return std::tie(m.distance_high, m.distance_middle, m.distance_low, m.first_seq);
  };
  for (std::size_t i = 0; i < result.count; ++i) {
    const auto &m = result.matches[i];
    if (!m.first_seq || m.last_seq < m.first_seq || m.last_seq > known_through ||
        m.last_seq - m.first_seq != values.size() - 1 || m.distance_high >= values.size() ||
        (i && key(result.matches[i - 1]) >= key(m)))
      throw Error(Errc::corrupt, "invalid nearest values match");
  }
  return {result.matches, result.matches + result.count};
}
} // namespace hivedb::plugins
