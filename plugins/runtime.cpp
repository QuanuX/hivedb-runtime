// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#include "module.hpp"
#include <hivedb/runtime.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>

namespace hivedb::plugins {
namespace runtime_detail {
namespace fs = std::filesystem;
using U = std::uint64_t;
using Tick = hivedb_plugin_tick_v1;
using Descriptor = hivedb_plugin_descriptor_v1;
using AsOfQuery = hivedb_as_of_query_v1;
using Window = hivedb_ohlc_query_v1;
using Bar = hivedb_ohlc_result_v1;
constexpr std::string_view asof_id = HIVEDB_AS_OF_V1, ohlc_id = HIVEDB_OHLC_V1;
constexpr std::uint32_t max_bytes = 65536;
static_assert(sizeof(Tick) == 32 && sizeof(AsOfQuery) == 24 && sizeof(Window) == 24 &&
              sizeof(Bar) == 40);

void require(bool condition, Errc code, const char *message) {
  if (!condition)
    throw Error(code, message);
}

bool identifier(std::string_view s) {
  return !s.empty() && s.size() < 64 && s.front() >= 'a' && s.front() <= 'z' &&
         std::all_of(
             s.begin(), s.end(),
             [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                      c == '-';
             });
}

std::string_view label(const char (&name)[64]) {
  std::string_view s(name, static_cast<std::size_t>(std::find(name, name + 64, '\0') - name));
  require(identifier(s), Errc::invalid_input, "invalid plugin identifier");
  return s;
}

static const Descriptor &query(const PinnedModule &module) {
  auto entry = module.symbol<hivedb_plugin_entry_v1>("hivedb_plugin_query_v1");
  const Descriptor *descriptor = nullptr;
  try {
    descriptor = entry();
  } catch (...) {
    throw Error(Errc::invalid_input, "plugin entry point threw");
  }
  require(descriptor && descriptor->size == sizeof(Descriptor) &&
              descriptor->abi == HIVEDB_PLUGIN_ABI_V1 &&
              descriptor->core == HIVEDB_PLUGIN_CORE_V010 && descriptor->reserved == 0 &&
              descriptor->flags == HIVEDB_PLUGIN_READ_ONLY && descriptor->formats != 0 &&
              (descriptor->formats & ~3u) == 0 && descriptor->request_size &&
              descriptor->request_size <= max_bytes && descriptor->result_size &&
              descriptor->result_size <= max_bytes && descriptor->create && descriptor->invoke &&
              descriptor->destroy,
          Errc::unsupported_feature, "incompatible plugin descriptor");
  return *descriptor;
}

Tick tick(const Row &r) { return {r.arrival_seq, r.ingress_ns, r.exchange_ns, r.value}; }
Row row(const Tick &r) { return {r.arrival_seq, r.ingress_ns, r.exchange_ns, r.value}; }

// Keep the borrowed C representation at a stable address. Its lifetime is
// shared by the providers using this view, including retired providers.
struct Input {
  std::vector<Tick> ticks;
  hivedb_plugin_snapshot_v1 view{};
  explicit Input(const Snapshot &snapshot) {
    ticks.reserve(snapshot.rows().size());
    for (const auto &r : snapshot.rows())
      ticks.push_back(tick(r));
    view.size = sizeof(view);
    view.format = snapshot.version();
    view.stream = snapshot.stream();
    view.epoch = snapshot.epoch();
    view.file_id = snapshot.file_id();
    view.generation = snapshot.generation();
    auto root = snapshot.root();
    std::copy(root.begin(), root.end(), view.root);
    view.count = ticks.size();
    view.rows = ticks.data();
  }
};

struct Image {
  Snapshot snapshot;
  mutable std::mutex input_mutex;
  mutable std::weak_ptr<const Input> input;
  explicit Image(Snapshot source) : snapshot(std::move(source)) {
    require(!snapshot.degraded(), Errc::corrupt, "degraded plugin snapshot");
    require(snapshot.version() == 1 || snapshot.version() == 2, Errc::unsupported_feature,
            "unsupported plugin input");
  }
  // Native calls need no extra copy. This lock never blocks dispatch.
  std::shared_ptr<const Input> borrow() const {
    std::lock_guard lock(input_mutex);
    if (auto active = input.lock())
      return active;
    auto created = std::make_shared<Input>(snapshot);
    input = created;
    return created;
  }
};

template <typename T> T unpack(const void *p) {
  T value;
  std::memcpy(&value, p, sizeof(T));
  return value;
}

struct Binding {
  std::shared_ptr<const Image> image;
  std::shared_ptr<const Input> borrowed;
  Provider info{std::string(asof_id), "native", 0, sizeof(AsOfQuery), sizeof(Tick), true};
  std::unique_ptr<PinnedModule> module;
  Descriptor api{};
  void *context = nullptr;

