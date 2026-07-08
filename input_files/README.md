# input_files/

Small, real example files for each intermediate stage of the HOME pipeline,
so you can inspect the exact format expected/produced at each step without
running the whole pipeline first. These are all for the `bc` (Betweenness
Centrality, from the GAP Benchmark Suite) and `cc` (Connected Components)
applications, run 0, MemGaze buffer size 8193, period 0 (encoded in the
`b8193_p0` filename suffix).

## `HOME_cache_output/`

Output of `src/cache_hierarchy/main.py` (see that folder's README), i.e. the
end of pipeline step 2 / input to step 3:

- `<app>_run0_b8193_p0_mappings.txt` - virtual->physical page mappings
  (`<virtual hex> <physical hex>` per 4KB page), merged from the raw
  `pagemap_info_*` captures by `resolve_pagemaps()` in
  `scripts/home/miss_rates.py`.
- `<app>_run0_b8193_p0_stats.csv` - one row per access that reached the L3
  cache stage: `Instruction pointer, Access type, Address, Id, Time, RW`
  (virtual address still, `RW`: `1`=read, `0`=write).
- `<app>_run0_b8193_p0_stats_updated.csv` - the same rows, after
  `map_addresses()` (`scripts/home/miss_rates.py`) joins in the mappings
  file: adds `Physical address, Cache set, Channel, Rank, Bank group, Bank,
  Row`.
- `<app>_run0_b8193_p0_total_stats.json` - aggregate hit/miss/writeback
  counters per cache level/core (`L2<core>_hit/miss/writeback`,
  `L30_hit/miss/writeback`, `T00_discarded`) produced by
  `event_recorder.StatsRecorder.save_total_stats()`.

## `dram_model/`

Output of `scripts/home/home_to_dram.py` (end of pipeline step 4 / input to
step 5):

- `<app>_run0_dram_input.csv` - `Instruction Pointer, Access Type, Physical
  Address, ID, Time Compressed Timestamp (ns), RW` (`RW` now spelled out as
  `READ`/`WRITE`). This is the exact input format `DRAM.decode_address` /
  `model_contention` / `model_contention_with_queue` expect in both DRAM
  model implementations (`src/mem_model_c`, `src/memory_model_contention`).

## `memgaze_trace/`

- `example_pagemap.txt` - one raw `pagemap_info_*` capture as produced by
  `scripts/memgaze/pagemap_smap_monitor_error_handing.c` during trace
  collection (pipeline step 1): `<virtual hex> <physical hex>` per mapped
  4KB page, snapshotted at one point in the run. Several of these (from
  different snapshots across the run) get merged by `resolve_pagemaps()`
  into one `*_mappings.txt` like the one under `HOME_cache_output/` above.
