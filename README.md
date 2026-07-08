# HOME: A Hierarchy-Oriented Memory Evaluation Framework for Fast Contention Analysis

HOME is a trace-driven memory-system evaluation pipeline: it takes hardware
sampled memory-access traces from a real application run, replays them through
a configurable cache hierarchy, and then feeds the resulting last-level-cache
misses into a fast, interval-based (non-cycle-accurate) DRAM contention model.
This lets you estimate cache miss rates, DRAM row-buffer locality/bank-level
parallelism, and per-instruction memory latency for an application without
running a slow cycle-accurate full-system simulator.

Full methodology and evaluation are described in the paper:
https://doi.org/10.1145/3767110.3767123

If you plan to use this work, please cite the paper: Gajaria, Dhruv, and Andrés Márquez. "HOME: A Hierarchy-Oriented Memory Evaluation Framework for Fast Contention Analysis." Proceedings of the International Symposium on Memory Systems. 2025.

If you only want to know "where do I start reading code", jump to
[Pipeline stages](#pipeline-stages) below and follow the linked per-folder
READMEs.

## Repository layout

```
HOME_release/
├── src/                        Core simulators (see src/README.txt)
│   ├── cache_hierarchy/        Trace-driven cache hierarchy simulator (Python)
│   ├── mem_model_c/            DRAM contention model, C++ port (fast)
│   └── memory_model_contention/  DRAM contention model, Python (verified reference)
├── scripts/                    Glue scripts that stitch pipeline stages together
│   ├── memgaze/                Trace collection (MemGaze) + virtual->physical address capture
│   ├── home/                   HOME orchestration: run cache sim, resolve addresses, build DRAM input
│   ├── dramsim3/                Bridge to run the same traces through DRAMSim3 for validation
│   └── ip_analysis/             Map DRAM latency back to source-level basic blocks
├── input_files/                 Small example inputs/intermediate files for each stage
├── sample/output/                Small example outputs for the cache-hierarchy stage
├── smoke_test.py                 End-to-end validation harness against the bundled example data
└── requirements.txt               Python dependencies (pandas, numpy)
```

Every one of these directories has its own `README` with details specific to
the files in it - this file only covers how they connect.

## Pipeline stages

```
 1. Trace collection (MemGaze)                scripts/memgaze/
       │  raw *.trace (IP, load class, vaddr, cpu, time, sample id, dso id)
       │  + pagemap capture (vaddr -> physical page)
       ▼
 2. Cache hierarchy simulation                 src/cache_hierarchy/
       │  main.py replays the trace through private-L2 filter + shared L3 (+MESI directory)
       │  -> *_stats.csv (per-access record) + *_total_stats.json (hit/miss/writeback counts)
       ▼
 3. Address resolution / miss-rate analysis     scripts/home/miss_rates.py
       │  resolves pagemap dumps -> *_mappings.txt
       │  joins stats.csv + mappings.txt -> *_stats_updated.csv (adds physical addr, DRAM
       │  channel/rank/bankgroup/bank/row + cache set, using the "rochrababgco" address map)
       ▼
 4. DRAM input construction                     scripts/home/home_to_dram.py
       │  -> *_dram_input.csv (physical address, timestamp in ns, READ/WRITE)
       ▼
 5a. HOME interval DRAM contention model         src/mem_model_c/ (fast, C++)
     (same model also exists in Python as the     src/memory_model_contention/ (verified reference)
      verified reference implementation)
       │  -> results_*.csv / out_queue_*.csv (per-access latency) + summary.txt
       ▼
 5b. (optional) DRAMSim3 cross-check              scripts/dramsim3/home_to_dramsim3.py
       │  runs the same trace through the cycle-accurate DRAMSim3 simulator
       ▼
 6. IP / basic-block latency attribution          scripts/ip_analysis/ip_bb_analyze.py
        joins per-IP DRAM latency (step 5) with a disassembly of the binary to show which
        basic blocks / functions are responsible for the most memory latency
```

`input_files/` and `sample/output/` contain small, real example files for
steps 2-5 above, so you can see the exact format expected/produced at each
stage without having to run the whole pipeline yourself first.

## Why an "interval" DRAM model instead of cycle-accurate simulation?

Cycle-accurate DRAM simulators (e.g. DRAMSim3, used in step 5b purely as a
cross-check) step through the memory system one clock cycle at a time, which
is accurate but slow. The models in `src/mem_model_c` and
`src/memory_model_contention` instead compute, per memory access, the
*interval* of time a request occupies a DRAM bank/rank/channel analytically
from JEDEC timing parameters (`tRCD`, `tRP`, `tRAS`, `CL`, `tCCD_S/L`,
`tRRD_S/L`, `tRTRS`, ...), using row-buffer hit/miss state and per-bank/rank
"busy until" timestamps instead of simulating every cycle. This produces the
same latency/bandwidth/row-buffer-locality/bank-level-parallelism statistics
much faster, which is what makes it practical to sweep many
applications/configurations. See the paper linked above for the accuracy
evaluation against DRAMSim3.

## Trace format primer

MemGaze traces (and the `*_stats.csv` files derived from them) share a common
record shape:

```
<Instruction Pointer> <Load Class> <Address> <CPU/Thread id> <Timestamp> [sample id] [DSO id]
```

- **Load Class**: `0`/`1`/`2` = load (constant/strided/irregular stride
  respectively), `90` = store, `10` = a discarded/invalid sample (dropped
  before it reaches the cache simulator).
- **RW** (in the derived CSVs): `1` = read, `0` = write.
- Addresses are virtual until step 3 resolves them to physical using the
  captured pagemap; DRAM channel/rank/bankgroup/bank/row are then decoded from
  the physical address using the configurable field ordering string (default
  `"rochrababgco"` = row, channel, rank, bankgroup, column, from MSB to LSB in
  pairs - see `decode_address()` in any of the DRAM model implementations).

## Quickstart / validating your setup

After `pip install -r requirements.txt` and building `src/mem_model_c`
(`make -C src/mem_model_c`), run:

```
python3 smoke_test.py
```

This exercises steps 4-6 of the pipeline above (DRAM input construction,
both DRAM contention model implementations, and IP latency attribution)
end-to-end against the small example files already bundled in
`input_files/` and `scripts/ip_analysis/`, and reports pass/fail per stage.
It does not cover trace collection (step 1) or the cache hierarchy simulator
(step 2), since no example MemGaze trace file ships with this repo - see
`input_files/README.md`.

## Before you run this on your own machine

This code was developed on an internal PNNL cluster. Every script now
exposes its input/output paths, application lists, and config files as
command-line flags (run any script with `--help`) - the few exceptions are
per-application benchmark definitions (working directory + command-line args
per app, e.g. in `scripts/memgaze/memgaze_script.py` and
`scripts/home/course_sampling.py`), which stay as in-code configuration since
each entry is more than a single path; edit those directly to point at your
own benchmarks. The per-folder READMEs document each script's flags and any
in-code configuration you need to edit.

## Requirements

- Python 3 with `pandas` and `numpy` (`pip install -r requirements.txt`; used
  by the DRAM contention models and the analysis scripts).
- A C++17 compiler (`g++`) if you want to build the fast DRAM model in
  `src/mem_model_c` (`make` there).
- MemGaze (the Intel-PT-based memory-sampling tracer this pipeline consumes
  traces from) and a Linux kernel with Intel PT support, if you want to
  collect your own traces (step 1) rather than using the example traces in
  `input_files/`.
- (Optional) [DRAMSim3](https://github.com/umd-memsys/DRAMSim3) if you want to
  cross-check the HOME DRAM model against a cycle-accurate simulator (step 5b).

## License

Copyright ((c)) 2025, Battelle Memorial Institute

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the
   distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.


*** Disclaimer ***

This material was prepared as an account of work sponsored by an
agency of the United States Government.  Neither the United States
Government nor the United States Department of Energy, nor Battelle,
nor any of their employees, nor any jurisdiction or organization that
has cooperated in the development of these materials, makes any
warranty, express or implied, or assumes any legal liability or
responsibility for the accuracy, completeness, or usefulness or any
information, apparatus, product, software, or process disclosed, or
represents that its use would not infringe privately owned rights.

Reference herein to any specific commercial product, process, or
service by trade name, trademark, manufacturer, or otherwise does not
necessarily constitute or imply its endorsement, recommendation, or
favoring by the United States Government or any agency thereof, or
Battelle Memorial Institute. The views and opinions of authors
expressed herein do not necessarily state or reflect those of the
United States Government or any agency thereof.

                PACIFIC NORTHWEST NATIONAL LABORATORY
                             operated by
                               BATTELLE
                               for the
                  UNITED STATES DEPARTMENT OF ENERGY
                   under Contract DE-AC05-76RL01830

