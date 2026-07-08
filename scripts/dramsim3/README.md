# scripts/dramsim3/ - cross-checking against DRAMSim3

`home_to_dramsim3.py` converts HOME's cache-hierarchy output into a trace
DRAMSim3 (a cycle-accurate, third-party DRAM simulator) understands, runs it,
and parses its summary metrics. This exists to validate HOME's fast interval
DRAM model (`src/mem_model_c`, `src/memory_model_contention`) against a
cycle-accurate reference, not as part of the normal HOME pipeline - skip this
folder if you just want HOME's own results.

## What it does

1. `load_page_map` / `convert_virtual_to_physical` - resolve a `*_stats.csv`
   row's virtual address to physical, same as elsewhere in the pipeline.
2. `convert_stats_to_dramsim(input_csv, output_file, page_map)` /
   `time_compression(input_csv, output_file, drop_percentage, page_map)` -
   write a plain-text DRAMSim3 trace: one line per access,
   `0x<physical_addr> READ|WRITE <timestamp>`. `time_compression` additionally
   scales the timestamp by `1 - drop_percentage/100` (see
   `scripts/home/home_to_dram.py`'s README section on drop rates for why),
   and further divides by the DRAM clock period (hard-coded `0.63` ns/cycle)
   to convert nanoseconds to clock cycles, since DRAMSim3 traces are
   specified in cycles rather than nanoseconds.
3. `get_last_timestamp_from_trace` - reads the last line's timestamp, used to
   tell DRAMSim3 how many cycles to simulate (`-c <last_timestamp>`).
4. `run_dramsim3_with_trace(dramsim3_exec, config_file, trace_file,
   output_dir, last_timestamp)` - shells out to the DRAMSim3 binary.
5. `parse_metrics(dramsim3_txt_file)` - regex-extracts
   `average_read_latency`, `average_interarrival`, and `average_bandwidth`
   from DRAMSim3's text output.
6. `process_applications(...)` - drives steps 1-5 over every
   application/run, writing a `summary.txt` with one block of metrics per
   app/run.

## Before you run this

Requires a working DRAMSim3 build and a DDR4/DDR5 config file matching the
geometry you want to compare against.

**CLI flags**: `--input-folder` (HOME's `*_stats.csv`/`*_mappings.txt`
output), `--dramsim3-exec`, `--config-file` (all required), `--output-folder`
(default `./dramsim3_results`), `--apps` (comma-separated, default: the
built-in example list), `--run-numbers`, `--buffer-size`, `--period`,
`--no-time-compression` (disable drop-rate time compression), and
`--drop-rate` (apply one rate to every app instead of the built-in per-app
`DEFAULT_DROP_RATES` table - same caveat as in `scripts/home/home_to_dram.py`:
these example drop rates were measured for specific past runs, recompute
your own). Run with `--help` for the full list.
