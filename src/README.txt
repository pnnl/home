# HOME src instructions

This folder contains the two simulation stages of HOME: the cache hierarchy
simulator and the DRAM contention model (in two parallel implementations).
See the top-level README.md for how these fit into the overall pipeline
(trace collection -> cache simulation -> address resolution -> DRAM model).

## Subfolders

- `cache_hierarchy/` - trace-driven, event-ordered cache hierarchy simulator
  (private L2 "filter" cache per core + shared L3, with an optional MESI
  directory for coherence). Entry point: `main.py`. See
  `cache_hierarchy/README.md`.

- `memory_model_contention/` - the verified Python reference implementation
  of the DRAM contention model (`contention_model_fin_m1_m2.py`), covering
  both Model 1 (unconstrained queueing) and Model 2 (bounded queue, for
  comparison against DRAMSim3). See `memory_model_contention/README.md`.

- `mem_model_c/` - a C++17 port of the same DRAM contention model, built
  with `make`. This is the fast path referenced in the paper: it runs the
  same interval-based (non-cycle-accurate) analytical model as the Python
  version, just compiled, so large traces process much faster. See
  `mem_model_c/README.md`.

## Which implementation should I use?

- Want to just run the model on a trace as fast as possible: use
  `mem_model_c/` (compile with `make`, run `./dram_simulator`).
- Want to read or modify the model logic, or don't want to compile C++: use
  `memory_model_contention/contention_model_fin_m1_m2.py`.

Both implementations decode DRAM channel/rank/bankgroup/bank/row from a
physical address the same way (`decode_address`, configurable via the
`address_mapping` string, default `"rochrababgco"`), compute a per-access
service time from JEDEC-style timing parameters
(`memory_config.ini`), and expose two modes:

- `model_contention` / `access` (Model 1) - back-to-back service time per
  access with no queuing (upper bound on throughput, lower bound on
  latency).
- `model_contention_with_queue` / `access_queue` (Model 2) - adds a bounded
  per-channel transaction queue and per-bank command queue (FIFO,
  configurable depth) to model queuing/back-pressure effects, mirroring
  DRAMSim3's queueing semantics for correctness comparisons (see
  `scripts/dramsim3/`).

Both implementations take their input/output paths, application list, and
config file as command-line arguments (run either with `--help` for the
full list) rather than hard-coded paths.
