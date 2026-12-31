// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "provider_path.hpp"
#include <blake3.h>
#include <charconv>
#include <hivedb/closed_snapshot.hpp>
#include <iostream>
#include <map>
#include <sstream>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace research {
using namespace hivedb;
using Text = std::string_view;
using U = std::uint64_t;
using Params = std::map<std::string, std::string>;
inline void check(bool ok, const char *message) {
  if (!ok)
    throw Error(Errc::invalid_input, message);
}
template <class T> T number(Text value) {
  T n{};
  const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
  check(ec == std::errc{} && end == value.data() + value.size(), "invalid number");
  return n;
}
inline std::string digest(Text data) {
  blake3_hasher h;
  blake3_hasher_init(&h);
  blake3_hasher_update(&h, data.data(), data.size());
  Digest d{};
  blake3_hasher_finalize(&h, d.data(), d.size());
  return hex(d);
}
inline std::string read_manifest(const std::filesystem::path &path) {
  using plugins::runtime_detail::CheckedFile;
  CheckedFile in(path, CheckedFile::Purpose::study);
  std::string bytes;
  in.read_once([&](const char *data, std::size_t n) { bytes.append(data, n); });
  return bytes;
}
inline U frontier(const Snapshot &s) { return s.rows().empty() ? 0 : s.rows().back().arrival_seq; }
inline Snapshot ticks(const std::filesystem::path &path, const OpenOptions &pins) {
  auto s = plugins::open_closed_snapshot(path, pins);
  if (s.version() == 2 && s.generation() != 0 && s.rows().size() == s.generation() * 2) {
    bool records = true;
    std::int64_t last = 0;
    for (std::size_t i = 0; i < s.receipts().size(); ++i) {
      const auto end = s.rows()[i * 2 + 1].ingress_ns;
      if (s.receipts()[i].last_seq != i * 2 + 2 ||
          s.rows()[i * 2].ingress_ns != 0x3152445245564948 || end <= last ||
          static_cast<U>(end - last) > max_batch_rows) {
        records = false;
        break;
      }
      last = end;
    }
    check(!records, "expected ticks, not a record manifest");
  }
  return s;
}
inline bool token(Text s) {
  return !s.empty() && s.size() <= 128 &&
         s.find_first_not_of(
             "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_:") == s.npos;
}
struct Study {
  Params query;
  std::string events;
  std::filesystem::path indexed;
  std::string dependencies;
  std::optional<Digest> expected_module;
};
inline void add_param(Params &p, Text k, Text v) {
  check(k.starts_with("--") && token(k) && token(v) && p.emplace(k, v).second,
        "invalid or repeated query argument");
}
// No paths or commands are accepted from a manifest. Only the original operation's
// allowlisted parameters are passed back to its parser. Compare the complete
// canonical record, including pins and result digest, before releasing the answer.
template <class Run> int run(int argc, char **argv, Text operation, Run execute) try {
  check(argc >= 2, "expected a capture file and query");
  Study study;
  OpenOptions pins;
  bool emit = false;
  std::string replay;
  std::span<char *> args(argv + 2, static_cast<std::size_t>(argc - 2));
  while (!args.empty()) {
    Text k = args.front();
    args = args.subspan(1);
    if (k == "--manifest") {
      check(!emit, "repeated --manifest");
      emit = true;
      continue;
    }
    check(!args.empty(), "missing option value");
    Text v = args.front();
    args = args.subspan(1);
    check(!v.empty(), "empty option");
    if (k == "--root") {
      check(!pins.expected_root, "duplicate root");
      pins.expected_root = parse_digest(v);
    } else if (k == "--file-id") {
      check(!pins.expected_file_id, "duplicate file ID");
      pins.expected_file_id = number<U>(v);
      check(*pins.expected_file_id != 0, "invalid file ID");
    } else if (k == "--replay") {
      check(replay.empty(), "duplicate replay");
      replay = read_manifest(v);
    } else if (operation == "explain" && k == "--events") {
      check(study.events.empty(), "duplicate events directory");
      study.events = v;
    } else if (operation == "explain" && k == "--indexed") {
      check(study.indexed.empty(), "duplicate module");
      study.indexed = paths::module("indexed", std::filesystem::path(v));
    } else
      add_param(study.query, k, v);
  }
  const std::string header =
      "QuanuX-HiveDB-study-v1\ncore=0.1.0\nruntime=0.2.0\noperation=" + std::string(operation) +
      "\n";
  if (!replay.empty()) {
    check(!emit && study.query.empty() && replay.starts_with(header),
          "incompatible study or extra query");
    std::istringstream input(replay);
    for (std::string line; std::getline(input, line);) {
      if (line.starts_with("module_blake3=")) {
        check(!study.expected_module, "duplicate module digest");
        study.expected_module = parse_digest(Text(line).substr(sizeof("module_blake3=") - 1));
      }
      if (!line.starts_with("arg="))
        continue;
      const auto split = line.find(' ', 4);
      check(split != line.npos, "invalid query field");
      add_param(study.query, Text(line).substr(4, split - 4), Text(line).substr(split + 1));
    }
    check(study.expected_module.has_value() == !study.indexed.empty(),
          "supply the original provider");
  }
  const auto s = ticks(argv[1], pins);
  std::ostringstream manifest;
  manifest << header << "format=" << s.version() << "\nfile_id=" << s.file_id()
           << "\nstream=" << s.stream() << "\nepoch=" << s.epoch()
           << "\ngeneration=" << s.generation() << "\nverified_through=" << frontier(s)
           << "\nroot=" << hex(s.root()) << "\nlogical=" << hex(s.logical_digest()) << '\n';
  for (const auto &[k, v] : study.query)
    manifest << "arg=" << k << ' ' << v << '\n';
  if (!replay.empty())
    check(replay.starts_with(manifest.str()), "capture or query does not match study");
  std::ostringstream out;
  int result = execute(s, study, out);
  if (result)
    return result;
  const auto json = out.str();
  check(!json.empty(), "missing result");
  manifest << study.dependencies << "result_blake3=" << digest(json) << '\n';
  if (!replay.empty())
    check(replay == manifest.str(), "study inputs, provider or result changed");
#if defined(_WIN32)
  check(_setmode(_fileno(stdout), _O_BINARY) != -1, "cannot select binary stdout");
#endif
  std::cout << (emit ? manifest.str() : json);
  return std::cout.flush() ? 0 : 1;
} catch (const std::exception &e) {
  std::cerr << "hive-" << operation << ": " << e.what() << '\n';
  return 1;
}
} // namespace research
