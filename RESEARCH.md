# QuanuX HiveDB research tools

Install HiveDBRuntime 0.2.0 with the matching HiveDBPluginApi and a compatible 0.1.0 core. The combined build also includes these tools with `-DHIVEDB_RUNTIME=ON`. They run in separate processes and never write to a capture. Keep the original beta `hive` command for capture and ordinary upper-bound queries.

## Reconstruct a decision

```sh
hive-explain asks.hive --exchange-ns 103 --known-through 2
hive-explain asks.hive --exchange-ns 103 --known-through 2 --events session --decision D1
```

At exchange time 103 a strategy that processed two arrivals can see a quote stamped 100. If the second arrival was stamped 104, that quote is still the most recent eligible one. A later arrival stamped 103 changes hindsight. The report compares both views at **the same exchange time** and identifies the receipts for each selected tick. The signed delta is in the source's integer units. An equal value from a new arrival appears as `provenance_only`. A missing observation appears as JSON null. D01 has no historical receipts.

The tool checks an exact closed file and rejects a requested cutoff beyond verified arrival coverage. Ordinary `hive as-of` keeps its existing behavior. Provide `--file-id ID --root HEX` for independent D02 pins or `--root HEX` on D01. Large integers such as timestamps, file IDs, prices and deltas are decimal strings. Select a trusted indexed module with `--indexed /absolute/path/hivedb_indexed.so` to compare its answers with native replay.

### Link a trading session

The beta trading example stores wide records with fields 1–7 for event, ID, source ID, symbol, price, quantity and reason. Use unique IDs and write a parent before its children. Select field 2 with `--decision ID`. The report walks the selected record's ancestors, then includes all descendants of that record in arrival order, including partial fills. It skips unrelated branches and raw FIX records. IDs use up to 128 ASCII letters, digits or `.-_:`. Text fields in this profile are printable ASCII. Keep the event index within 100,000 wide records and 16 MiB of field text. This application profile leaves the native wide and FIX formats unchanged.

With the seven-field example the strategy cutoff is supplied by the caller. The caller is responsible for associating the selected market file with that decision. To record the actual processed input, extend the decision to width 11 and store these four optional fields together.

| Position | Value |
| --- | --- |
| 8 | D02 tick file ID |
| 9 | Last positive tick sequence processed by the strategy |
| 10 | Exchange cutoff in nanoseconds |
| 11 | Hex root from the tick publication receipt covering field 9 |

```sh
hive-explain asks.hive --events session --decision D1
```

The tool checks the file ID and historical receipt before using the recorded cutoff. Conflicting caller values fail. This verifies a recorded reference to one input stream. It cannot establish the strategy's internal reasoning, whether an omitted venue event existed, or how it would have traded with different information.

## Save and reproduce an analysis

```sh
hive-explain asks.hive --exchange-ns 103 --known-through 2 --manifest > study.hvrun
hive-explain asks.hive --replay study.hvrun
```

Both `hive-explain` and [hive-analogues](ANALOGUES.md) support this versioned, path-independent manifest. It records core and runtime versions, snapshot identity, verified frontier, storage and logical roots, query arguments, provider identity and the BLAKE3 digest of the JSON result including its final newline. Optional event captures and indexed modules add their own pins. On replay supply the original files at their present locations with the same `--events` and `--indexed` options. A manifest cannot select a path or load a module. The query, complete record and output must match before the tool returns JSON.

Save the manifest in a trusted location independently of the data. A digest alone does not authenticate its author. Retain the exact closed files, including the record directory and all referenced objects. A later append changes the pinned identity. Use a new output location for shell redirection, which truncates its destination before program startup.

## Check a deployment

```sh
hive-doctor asks.hive --prefix "$core" --prefix "$runtime" --prefix "$indexed" \
  --indexed "$indexed/lib/hivedb/plugins/v1/hivedb_indexed.so"
```

Each prefix contributes recognized package configs under lib or lib64. Inventory reads no module code. Duplicate configs or mixed combined and separate plugin packages fail. An installed config alone does not confirm all dependencies. Explicit probe options load trusted absolute paths and check module dependencies, ABI and behavior.

| Option | Check |
| --- | --- |
| `--indexed` | Native and indexed as-of agree |
| `--ohlc` | Complete capture count |
| `--geometry` | Exact single-value match |
| `--admission`, `--dispatch` | D02 writer descriptor and a synthetic policy call, without opening a writer |

Read probes restore native selection. The active provider list belongs to this local test process. Live hosts can use their own `Runtime::providers()` for active read capabilities. No background server, network or automatic module loading is involved. A native module executes code when opened. Only select trusted files in controlled directories.

Copyright (c) 2026 QuanuX. AGPL-3.0-only.
