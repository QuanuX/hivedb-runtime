// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#include "../plugins/modules/distance.hpp"
#include "research.hpp"

#include <algorithm>
#include <iostream>
#include <string_view>

namespace {
using namespace hivedb;
using plugins::distance::accumulate;
using plugins::distance::Match;
using plugins::distance::nearer;
using U = std::uint64_t;
using I = std::int64_t;
constexpr auto help =
    "hive-analogues FILE --window W --matches K --forward H --known-through SEQ "
    "--exchange-ns NS [--file-id ID] [--root HEX] [--manifest]\n"
    "hive-analogues FILE --replay STUDY\n"
    "Use the last W arrivals through SEQ as the query. Each earlier match and its next H "
    "ticks must be visible, disjoint and complete. Output is JSON.\n";

struct Options {
  std::size_t window{}, matches{}, forward{}, through{};
  I exchange{};
};

Options options(const research::Params &params) {
  if (params.size() != 5 || !params.contains("--window") || !params.contains("--matches") ||
      !params.contains("--forward") || !params.contains("--known-through") ||
      !params.contains("--exchange-ns"))
    throw Error(Errc::invalid_input, help);
  using research::number;
  const Options o{
      number<std::size_t>(params.at("--window")), number<std::size_t>(params.at("--matches")),
      number<std::size_t>(params.at("--forward")),
      number<std::size_t>(params.at("--known-through")), number<I>(params.at("--exchange-ns"))};
  if (!o.window || !o.matches || !o.forward || !o.through)
    throw Error(Errc::invalid_input, "window, matches, forward and known-through must be positive");
  if (o.window > HIVEDB_GEOMETRY_MAX_DIMENSIONS_V1 || o.forward > Limits{}.max_rows ||
      o.matches > Limits{}.max_rows)
    throw Error(Errc::invalid_input, "window, forward or matches exceeds the supported limit");
  return o;
}

struct Sample {
  std::size_t eligible{};
  std::vector<Match> selected;
};

Sample search(std::span<const Row> rows, const Options &o) {
  if (o.through > rows.size())
    throw Error(Errc::invalid_input, "insufficient coverage through requested arrival");
  if (o.through < o.window)
    throw Error(Errc::invalid_input, "incomplete query window");
  const auto observed = rows.first(o.through);
  const auto query = observed.last(o.window);
  for (const auto &r : query)
    if (r.exchange_ns > o.exchange)
      throw Error(Errc::invalid_input, "query contains a hidden observation");

  const auto history = observed.first(o.through - o.window);
  const auto width = o.window + o.forward;
  if (history.size() < width)
    return {};

  // Filtering the geometry module's top-k after ranking would lose valid
  // lower-ranked disjoint matches. Rank every eligible window exactly once.
  std::vector<Match> heap;
  heap.reserve(history.size() - width + 1);
  std::size_t run = 0;
  for (std::size_t end = 0; end < history.size(); ++end) {
    if (history[end].exchange_ns > o.exchange) {
      run = 0;
      continue;
    }
    if (++run < width)
      continue;
    const auto start = end + 1 - width;
    Match m{0, 0, 0, history[start].arrival_seq, history[end - o.forward].arrival_seq};
    for (std::size_t j = 0; j < o.window; ++j)
      accumulate(m, history[start + j].value, query[j].value);
    heap.push_back(m);
  }

  Sample result{heap.size(), {}};
  const auto farther = [](const Match &a, const Match &b) { return nearer(b, a); };
  std::make_heap(heap.begin(), heap.end(), farther);
  std::vector<bool> blocked(history.size());
  while (!heap.empty() && result.selected.size() < o.matches) {
    std::pop_heap(heap.begin(), heap.end(), farther);
    const auto m = heap.back();
    heap.pop_back();
    const std::size_t start = m.first_seq - 1;
    if (blocked[start])
      continue;
    result.selected.push_back(m);
    // Block start positions whose full W+H interval intersects this one.
    const auto lo = start < width ? 0 : start + 1 - width;
    std::fill(blocked.begin() + lo, blocked.begin() + start + width, true);
  }
  return result;
}

// The signed difference of two int64 values can require 65 signed bits.
struct Move {
  bool negative;
  U magnitude;
  Move(I from, I to)
      : negative(to < from), magnitude(negative ? U(from) - U(to) : U(to) - U(from)) {}
  bool operator<(Move other) const {
    if (negative != other.negative)
      return negative;
    return negative ? magnitude > other.magnitude : magnitude < other.magnitude;
  }
};

std::ostream &operator<<(std::ostream &out, Move x) {
  return out << '"' << (x.negative ? "-" : "") << x.magnitude << '"';
}

void report(std::ostream &out, const Snapshot &s, const Options &o, const Sample &sample) {
  const auto rows = s.rows();
  out << R"({"schema":"hivedb.analogues.v1","snapshot":{"file_id":")" << s.file_id()
      << R"(","stream":")" << s.stream() << R"(","epoch":")" << s.epoch() << R"(","version":)"
      << s.version() << R"(,"generation":")" << s.generation() << R"(","root":")" << hex(s.root())
      << R"(","logical":")" << hex(s.logical_digest()) << R"(","verified_through":)" << rows.size()
      << R"(},"query":{"window":)" << o.window << R"(,"matches":)" << o.matches << R"(,"forward":)"
      << o.forward << R"(,"known_through":)" << o.through << R"(,"exchange_ns":")" << o.exchange
      << R"(","first_seq":)" << o.through - o.window + 1 << R"(,"values":[)";
  for (auto i = o.through - o.window; i < o.through; ++i)
    out << (i == o.through - o.window ? "" : ",") << '"' << rows[i].value << '"';
  out << R"(]},"eligible":)" << sample.eligible << R"(,"matches":[)";
  std::vector<Move> moves;
  moves.reserve(sample.selected.size());
  std::size_t up = 0, down = 0;
  for (const auto &m : sample.selected) {
    const auto entry = rows[m.last_seq - 1].value;
    const auto future = rows.subspan(m.last_seq, o.forward);
    const auto exit = future.back().value;
    I low = entry, high = entry;
    for (const auto &row : future) {
      low = std::min(low, row.value);
      high = std::max(high, row.value);
    }
    if (!moves.empty())
      out << ',';
    moves.emplace_back(entry, exit);
    up += exit > entry;
    down += exit < entry;
    out << R"({"first_seq":)" << m.first_seq << R"(,"last_seq":)" << m.last_seq
        << R"(,"outcome_seq":)" << future.back().arrival_seq << R"(,"distance2_be":[")"
        << m.distance_high << R"(",")" << m.distance_middle << R"(",")" << m.distance_low
        << R"("],"entry":")" << entry << R"(","exit":")" << exit << R"(","change":)" << moves.back()
        << R"(,"adverse":)" << Move(entry, low) << R"(,"favorable":)" << Move(entry, high) << '}';
  }
  out << R"(],"distribution":{"count":)" << moves.size() << R"(,"up":)" << up << R"(,"flat":)"
      << moves.size() - up - down << R"(,"down":)" << down;
  if (!moves.empty()) {
    std::sort(moves.begin(), moves.end());
    const auto percentile = [&](std::size_t p) { return moves[(moves.size() * p - 1) / 100]; };
    out << R"(,"p10":)" << percentile(10) << R"(,"p50":)" << percentile(50) << R"(,"p90":)"
        << percentile(90);
  }
  out << "}}\n";
}
} // namespace

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--help") {
    std::cout << help;
    return 0;
  }
  return research::run(argc, argv, "analogues",
                       [](const Snapshot &snapshot, research::Study &study, std::ostream &out) {
                         const auto o = options(study.query);
                         study.dependencies = "provider=exact-values-cpu-v1\n";
                         report(out, snapshot, o, search(snapshot.rows(), o));
                         return 0;
                       });
}
