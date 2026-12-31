# Historical pattern outcomes in QuanuX HiveDB

`hive-analogues` finds earlier occurrences of a price pattern and reports what followed each occurrence. It reads one verified, closed D01 or D02 tick capture. The CPU search uses the same exact squared distance and tie rule as the geometry provider. No GPU, loaded module or writer is required.

## Compare a decision with earlier outcomes

Suppose a strategy processed arrival 8500 and its exchange-time cutoff was 8200000000 ns. Use its final 32 observations as the query. Find up to 100 earlier patterns whose next 50 observations were already available before the query began.

```sh
hive-analogues ticks.hive --window 32 --matches 100 --forward 50 \
    --known-through 8500 --exchange-ns 8200000000
```

Pass `--file-id ID` and `--root HEX` to require an independently recorded D02 identity. For D01, use the root alone. Use the strategy's recorded arrival cutoff. The end of a file can be later than the last tick the strategy processed.

To save the exact study, keep the original capture and write a manifest. Replay validates the pinned source, query, provider description and BLAKE3 result digest before returning JSON.

```sh
hive-analogues ticks.hive --window 32 --matches 100 --forward 50 \
    --known-through 8500 --exchange-ns 8200000000 --manifest > study.hvrun
hive-analogues ticks.hive --replay study.hvrun
```

The manifest contains no ticks. Preserve it independently if you need evidence of the original run.

## How sampling works

1. Select the last `W` consecutive arrivals ending at `--known-through`, inclusive. Reject a cutoff beyond verified coverage, an incomplete query or any query tick beyond `--exchange-ns`.
2. Consider each earlier interval of `W + H` consecutive arrivals. The full interval must finish before the query begins. Every tick in the historical pattern and its outcome must satisfy the exchange-time cutoff. A hidden tick breaks adjacency even if the next tick arrives late.
3. Order candidates by exact squared distance between the two `W`-tick value vectors, then by earliest arrival. Outcome values have no influence on distance. Values retain their original units and scale.
4. Greedily accept up to `K` nearest candidates. Each accepted interval excludes overlapping patterns **and** outcomes. This prioritizes proximity and can yield fewer than `K` samples. Disjoint observations may still be statistically correlated.

The window is 1–64 ticks. Match count and forward horizon are each 1–1,000,000. The reader's default capture limits apply. This offline search holds the verified capture and ranks all eligible candidates in memory so that overlapping matches cannot hide valid alternatives beyond the geometry module's top 32.

## Interpreting the result

The JSON schema is `hivedb.analogues.v1`. It includes the verified snapshot identity, query and observed values, eligible count before overlap removal, accepted matches and a distribution of signed changes. Wide IDs, timestamps, values, distances and changes are decimal strings to preserve precision.

| Field | Meaning |
|---|---|
| `first_seq`, `last_seq`, `outcome_seq` | First and last pattern arrivals and final outcome arrival, all inclusive |
| `distance2_be` | Exact squared distance in three unsigned 64-bit words, most significant first |
| `entry`, `exit`, `change` | Last pattern value, value after H further arrivals and signed difference |
| `adverse`, `favorable` | Lowest and highest changes relative to entry, including zero at entry, from a long perspective |
| `distribution` | Selected count, up/flat/down counts and nearest-rank p10, p50 and p90 of changes. Percentiles are absent for an empty sample. |

For example, a pattern ending at 20 followed by 30 and 15 has a two-tick change of −5, an adverse excursion of −5 and a favorable excursion of +10. The distribution describes the selected historical samples. It makes no forecast or assumption about execution prices.

Copyright © 2026 QuanuX. AGPL-3.0-only.
