# Cache hierarchy simulator

A trace-driven, timestamp-ordered simulator of a private-L2 + shared-L3 cache
hierarchy. It reads a MemGaze trace line by line and, for every access,
returns whether it was filtered out by a private cache or forwarded (as a
miss, and possibly an eviction/writeback) to the shared last-level cache.

L1 is intentionally skipped (see the docstring in `main.py`): only L2 and L3
are modeled, which keeps the coherence protocol and hot loop simple and
significantly speeds up the simulation, since only L2 misses need to walk the
L3 pipeline.

## Running it

```
python3 main.py --input <path-to-memgaze.trace> --outfolder <output-dir> --filename <prefix>
```

Cache sizes, associativities, latencies, and whether the private-cache filter
/ coherence directory are enabled at all are configured in `config.ini`
(read from the current working directory - run `main.py` from this folder,
or copy `config.ini` alongside your working directory).

### Outputs

For a given `--filename prefix` you get, in `--outfolder`:

- `<prefix>_stats.csv` - one row per access that reached the L3 stage:
  `Instruction pointer, Access type, Address, Id, Time, RW` (see
  `event_recorder.py`). This is the file consumed downstream by
  `scripts/home/miss_rates.py` to resolve physical addresses and build the
  DRAM model input.
- `<prefix>_total_stats.json` - aggregate hit/miss/writeback counters per
  cache level and core, e.g. `L20_hit`, `L20_miss`, `L30_writeback`
  (`L2<core>` / `L3<bank>`), plus `T00_discarded` for samples dropped before
  reaching any cache (load class `10`, see below).

See `input_files/HOME_cache_output/` and `sample/output/` for real examples
of both files.

## Files

- `main.py` - entry point. Parses the trace, builds the `system` (private
  filter caches + shared L3, wired to a `StatsRecorder`), and feeds every
  trace line through `system.operation()`.
- `filter.py` - `Filter`: per-core private-cache stage. Wraps one
  `Filter_Cache` per core id and turns its hit/miss/miss+writeback result into
  the request(s) that should continue on to L3 (or `None` if it was a hit and
  is filtered out).
- `filter_cache.py` - `Filter_Cache`: a set-associative LRU cache implementing
  the private-cache lookup, with two lookup paths:
  - `filter()` - no coherence tracking (used when `dir=0` in `config.ini`).
  - `filter_dir()` / `cache_search_dir()` - MESI-aware lookup that reads/
    writes cache-line state through a shared `Directory` so that sharing and
    invalidations across cores are accounted for (used when `dir=1`).
- `directory.py` - `Directory`: the coherence directory backing `filter_dir`.
  Implements a MESI-like protocol without enforcing inclusion/exclusion
  (NINE - Not Inclusive Not Exclusive): each address maps to a per-core state
  dict (`M`/`E`/`S`/`I`); the directory only tracks *state*, the actual data
  movement/eviction bookkeeping still happens in `Filter_Cache`.
- `llc.py` - `Cache`: the shared, non-coherent L3. Every request that reaches
  it is either a hit, a miss, or a miss-with-writeback; misses (and their
  evicted address, if dirty) are what gets recorded to `<prefix>_stats.csv`
  via `event_recorder.record_stats`, since those are the accesses that would
  actually go to DRAM.
- `event_recorder.py` - `StatsRecorder`: batches per-access records and
  writes them to CSV (flushing every `max_records`, default 1000), and
  accumulates the total hit/miss/writeback counters into the final JSON
  summary.
- `config.ini` - all simulation knobs: core ids present in the trace, whether
  the L2 filter/coherence-directory are enabled, and L2/L3
  size/associativity/line-size/latency. The `[Memory]` section here is
  unused by `main.py` itself; it exists for downstream scripts that also need
  DRAM geometry (see `scripts/home/miss_rates.py`).
- `contention_model_fin_m1_m2.py` - **not part of the cache hierarchy** - the
  original Python DRAM contention model. It lives here for historical
  reasons; see `../README.txt` and `../memory_model_contention/README.md` for
  the up-to-date versions of this model.

## Load-class values

The second field of every trace/stats record is a load class:

| Value | Meaning |
|-------|---------|
| `0`, `1`, `2` | Load (constant-stride, strided, irregular-stride access, respectively) |
| `90` | Store |
| `10` | Discarded/invalid sample - counted in `T00_discarded` and never simulated |

## A note on the filter optimization

With `filter_function=1` in `config.ini`, `Filter` sits in front of `Cache`
(L3) and only forwards L2 misses (plus, on eviction of a dirty line, a
synthetic write-back request for the evicted address) to L3. This means the
L3 hit/miss counters and the recorded `_stats.csv` only reflect true L3
traffic, not every memory reference in the trace - which is also why
`filter_dir` needs the `Directory` when coherence matters: without it, one
core's private hit could hide a stale/invalidated line that another core just
wrote.
