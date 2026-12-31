// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <hivedb/plugin.h>
#include <hivedb/reader.hpp>
#include <memory>

namespace hivedb::plugins {
struct Provider {
  std::string capability, name;
  std::uint64_t generation;
  std::uint32_t request_size, result_size;
  bool builtin;
};

namespace runtime_detail {
struct Binding;
struct Registry;
} // namespace runtime_detail

// A lease pins one provider, its module, context and snapshot across switches.
// It is safe to copy or use concurrently, including after Runtime destruction.
class Lease {
public:
  [[nodiscard]] Provider info() const;
  [[nodiscard]] std::optional<Row> as_of(std::int64_t exchange_ns, std::uint64_t known_through,
                                         std::uint64_t max_age_ns = UINT64_MAX) const;
  [[nodiscard]] std::optional<hivedb_ohlc_result_v1>
  ohlc(std::int64_t first_ns, std::int64_t last_ns, std::uint64_t known_through) const;
  // Fixed-size local ABI buffers. An empty result means no observation matched.
  [[nodiscard]] std::optional<std::vector<std::uint8_t>>
  invoke(std::span<const std::uint8_t> request) const;

private:
  friend class Runtime;
  explicit Lease(std::shared_ptr<const runtime_detail::Binding>);
  std::shared_ptr<const runtime_detail::Binding> binding_;
};

class Runtime {
public:
  explicit Runtime(Snapshot snapshot);
  ~Runtime();
  Runtime(const Runtime &) = delete;
  Runtime &operator=(const Runtime &) = delete;
  [[nodiscard]] Lease acquire(std::string_view capability) const;
  [[nodiscard]] std::vector<Provider> providers() const;
  // Zero means absent. An existing binding requires its exact generation.
  // The native as-of implementation is installed at construction.
  std::uint64_t activate(std::string_view capability, const std::filesystem::path &absolute_module,
                         std::uint64_t expected_generation);
  // Verify the selected module's exact bytes before any initializer runs.
  std::uint64_t activate_pinned(std::string_view capability,
                                const std::filesystem::path &absolute_module,
                                std::uint64_t expected_generation, const Digest &expected_module);
  // Restore native as-of or remove a plugin-only capability. Returns the new
  // generation, or zero for a removed capability.
  std::uint64_t reset(std::string_view capability, std::uint64_t expected_generation);

private:
  std::uint64_t activate_impl(std::string_view, const std::filesystem::path &, std::uint64_t,
                              const std::optional<Digest> &);
  std::unique_ptr<runtime_detail::Registry> registry_;
};
} // namespace hivedb::plugins
