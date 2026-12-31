// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#include "research.hpp"
#include <hivedb/records.hpp>
#include <hivedb/runtime.hpp>
#include <set>

namespace {
using namespace research;
using I = std::int64_t;

void receipt(std::ostream &out, const Receipt &r) {
  out << R"({"request_id":")" << r.request_id << R"(","generation":)" << r.generation
      << R"(,"first_seq":)" << r.first_seq << R"(,"last_seq":)" << r.last_seq << R"(,"root":")"
      << hex(r.root) << R"("})";
}
const Receipt &cover(const Snapshot &s, U seq) {
  const auto rs = s.receipts();
  auto at = std::lower_bound(rs.begin(), rs.end(), seq,
                             [](const Receipt &r, U i) { return r.last_seq < i; });
  if (at == rs.end() || at->first_seq > seq)
    throw Error(Errc::corrupt, "uncovered arrival");
  return *at;
}
void evidence(std::ostream &out, const Snapshot &s, const std::optional<Row> &r) {
  if (!r) {
    out << "null";
    return;
  }
  out << R"({"arrival_seq":)" << r->arrival_seq << R"(,"ingress_ns":")" << r->ingress_ns
      << R"(","exchange_ns":")" << r->exchange_ns << R"(","value":")" << r->value
      << R"(","receipt":)";
  if (s.version() == 2)
    receipt(out, cover(s, r->arrival_seq));
  else
    out << "null";
  out << '}';
}

// The example session uses text in fields 1..7. Preserve missing vs empty.
// Only accept printable ASCII for this profile, never truncate a binary field.
std::string quoted(const std::optional<std::string> &s) {
  if (!s)
    return "null";
  std::string result = "\"";
  for (unsigned char ch : *s) {
    check(ch >= 32 && ch <= 126, "expected printable event fields");
    if (ch == '"' || ch == '\\')
      result += '\\';
    result += static_cast<char>(ch);
  }
  return result + '"';
}
struct Event {
  U seq;
  I ingress;
  std::optional<I> exchange;
  std::array<std::optional<std::string>, 7> fields;
};
struct Request {
  std::optional<I> exchange;
  std::optional<U> known;
  std::string decision;
  bool recorded = false;
};

// Optional fields 8..11 bind the decision to a verified tick prefix. The last
// processed tick may be inside a batch, so store that batch's receipt root.
void bind(Request &q, const Snapshot &ticks, const WideView &w) {
  if (w.width < 8)
    return;
  auto field = [&](U i) { return i > w.width ? std::optional<Text>{} : w.at(i); };
  if (!field(8) && !field(9) && !field(10) && !field(11))
    return;
  check(field(8) && field(9) && field(10) && field(11), "incomplete recorded input reference");
  const auto known = number<U>(*field(9));
  const auto exchange = number<I>(*field(10));
  check(ticks.version() == 2 && number<U>(*field(8)) == ticks.file_id(), "input file mismatch");
  check((!q.known || *q.known == known) && (!q.exchange || *q.exchange == exchange),
        "caller and decision cutoffs disagree");
  check(known > 0, "invalid recorded input sequence");
  if (known > frontier(ticks))
    throw Error(Errc::stale_head, "insufficient coverage for recorded input");
  check(cover(ticks, known).root == parse_digest(*field(11)), "recorded input receipt mismatch");
  q.known = known;
  q.exchange = exchange;
  q.recorded = true;
}

std::string lineage(const Snapshot &s, Study &study, Request &q) {
  check(study.events.empty() == q.decision.empty(), "supply both --events and --decision");
  if (study.events.empty())
    return "null";
  const auto head =
      plugins::open_closed_snapshot(std::filesystem::path(study.events) / "manifest.hive");
  OpenOptions pins;
  pins.expected_file_id = head.file_id();
  pins.expected_root = head.root();
  RecordSnapshot store(study.events, pins);
  study.dependencies += "events_file_id=" + std::to_string(head.file_id()) +
                        "\nevents_root=" + hex(head.root()) + "\n";
  std::vector<Event> events;
  std::map<std::string, std::size_t> ids;
  std::size_t budget = 16 * 1024 * 1024;
  store.scan([&](U seq, const Record &r) {
    if (r.kind != RecordKind::wide)
      return;
    const auto w = decode_wide(r.payload);
    check(w.width >= 3 && w.at(1) && w.at(2) && token(*w.at(2)), "expected trading session fields");
    check(events.size() < 100000, "event index capacity");
    Event e{seq, r.ingress_ns, r.exchange_ns, {}};
    for (U i = 1; i <= 7 && i <= w.width; ++i)
      if (auto v = w.at(i)) {
        check(v->size() <= budget, "event text capacity");
        budget -= v->size();
        e.fields[i - 1] = *v;
      }
    const auto &id = *e.fields[1];
    check(ids.emplace(id, events.size()).second, "ambiguous event id");
    if (id == q.decision)
      bind(q, s, w);
    events.push_back(std::move(e));
  });
  check(ids.contains(q.decision), "decision not found");
  const auto decision = ids.at(q.decision);
  std::set<std::size_t> selected{decision};
  for (auto i = decision; events[i].fields[2];) {
    const auto &parent = *events[i].fields[2];
    check(ids.contains(parent) && ids.at(parent) < i, "missing, cyclic or forward input");
    i = ids.at(parent);
    selected.insert(i);
  }
  // Only descend from this decision, never from a shared quote.
  std::set<std::size_t> branch{decision};
  for (std::size_t i = 0; i < events.size(); ++i) {
    auto &p = events[i].fields[2];
    if (p && ids.contains(*p) && branch.contains(ids.at(*p))) {
      check(ids.at(*p) < i, "forward decision link");
      branch.insert(i);
      selected.insert(i);
    }
  }
  for (const auto &e : events) {
    if (!e.fields[2])
      continue;
    const auto parent = ids.find(*e.fields[2]);
    if (parent != ids.end() && branch.contains(parent->second))
      check(parent->second < ids.at(*e.fields[1]), "forward decision link");
  }

  std::ostringstream out;
  out << R"({"file_id":")" << head.file_id() << R"(","root":")" << hex(head.root())
      << R"(","decision":")" << q.decision << R"(","events":[)";
  constexpr std::array<Text, 7> labels{"event", "id",       "source", "symbol",
                                       "price", "quantity", "reason"};
  std::optional<Receipt> batch;
  auto receipts = head.receipts();
  auto next = receipts.begin();
  for (auto i : selected) {
    auto &e = events[i];
    while (!batch || batch->last_seq < e.seq) {
      check(next != receipts.end(), "missing event receipt");
      // The scan verified every payload. Translate each validated two-row
      // manifest receipt to the cumulative event range once, in order.
      const auto first = batch ? batch->last_seq + 1 : 1;
      batch = *next++;
      batch->first_seq = first;
      batch->last_seq = static_cast<U>(head.rows()[batch->last_seq - 1].ingress_ns);
    }
    if (i != *selected.begin())
      out << ',';
    out << R"({"arrival_seq":)" << e.seq << R"(,"ingress_ns":")" << e.ingress
        << R"(","exchange_ns":)";
    if (e.exchange)
      out << '"' << *e.exchange << '"';
    else
      out << "null";
    for (std::size_t j = 0; j < labels.size(); ++j)
      out << ",\"" << labels[j] << "\":" << quoted(e.fields[j]);
    out << R"(,"receipt":)";
    receipt(out, *batch);
    out << '}';
  }
  return out.str() + "]}";
}

