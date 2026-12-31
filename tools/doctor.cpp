// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#include "../plugins/module.hpp"
#include "research.hpp"
#include <hivedb/geometry.hpp>
#include <hivedb/write_plugin.h>
#include <set>

namespace {
using namespace research;
using namespace hivedb::plugins;
namespace fs = std::filesystem;
struct Probe {
  Text flag, component, capability;
  bool policy;
  std::optional<fs::path> module{};
};
constexpr Text packages[] = {"HiveDB",
                             "HiveDBPlugins",
                             "HiveDBPluginApi",
                             "HiveDBRuntime",
                             "HiveDBWriterRuntime",
                             "HiveDBWriterControl",
                             "HiveDBIndexed",
                             "HiveDBOHLC",
                             "HiveDBGeometry",
                             "HiveDBOrderedIngress",
                             "HiveDBParallel",
                             "HiveDBC",
                             "HiveDBArrow",
                             "HiveDBParquet",
                             "HiveDBLake",
                             "HiveDBLakeS3",
                             "HiveDBFence"};

// Inspect known package metadata without running scripts, searching PATH or
// opening any module. Only explicit module flags below authorize native code.
void inventory(const fs::path &prefix, std::set<Text> &found) {
  check(fs::is_directory(prefix), "invalid install prefix");
  for (Text lib : {"lib", "lib64"})
    for (auto name : packages) {
      auto config = prefix / lib / "cmake" / name / (std::string(name) + "Config.cmake");
      if (fs::is_regular_file(config))
        check(found.insert(name).second, "conflicting installations of the same CMake package");
    }
}

std::string writer(const fs::path &path, Text cap) {
  using namespace runtime_detail;
  PinnedModule m(path);
  auto query = m.symbol<hivedb_write_entry_v1>("hivedb_write_query_v1");
  auto d = query();
  check(d && d->size == sizeof(*d) && d->abi == HIVEDB_WRITE_ABI_V1 &&
            d->core == HIVEDB_PLUGIN_CORE_V010 && d->format == HIVEDB_PLUGIN_D02 &&
            d->batch_size == sizeof(hivedb_write_batch_v1) &&
            d->tick_size == sizeof(hivedb_plugin_tick_v1) && !d->reserved[0] && !d->reserved[1] &&
            d->decide && label(d->capability) == cap && label(d->provider) != "native",
        "incompatible writer policy");
  const hivedb_plugin_tick_v1 rows[] = {{1, 10, 9, 1}, {2, 11, 8, 2}};
  const hivedb_write_batch_v1 b{sizeof(b), 2, 1, 1, 1, 0, 0, 1, 2, {}, rows};
  const auto answer = d->decide(&b);
  check(cap == HIVEDB_ADMISSION_V1
            ? (answer == HIVEDB_ACCEPT_BATCH || answer == HIVEDB_REJECT_BATCH)
            : (answer == HIVEDB_SERIAL_COPIES || answer == HIVEDB_PARALLEL_COPIES),
        "writer returned an invalid policy");
  return std::string(label(d->provider));
}
std::string reader(Runtime &host, const Snapshot &s, const fs::path &path, Text cap) {
  const bool replace = cap == HIVEDB_AS_OF_V1;
  const auto gen = host.activate(cap, path, replace ? host.acquire(cap).info().generation : 0);
  auto lease = host.acquire(cap);
  if (replace) {
    check(lease.as_of(INT64_MAX, frontier(s)) == s.as_of(INT64_MAX, frontier(s)), "as-of mismatch");
  } else if (cap == HIVEDB_OHLC_V1) {
    auto bar = lease.ohlc(INT64_MIN, INT64_MAX, frontier(s));
    check(s.rows().empty() ? !bar : bar && bar->count == s.rows().size(), "OHLC count mismatch");
  } else {
    const std::array<std::int64_t, 1> point{s.rows().empty() ? 0 : s.rows().front().value};
    auto matches = nearest_values(lease, point, 1, INT64_MAX, frontier(s));
    check(s.rows().empty()
              ? matches.empty()
              : matches.size() == 1 && matches[0].first_seq == 1 && !matches[0].distance_high &&
                    !matches[0].distance_middle && !matches[0].distance_low,
          "nearest-values mismatch");
  }
  host.reset(cap, gen);
  check(host.providers().size() == 1 && host.acquire(HIVEDB_AS_OF_V1).info().builtin,
        "failed to restore native provider");
  return lease.info().name;
}
} // namespace
int main(int argc, char **argv) try {
  if (argc == 2 && Text(argv[1]) == "--help") {
    std::cout
        << "hive-doctor FILE [--prefix DIR]... [--file-id ID] [--root HEX] "
           "[--indexed PATH] [--ohlc PATH] [--geometry PATH] [--admission PATH] [--dispatch PATH]\n"
           "Use installed module paths or a trusted directory configured with "
           "HIVEDB_RESEARCH_MODULE_DIR. --prefix only inspects metadata.\n"
           "All probes run in this process.\n";
    return 0;
  }
  check(argc >= 2, "expected capture file");
  std::set<Text> found;
  // Preserve the stable output order while binding each untrusted flag to
  // exactly one expected module filename before any native code can execute.
  Probe probes[] = {
      {"--admission", "ordered_ingress", HIVEDB_ADMISSION_V1, true},
      {"--dispatch", "parallel", HIVEDB_DISPATCH_V1, true},
      {"--geometry", "geometry", HIVEDB_NEAREST_VALUES_V1, false},
      {"--indexed", "indexed", HIVEDB_AS_OF_V1, false},
      {"--ohlc", "ohlc", HIVEDB_OHLC_V1, false},
  };
  OpenOptions pins;
  for (int i = 2; i < argc; i += 2) {
    check(i + 1 < argc, "missing option value");
    const std::string k = argv[i];
    const auto *v = argv[i + 1];
    if (k == "--prefix")
      inventory(v, found);
    else if (k == "--root" && !pins.expected_root)
      pins.expected_root = parse_digest(v);
    else if (k == "--file-id" && !pins.expected_file_id)
      pins.expected_file_id = number<U>(v);
    else {
      auto probe = std::find_if(std::begin(probes), std::end(probes),
                                [&](const Probe &p) { return p.flag == k; });
      check(probe != std::end(probes) && !probe->module, "conflicting or unknown selection");
      probe->module = paths::module(probe->component, v);
    }
  }
  if (found.contains("HiveDBPlugins"))
    check(found.size() == 1 + found.count("HiveDB"),
          "mixing aggregate and standalone plugin installations");
  auto s = ticks(argv[1], pins);
  Runtime host(s);
  std::ostringstream out;
  out << R"({"scope":"local_probe","core":"0.1.0","runtime":"0.2.0","abi":1,"format":)"
      << s.version() << R"(,"file_id":")" << s.file_id() << R"(","root":")" << hex(s.root())
      << R"(","verified_through":)" << frontier(s) << R"(,"storage":"verified","installed":[)";
  bool comma = false;
  for (auto name : found) {
    if (comma)
      out << ',';
    comma = true;
    out << '"' << name << '"';
  }
  out << R"(],"probes":[)";
  comma = false;
  for (const auto &probe : probes) {
    if (!probe.module)
      continue;
    const Text cap = probe.capability;
    const bool policy = probe.policy;
    check(!policy || s.version() == 2, "writer policy requires D02");
    auto name = policy ? writer(*probe.module, cap) : reader(host, s, *probe.module, cap);
    if (comma)
      out << ',';
    comma = true;
    out << R"({"capability":")" << cap << R"(","provider":")" << name
        << R"(","compatible":true,"rollback":)" << (policy ? "null" : R"("verified")") << '}';
  }
  auto active = host.acquire(HIVEDB_AS_OF_V1).info();
  out << R"(],"active":[{"capability":")" << active.capability << R"(","provider":")" << active.name
      << R"("}]})" << '\n';
  std::cout << out.str();
  return std::cout ? 0 : 1;
} catch (const std::exception &e) {
  std::cerr << "hive-doctor: " << e.what() << '\n';
  return 1;
} catch (...) {
  std::cerr << "hive-doctor: module callback failed\n";
  return 1;
}
