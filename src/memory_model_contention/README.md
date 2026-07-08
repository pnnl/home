# DRAM contention model (Python, verified reference)

This is the verified Python reference implementation of HOME's interval-based DRAM
contention model - the same model that's ported to C++ in `../mem_model_c/` for speed.
Use this version when you want to read or modify the model's logic, or when a Python
runtime is more convenient than compiling C++.

See the top-level README's "Why an interval model" section for the modeling approach
(analytical per-access service time from JEDEC timing parameters, rather than
cycle-by-cycle simulation).

The file implements two models, both against the same `DRAM` class:

- **Model 1** (`model_contention` / `DRAM.access`) - unconstrained, infinite-queue: every
  access is issued back-to-back and serviced as soon as its target bank is free. No
  request is ever dropped or delayed by queue capacity.
- **Model 2** (`model_contention_with_queue` / `DRAM.access_queue`) - bounded-queue: a
  per-channel transaction queue and per-bank command queue (FIFO, depths from
  `memory_config.ini`), mirroring DRAMSim3's queueing semantics so it can be directly
  compared against DRAMSim3 for correctness validation (see `scripts/dramsim3/`).

## Running it

```
python3 contention_model_fin_m1_m2.py --input-folder <dir with *_dram_input.csv> \
    --output-folder <output dir> --config memory_config.ini --apps bc,bfs,cc --runs 0
```

All paths are CLI flags with sensible defaults (current directory for input,
`./dram_model_results` for output, `memory_config.ini` for config) - run `--help` for the
full list. Pass `--no-write-files` to only compute timing/summary stats without writing
the (potentially large) per-access `results_*.csv` / `out_queue_*.csv` files.

`main(...)` drives everything: for each app/run, it loads `--config`, reads
`<app>_run<run>_dram_input.csv` from `--input-folder`, runs both Model 1 and Model 2, and
writes a timestamped output folder with per-run CSVs, `execution_times.csv`, and
`summary.txt`. Missing input files are skipped with a message rather than crashing the
batch; a per-run exception is caught and logged so the rest of the batch still completes.

## `DRAM` class

- `decode_address(physical_address)` - splits a physical address into
  `(channel, rank, bank_group, bank, row)` according to the `address_mapping` string from
  `memory_config.ini` (default `"rochrababgco"`).
- `access(...)` / `access_queue(...)` - advance one request through the model (Model 1 /
  Model 2 respectively): determine row hit/miss against the bank's currently open row,
  compute service time (`calculate_service_time`), and update the relevant
  bank/rank/channel "busy until" timestamps. `access_queue` is the version used by the
  queueing model, where the previous busy-until time is passed in explicitly rather than
  read from shared state.
- `calculate_service_time(...)` - the timing formula: `CL`/`tRTP`/`CWL`/`tWR` on a row
  hit, plus `tRCD`+`tRP` (if switching rows) on a row miss, plus a
  same-bank-group (`tCCD_L`) vs different-bank-group (`tCCD_S`) penalty, plus a
  rank-switch penalty (`tRTRS`). The read/write branch compares `operation == 'READ'`
  (uppercase) - this must match the case used by `scripts/home/home_to_dram.py`'s output
  and the C++ port; do not lowercase this comparison (see "A note on the deleted timed
  variant" below).
- `get_statistics(...)` - aggregates row buffer locality (hit ratio), bank level
  parallelism (average number of simultaneously busy banks), and simulated vs.
  input-timestamp bandwidth.

## Config

`memory_config.ini` (`[MemoryParameters]`): channel/rank/bankgroup/bank/row/column
counts, transaction and command queue depths, and JEDEC timing in cycles (`tCK`, `CL`,
`tRCD`, `tRP`, `tRAS`, `tWR`, `tRTP`, `CWL`, `tCCD_S`, `tCCD_L`, `tRRD_S`, `tRRD_L`,
`tRTRS`), plus `address_mapping`. This mirrors `../mem_model_c/memory_config.ini` - keep
both in sync if you change timing parameters, unless you specifically want the two
implementations to model different configurations.

## Outputs

`results_<app>_<run>.csv` (Model 1), `out_queue_<app>_<run>.csv` (Model 2),
`execution_times.csv`, and `summary.txt`, all under a timestamped subfolder of
`--output-folder`.

## A note on the deleted timed variant

An earlier copy of this file (`contention_model_fin_m1_m2_time.py`) added wall-clock
timing instrumentation but introduced a case-sensitivity bug in
`calculate_service_time()`: it compared `operation == 'read'` (lowercase) instead of
`'READ'`. Since the actual data is always uppercase (`READ`/`WRITE`), that comparison
never matched, so every access was silently timed using the write-latency branch
(`CWL+tWR`) regardless of whether it was actually a read or a write - meaning that file's
read/write latency breakdown was wrong. This file (verified correct, using `'READ'`
uppercase, matching the C++ port) is the sole surviving/canonical implementation; the
useful parts of the timed file that weren't affected by the bug (timing instrumentation,
missing-file handling, per-run error isolation, `write_files` toggle) have been folded in
here.