  explicit Binding(std::shared_ptr<const Image> source) : image(std::move(source)) {}
  Binding(const Binding &) = delete;
  Binding &operator=(const Binding &) = delete;
  ~Binding() {
    // The context must be gone before unloading the module or releasing its rows.
    if (context) {
      try {
        api.destroy(context);
      } catch (...) {
        // ABI violation. No exception may escape a lease destructor.
      }
    }
  }

  bool run(const void *input, void *output) const {
    if (info.builtin) {
      auto q = unpack<AsOfQuery>(input);
      auto result = image->snapshot.as_of(q.exchange_ns, q.known_through, q.max_age_ns);
      if (!result)
        return false;
      auto out = tick(*result);
      std::memcpy(output, &out, sizeof(out));
      return true;
    }
    int32_t status;
    try {
      status = api.invoke(context, input, output);
    } catch (...) {
      throw Error(Errc::invalid_input, "plugin invocation threw");
    }
    if (status == HIVEDB_PLUGIN_EMPTY)
      return false;
    require(status == HIVEDB_PLUGIN_OK, Errc::invalid_input, "plugin invocation failed");
    if (info.capability == asof_id) {
      auto q = unpack<AsOfQuery>(input);
      auto r = unpack<Tick>(output);
      const auto rows = image->snapshot.rows();
      require(r.arrival_seq && r.arrival_seq <= rows.size() && r.arrival_seq <= q.known_through &&
                  r.exchange_ns <= q.exchange_ns &&
                  U(q.exchange_ns) - U(r.exchange_ns) <= q.max_age_ns &&
                  row(r) == rows[r.arrival_seq - 1],
              Errc::corrupt, "plugin returned a tick outside the verified view");
    } else if (info.capability == ohlc_id) {
      const auto q = unpack<Window>(input);
      const auto r = unpack<Bar>(output);
      require(q.first_ns <= q.last_ns && r.count && r.count <= image->snapshot.rows().size() &&
                  r.count <= q.known_through && r.low <= r.open && r.open <= r.high &&
                  r.low <= r.close && r.close <= r.high,
              Errc::corrupt, "invalid plugin bar");
    }
    return true;
  }

  void probe() const {
    const auto rows = image->snapshot.rows();
    if (info.capability == asof_id) {
      auto check = [&](const AsOfQuery &q) {
        Tick output{};
        auto expected = image->snapshot.as_of(q.exchange_ns, q.known_through, q.max_age_ns);
        bool found = run(&q, &output);
        require(found == expected.has_value() && (!found || row(output) == *expected),
                Errc::corrupt, "plugin disagrees with native as-of replay");
      };
      check({INT64_MAX, 0, UINT64_MAX});
      check({INT64_MAX, UINT64_MAX, UINT64_MAX});
      check({INT64_MIN, UINT64_MAX, UINT64_MAX});
      if (!rows.empty()) {
        for (auto i : {std::size_t{0}, rows.size() / 2, rows.size() - 1}) {
          const auto &r = rows[i];
          check({r.exchange_ns, r.arrival_seq, 0});
          check({r.exchange_ns, r.arrival_seq - 1, UINT64_MAX});
          check({r.exchange_ns, UINT64_MAX, 0});
        }
      }
    } else if (info.capability == ohlc_id) {
      Window q{INT64_MIN, INT64_MAX, 0};
      Bar result{};
      require(!run(&q, &result), Errc::corrupt, "plugin ignored empty visibility window");
      if (rows.empty())
        return;
      q.known_through = UINT64_MAX;
      const auto [first, last] =
          std::minmax_element(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
            return a.exchange_ns < b.exchange_ns;
          });
      const auto [low, high] = std::minmax_element(
          rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.value < b.value; });
      require(run(&q, &result) && result.count == rows.size() && result.open == first->value &&
                  result.close == last->value && result.low == low->value &&
                  result.high == high->value,
              Errc::corrupt, "plugin disagrees with native input");
    }
  }

  void prepare(const fs::path &path, std::string_view capability,
               const std::shared_ptr<const Binding> &previous, const std::optional<Digest> &pin) {
    module = std::make_unique<PinnedModule>(path, pin);
    api = query(*module);
    require(label(api.capability) == capability && label(api.provider) != "native" &&
                (api.formats & image->snapshot.version()) != 0,
            Errc::unsupported_feature, "wrong capability, reserved name or unsupported format");
    if (previous)
      require(previous->info.request_size == api.request_size &&
                  previous->info.result_size == api.result_size,
              Errc::unsupported_feature, "replacement changes the capability signature");
    if (capability == ohlc_id)
      require(api.request_size == sizeof(Window) && api.result_size == sizeof(Bar),
              Errc::unsupported_feature, "incompatible bar signature");
    info = {std::string(capability),
            std::string(label(api.provider)),
            0,
            api.request_size,
            api.result_size,
            false};
    borrowed = image->borrow();
    int32_t status;
    try {
      status = api.create(&borrowed->view, &context);
    } catch (...) {
      throw Error(Errc::invalid_input, "plugin initialization threw");
    }
    require(status == HIVEDB_PLUGIN_OK, Errc::invalid_input, "plugin initialization failed");
    probe();
  }
};

