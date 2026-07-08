# scripts/home/ - orchestration: cache sim -> address resolution -> DRAM input

These scripts run the cache-hierarchy simulator across many
applications/runs, resolve virtual addresses to physical using the captured
pagemaps, compute cache miss rates, and build the input file consumed by the
DRAM contention models.

## Files (in pipeline order)

### `miss_rates.py`

The main orchestrator.

- `run_main_script(source_folder, input_folder, results_folder, runs,
  applications, buffer, period)` - for every app/run/buffer/period
  combination, shells out to `python3 main.py --input <trace> --outfolder
  <results_folder> --filename <app>_run<run>_b<buf>_p<per>` in
  `source_folder` (expected to be `src/cache_hierarchy/`). This is what
  actually runs the cache simulator.
- `parse_miss_rates(results_folder, ...)` - reads each run's
  `*_total_stats.json` (see `src/cache_hierarchy/README.md`) and computes
  per-core L2 miss rates and overall L2/L3 miss rates, writing them to
  `miss_rate_results.txt`.
- `resolve_pagemaps(directory, out_dir, app, run, buffer, period)` - merges
  all `pagemap_info_*` dumps for one run (sorted by modification time, so
  later snapshots override earlier ones for the same virtual address) into a
  single `<app>_run<run>_b<buf>_p<per>_mappings.txt`.
- `pagemapping(...)` - calls `resolve_pagemaps` for every app/run/buffer/
  period combination.
- `get_cache_and_memory_info(virtual_address, physical_address)` - decodes a
  physical address into DRAM channel/rank/bankgroup/bank/row (same
  `address_mapping` scheme as the DRAM models, hard-coded here to
  `"rochrababgco"`) and an L3 cache set index, using the `cache_parameters`/
  `memory_parameters` module-level dicts near the bottom of the file (32MB/
  16-way/64B L3; 4 channels/2 ranks/4 bankgroups/4 banks per group/64K rows/
  1K columns - keep these in sync with `src/cache_hierarchy/config.ini` and
  the DRAM models' `memory_config.ini` if you change the modeled system).
- `map_addresses(csv_filename, mappings_filename, output_filename)` - joins a
  `*_stats.csv` with its `*_mappings.txt` to produce
  `*_stats_updated.csv`, adding physical address, cache set, and
  channel/rank/bankgroup/bank/row columns per access, and prints a standard
  deviation of the cache-set / row distributions (useful as a sanity check
  that addresses are hashing across sets/rows roughly uniformly).
- `phy_address_builder(directory, applications, runs, buffer, period)` -
  calls `map_addresses` for every app/run/buffer/period combination.
- `main()` - runs the whole sequence above (simulate -> miss rates ->
  resolve pagemaps -> build stats_updated.csv). All paths and lists are CLI
  flags: `--source_folder` / `--input_folder` (required), `--results_folder`
  (default: a timestamped folder in the current directory), `--runs`,
  `--applications` (comma-separated, default `miniVite-v3`), `--buffer`,
  `--period` (comma-separated, defaults `8193` / `0`). Run with `--help` for
  the full list.

See `input_files/HOME_cache_output/` for example `*_mappings.txt`,
`*_stats.csv`, `*_stats_updated.csv`, and `*_total_stats.json` files.

### `home_to_dram.py`

Converts a `*_stats.csv` + `*_mappings.txt` pair into the compact input CSV
the DRAM contention models consume.

- `load_page_map` / `convert_virtual_to_physical` - same pagemap lookup as
  `miss_rates.py`, kept as a separate, lighter-weight copy here.
- `generate_dram_input(input_csv, output_csv, page_map, compression_factor)`
  - translates each row's virtual address to physical, converts its
  timestamp from seconds to nanoseconds, applies `compression_factor` (see
  below), and writes `Instruction Pointer, Access Type, Physical Address, ID,
  Time Compressed Timestamp (ns), RW` with `RW` spelled out as `READ`/`WRITE`.
  Rows whose address isn't covered by the pagemap are dropped.
- `process_applications(input_folder, base_output_folder, app_names,
  drop_rates, run_numbers, buffer_size, period)` - drives the above over
  every app/run, writing to a timestamped output folder.

**Compression factor / drop rate**: MemGaze samples memory accesses rather
than recording every one (to keep overhead low), so the recorded trace
covers only a fraction of the application's real memory traffic. The
per-application `drop_rates` dict (percentage of accesses *not* sampled) is
used to compute `compression_factor = 1 - drop_rate/100`, which time-scales
the compressed timestamps so that inter-access timing in the model
approximates what a full (unsampled) trace's timing would look like, rather
than the artificially sparse timing of the raw samples. The drop rates here
are specific to the runs they were measured from - recompute them for your
own traces (e.g. from `perf report`'s total event count vs. the sample count
MemGaze recorded, see `scripts/home/course_sampling.py`) rather than reusing
these numbers.

**CLI flags**: `--input-folder` (required), `--output-folder` (default
`./dram_model_results`), `--apps` (comma-separated, default: the built-in
example list), `--run-numbers`, `--buffer-size`, `--period`, and
`--drop-rate` (apply one rate to every app instead of the built-in per-app
`DEFAULT_DROP_RATES` table). Run with `--help` for the full list.

See `input_files/dram_model/` for example output
(`*_dram_input.csv`), and `src/mem_model_c/README.md` /
`src/memory_model_contention/README.md` for what consumes it.

### `course_sampling.py`

Estimates MemGaze's sampling rate for a set of applications by comparing the
number of samples in a MemGaze trace against the "ground truth" total memory
instruction count reported by `perf record -e mem_inst_retired.any` /
`perf report`. For each application: runs `perf record`, parses the
"Event count (approx.)" from `perf report`, then for every
run/buffer/period combination counts non-discarded samples
(`process_trace_file`, load class != `10`) in the corresponding MemGaze
trace and reports `sample_count`, the perf-derived total, and their ratio -
this ratio is effectively the origin of the per-application `drop_rates`
used in `home_to_dram.py`. Writes `sample_info.txt` (per-run detail) and
`summary.txt` (sample count / perf total / ratio) to `output_folder`.

**CLI flags**: `--input-folder`, `--output-folder` (both required),
`--perf-binary` (default: `perf`, assumes it's on `PATH`), `--runs`,
`--num-threads`, `--buffers`, `--periods`. The `APPLICATIONS` list (each
entry's working directory and CLI args) is configured in-code near the top
of the file rather than via a flag, since each entry is a
`(location, input_command)` pair - edit it directly for your own benchmarks.

### `fine_sampling.py`

Currently empty - present as a placeholder for a finer-grained version of the
sampling-rate analysis above (e.g. per-IP or per-region sampling rates,
rather than one ratio for the whole run).
