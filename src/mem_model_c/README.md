# DRAM contention model (C++)

Fast C++17 port of HOME's interval-based DRAM contention model. It reads a
`*_dram_input.csv` (produced by `scripts/home/home_to_dram.py`, see
`input_files/dram_model/` for examples) and, for every access, computes DRAM
timing analytically from JEDEC-style parameters instead of simulating every
clock cycle - see the top-level README's "Why an interval model" section for
why this is fast without being cycle-accurate.

This is a port of `../memory_model_contention/contention_model_fin_m1_m2.py`'s
model logic (including its verified `operation == "READ"` uppercase
comparison in `calculate_service_time` - do not lowercase this); if you need
to change the model's behavior, change it in both places (or treat the
Python version as the reference and re-port).

## Build & run

```
make                                          # builds ./dram_simulator
./dram_simulator --input-dir <dir with *_dram_input.csv> [options]
make debug                                    # unoptimized build with symbols, for use with gdb
```

Options (see `usage.txt` / `--help`):

```
--input-dir <dir>    Folder containing <app>_run<run>_dram_input.csv files (default: .)
--config <file>      Path to memory_config.ini (default: memory_config.ini)
--apps <a,b,c>       Comma-separated application names (default: built-in example list)
--runs <0,1,2>       Comma-separated run numbers (default: 0)
--output <dir>       Base output directory (default: ./dram_model_results)
--no-files-only      Run only the "no file writing" pass (skip CSV output, timing only)
--files-only         Run only the "with file writing" pass
--contention-only    Run only Model 1 (model_contention, unconstrained)
--queue-only         Run only Model 2 (model_contention_with_queue, bounded queue)
```

With no options besides `--input-dir`, it runs both the with-files and
without-files passes, and both models, over the built-in example app list, so
you get both a fast timing-only run and a run that also emits per-access
CSVs. It expects one `<app>_run<run>_dram_input.csv` per application/run
under `--input-dir` (see `scripts/home/home_to_dram.py`'s output naming).

`memory_config.ini` sets the DRAM geometry and timing (channels, ranks,
bankgroups, banks per group, rows, columns, transaction/command queue depths,
and the JEDEC `tCK`/`CL`/`tRCD`/.../`address_mapping` timing parameters) -
this is what actually parameterizes the model; `--apps`/`--runs` only control
which trace files the driver loop processes.

## Files

- `dram_simulator.h` / `dram_simulator.cpp` - the `DRAMSimulator` class:
  address decoding (`decode_address`), per-access service-time calculation
  (`calculate_service_time`, from `tCK`/`CL`/`tRCD`/`tRP`/`tRAS`/`tWR`/
  `tRTP`/`CWL`/`tCCD_S`/`tCCD_L`/`tRRD_S`/`tRRD_L`/`tRTRS`), the two
  simulation entry points (`model_contention`, `model_contention_with_queue`),
  and statistics (`get_statistics`: row buffer locality, bank-level
  parallelism, simulated bandwidth, average latency).
- `main.cpp` - CLI driver: parses flags, loads the config file, iterates over
  the application/run list, and writes `results_*.csv`, `out_queue_*.csv`,
  `execution_times.csv`, and `summary.txt` per run (same output shape as the
  Python version, so downstream scripts like
  `scripts/ip_analysis/ip_bb_analyze.py` work against either).
- `makefile` - `g++ -std=c++17 -O3` build; `make debug` swaps in `-O0 -g`.
- `memory_config.ini` - DRAM geometry/timing parameters (`[MemoryParameters]`
  section) - see `mem_model_c`'s copy vs `memory_model_contention`'s copy if
  you change one, keep the other in sync unless you intend them to diverge.
- `usage.txt` - quick command reference (mirrored above).

## Output files

- `results_<app>_<run>.csv` - per-access latency from Model 1
  (`model_contention`): IP, access type, physical address, id, timestamp, RW,
  service latency, row hit/miss, decoded channel/rank/bankgroup/bank/row.
- `out_queue_<app>_<run>.csv` - per-access latency from Model 2
  (`model_contention_with_queue`), including queue depths observed at issue
  and completion time - this is the file
  `scripts/ip_analysis/ip_bb_analyze.py` reads to attribute latency to IPs.
- `execution_times.csv` - wall-clock time taken per app/run/model, appended
  across runs (one row per invocation).
- `summary.txt` - human-readable per-run summary (latencies, row buffer
  locality, bank-level parallelism, simulated bandwidth).

## Fixed bug: CRLF line endings silently mistimed every access

`read_input_file()` read each line with `std::getline(file, line)` without
stripping a trailing `\r`. Python's `csv` module (used by
`scripts/home/home_to_dram.py` to write `*_dram_input.csv`) writes `\r\n`
line endings by default per RFC4180, so the last field on every line (`RW`)
silently kept a trailing `\r` and never compared equal to `"READ"` in
`calculate_service_time()` - meaning **every access was timed as a write
(`CWL+tWR`) regardless of whether it was actually a read**, and the
`model_contention` read/write latency breakdown was always wrong (0 ns
average read latency). This is now fixed by trimming a trailing `\r` from
each line before parsing. If you're comparing against results generated
before this fix, regenerate them - the previous read/write latency split was
not meaningful.
