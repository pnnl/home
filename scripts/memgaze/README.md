# scripts/memgaze/ - trace collection

Collects a MemGaze memory-access trace for a benchmark, plus a
virtual-to-physical page mapping captured *while the benchmark runs* (so it
reflects whatever physical pages the OS actually backed the process with).
This is the input to everything else in this repository.

## Files

- `memgaze_script.py` - top-level driver. For each application in the
  `APPLICATIONS` dict (name -> `(working_dir, args)`) and each
  run/buffer-size/period combination:
  1. Runs `memgaze-inst` to instrument the binary
     (`./memgaze-inst -o <app>_ls_b<buf>_p<per> -s 1 -f 1 <path>/<app>`).
  2. Calls `run_and_monitor()`, which launches `memgaze-run` (the sampling
     collector) via `subprocess.Popen`, locates the launched process's PID
     with `pgrep`, and starts `pagemap_smap_monitor` (see below, launched
     with `sudo` since `/proc/<pid>/pagemap` requires elevated privileges) to
     capture that process's virtual->physical mappings while it executes.
  3. Runs `memgaze-xtrace` to post-process the raw trace.
  4. Moves the resulting trace directory and pagemap dumps into a
     timestamped results directory.
  Sets `OMP_PROC_BIND` / `OMP_PLACES` / `OMP_NUM_THREADS` before each run for
  reproducible thread pinning.

  **CLI flags**: `--result-path`, `--memgaze-dir`, `--nab-dir`,
  `--fotonik3d-dir`, `--mcf-dir`, `--leela-dir` (all required - working
  directories for the four example benchmarks), `--exp-info`,
  `--buffer-size`, `--num-runs`, `--period`, `--num-threads`,
  `--no-spec-copy`. Run with `--help` for the full list. The `APPLICATIONS`
  dict itself (built by `build_applications()`) stays in-code rather than a
  flag, since each entry is a `(working_dir, args)` pair rather than a
  simple path - edit `build_applications()` to point at your own
  benchmarks/args.

- `pagemap_smap_monitor_error_handing.c` - small C program (build separately;
  no makefile is provided, e.g. `gcc -O2 -o pagemap_smap_monitor
  pagemap_smap_monitor_error_handing.c`) that polls a target PID's
  `/proc/<pid>/smaps_rollup` every `CHECK_INTERVAL` ms and, whenever RSS/PSS/
  SwapPss changes by more than `THRESHOLD` kB, walks `/proc/<pid>/maps` and
  dumps every mapped page's virtual->physical translation (via
  `/proc/<pid>/pagemap`) to a new timestamped output file. Run as
  `sudo ./pagemap_smap_monitor <pid> <output_file_prefix>`; requires root
  because reading physical frame numbers from `/proc/<pid>/pagemap` is a
  privileged operation. Build it for your target Linux machine before
  running `memgaze_script.py` (no compiled binary is checked into this
  repository).

- `memgaze-xtrace-normalize` - Python 2-style script (`#!/usr/bin/python`)
  that post-processes a raw MemGaze trace: it reads the `.binanlys` file
  MemGaze produces (per-IP load class, address offset/scale, symbol
  metadata) plus the traced binary itself (uses `objdump -h` to find the
  `.dyninstInst` section's load address as a base offset), and rewrites the
  raw trace into the normalized
  `TRACE: <IP> <LoadClass/Store> <Addrs> <CPU> <time> <sampleID> <DSO_id>`
  format consumed by `src/cache_hierarchy/main.py`. Also reconstructs
  compressed/delta-encoded consecutive samples (where an IP+5 encodes "same
  IP as previous sample, offset address by `prev_addr * scale`"). Usage:
  `./memgaze-xtrace-normalize <input trace> <binary path> <binanlys file> <output trace>`.
  This is normally invoked internally by `memgaze-xtrace` (part of MemGaze
  itself), not called directly.

## Output

- `<app>-memgaze-trace-b<buf>-p<per>/<app>-memgaze.trace` - the normalized
  trace, in the `TRACE: ...` format above. This is what
  `src/cache_hierarchy/main.py --input` expects (see
  `input_files/memgaze_trace/` for the pagemap half of an example, and
  `scripts/ip_analysis/` for example disassembly/binanlys files from a real
  run).
- `pagemap_info_<app>_<pid>_<date>_<n>` (and `..._swaps` / `..._read_error`
  variants) - raw `<virtual hex> <physical hex>` pairs, one per mapped 4KB
  page, snapshotted at points where memory usage changed noticeably. These
  are later merged (most-recent mapping wins) by
  `scripts/home/miss_rates.py`'s `resolve_pagemaps()` into a single
  `*_mappings.txt` per run.
