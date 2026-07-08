# sample/

More example output from the cache-hierarchy simulation stage (see
`src/cache_hierarchy/README.md` and `input_files/README.md` for the full
pipeline context) - same file *formats* as `input_files/HOME_cache_output/`,
just with descriptive names instead of the `<app>_run<run>_b<buf>_p<per>_*`
naming convention the scripts use automatically.

## `output/`

- `bc_run0_b8193_p0_total_stats.json` - aggregate L2/L3 hit/miss/writeback
  counters for the `bc` benchmark, produced by
  `event_recorder.StatsRecorder.save_total_stats()` (same format as
  `input_files/HOME_cache_output/bc_run0_b8193_p0_total_stats.json`).
- `example_l3_miss_stats.csv` - per-access records for accesses that reached
  the L3 stage (`Instruction pointer, Access type, Address, Id, Time, RW`,
  virtual addresses) - i.e. the same shape as `*_stats.csv` in
  `src/cache_hierarchy/README.md`. Named for what it actually contains: the
  subset of memory references that missed the private-cache filter and
  therefore represent real last-level-cache traffic (see the "filter
  optimization" note in `src/cache_hierarchy/README.md`).
- `example_additional_ana_out.csv` - the same records after physical-address
  resolution (`scripts/home/miss_rates.py`'s `map_addresses()`), with
  `Physical address, Cache set, Channel, Rank, Bank group, Bank, Row` columns
  added - i.e. the same shape as `*_stats_updated.csv`. "Additional
  analysis" here refers to this address/DRAM-geometry decoding step, useful
  for e.g. checking that accesses are distributed roughly uniformly across
  cache sets and DRAM rows (see `map_addresses()`'s standard-deviation
  printout).