struct Registry {
  std::shared_ptr<const Image> image;
  std::mutex mutex;
  std::map<std::string, std::shared_ptr<const Binding>, std::less<>> slots;
  U serial = 1;

  explicit Registry(Snapshot s) : image(std::make_shared<Image>(std::move(s))) {
    auto native = std::make_shared<Binding>(image);
    native->info.generation = serial;
    slots.emplace(asof_id, std::move(native));
  }

  std::shared_ptr<const Binding> current(std::string_view key, U expected) const {
    auto it = slots.find(key);
    auto active = it == slots.end() ? nullptr : it->second;
    require((active ? active->info.generation : 0) == expected, Errc::conflict,
            "capability generation changed");
    return active;
  }

  U publish(std::string_view key, U expected, std::shared_ptr<Binding> candidate) {
    std::shared_ptr<const Binding> retired;
    U result = 0;
    {
      std::lock_guard lock(mutex);
      retired = current(key, expected);
      if (candidate) {
        require(serial != UINT64_MAX, Errc::capacity, "provider generation exhausted");
        result = candidate->info.generation = ++serial;
        // Keep a local owner even if allocation of a new map node fails.
        slots.insert_or_assign(std::string(key), candidate);
      } else {
        require(retired != nullptr, Errc::conflict, "capability is absent");
        slots.erase(std::string(key));
      }
    }
    // No module callback or final release runs under the registry mutex.
    return result;
  }
};
} // namespace runtime_detail

using namespace runtime_detail;
Lease::Lease(std::shared_ptr<const Binding> b) : binding_(std::move(b)) {}
Provider Lease::info() const { return binding_->info; }

std::optional<Row> Lease::as_of(std::int64_t exchange_ns, U known, U age) const {
  require(binding_->info.capability == asof_id, Errc::invalid_input, "expected as-of capability");
  AsOfQuery q{exchange_ns, known, age};
  Tick result{};
  if (!binding_->run(&q, &result))
    return std::nullopt;
  return row(result);
}
std::optional<Bar> Lease::ohlc(std::int64_t first, std::int64_t last, U known) const {
  require(binding_->info.capability == ohlc_id && first <= last, Errc::invalid_input,
          "expected OHLC capability and an ordered window");
  Window q{first, last, known};
  Bar result{};
  if (!binding_->run(&q, &result))
    return std::nullopt;
  return result;
}
std::optional<std::vector<std::uint8_t>> Lease::invoke(std::span<const std::uint8_t> input) const {
  require(input.size() == binding_->info.request_size, Errc::invalid_input,
          "wrong capability request size");
  std::vector<std::uint8_t> output(binding_->info.result_size);
  if (!binding_->run(input.data(), output.data()))
    return std::nullopt;
  return output;
}

Runtime::Runtime(Snapshot source) : registry_(std::make_unique<Registry>(std::move(source))) {}
Runtime::~Runtime() = default;
Lease Runtime::acquire(std::string_view key) const {
  std::lock_guard lock(registry_->mutex);
  auto it = registry_->slots.find(key);
  require(it != registry_->slots.end(), Errc::unsupported_feature, "no active provider");
  return Lease(it->second);
}
std::vector<Provider> Runtime::providers() const {
  std::lock_guard lock(registry_->mutex);
  std::vector<Provider> providers;
  for (const auto &[_, slot] : registry_->slots)
    providers.push_back(slot->info);
  return providers;
}
U Runtime::activate(std::string_view capability, const fs::path &path, U expected) {
  return activate_impl(capability, path, expected, {});
}
U Runtime::activate_pinned(std::string_view capability, const fs::path &path, U expected,
                           const Digest &pin) {
  return activate_impl(capability, path, expected, pin);
}
U Runtime::activate_impl(std::string_view capability, const fs::path &path, U expected,
                         const std::optional<Digest> &pin) {
  require(identifier(capability), Errc::invalid_input, "invalid capability identifier");
  std::shared_ptr<const Binding> previous;
  {
    std::lock_guard lock(registry_->mutex);
    previous = registry_->current(capability, expected);
  }
  auto candidate = std::make_shared<Binding>(registry_->image);
  candidate->prepare(path, capability, previous, pin);
  return registry_->publish(capability, expected, std::move(candidate));
}
U Runtime::reset(std::string_view capability, U expected) {
  auto fallback = capability == asof_id ? std::make_shared<Binding>(registry_->image) : nullptr;
  return registry_->publish(capability, expected, std::move(fallback));
}
} // namespace hivedb::plugins