Digest module_hash(const std::filesystem::path &path) {
  check(path.is_absolute() &&
            std::filesystem::is_regular_file(std::filesystem::symlink_status(path)),
        "expected trusted absolute module path");
  std::ifstream f(path, std::ios::binary);
  blake3_hasher h;
  blake3_hasher_init(&h);
  std::array<char, 65536> buffer;
  while (f.read(buffer.data(), buffer.size()) || f.gcount())
    blake3_hasher_update(&h, buffer.data(), static_cast<std::size_t>(f.gcount()));
  check(f.eof() && !f.bad(), "could not hash module");
  Digest hash;
  blake3_hasher_finalize(&h, hash.data(), hash.size());
  return hash;
}
int explain(const Snapshot &s, Study &study, std::ostream &out) {
  Request q;
  for (const auto &[k, v] : study.query) {
    if (k == "--known-through")
      q.known = number<U>(v);
    else if (k == "--exchange-ns")
      q.exchange = number<I>(v);
    else if (k == "--decision")
      q.decision = v;
    else
      check(false, "unknown option");
  }
  auto links = lineage(s, study, q);
  check(q.known && q.exchange,
        "supply --exchange-ns and --known-through or a recorded input reference");
  const auto end = frontier(s);
  if (*q.known > end) {
    std::cerr << "insufficient coverage: requested " << *q.known << ", verified through " << end
              << '\n';
    return 3;
  }
  auto before = s.as_of(*q.exchange, *q.known);
  auto after = s.as_of(*q.exchange, end);
  std::string provider = "native";
  if (!study.indexed.empty()) {
    const auto hash = module_hash(study.indexed);
    check(!study.expected_module || hash == *study.expected_module, "module differs from study");
    plugins::Runtime runtime(s);
    runtime.activate(HIVEDB_AS_OF_V1, study.indexed, 1);
    const auto lease = runtime.acquire(HIVEDB_AS_OF_V1);
    provider = lease.info().name;
    check(lease.as_of(*q.exchange, *q.known) == before && lease.as_of(*q.exchange, end) == after,
          "provider disagrees with native replay");
    check(module_hash(study.indexed) == hash, "module changed during replay");
    study.dependencies += "module_blake3=" + hex(hash) + "\n";
  }
  study.dependencies += "provider=" + provider + "\n";
  out << R"({"file_id":")" << s.file_id() << R"(","root":")" << hex(s.root()) << R"(","format":)"
      << s.version() << R"(,"provider":")" << provider << R"(","exchange_ns":")" << *q.exchange
      << R"(","known_through":)" << *q.known << R"(,"verified_through":)" << end
      << R"(,"cutoff_source":")" << (q.recorded ? "recorded" : "caller") << R"(","decision_view":)";
  evidence(out, s, before);
  out << R"(,"hindsight":)";
  evidence(out, s, after);
  out << R"(,"change":")"
      << (before == after                 ? "unchanged"
          : !before                       ? "late_first_observation"
          : before->value == after->value ? "provenance_only"
                                          : "value")
      << '"';
  if (before && after) {
    const bool negative = after->value < before->value;
    U delta = static_cast<U>(after->value) - static_cast<U>(before->value);
    out << R"(,"delta":")" << (negative ? "-" : "") << (negative ? U(0) - delta : delta) << '"';
  }
  out << R"(,"lineage":)" << links << "}\n";
  return 0;
}
} // namespace
int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--help") {
    std::cout
        << "hive-explain FILE [--known-through SEQ --exchange-ns NS] [--decision ID --events DIR] "
           "[--file-id ID] [--root HEX] [--indexed ABSOLUTE_MODULE] [--manifest | --replay "
           "STUDY]\n";
    return 0;
  }
  return research::run(argc, argv, "explain", explain);
}
