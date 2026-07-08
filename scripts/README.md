# scripts/

Glue scripts that stitch the HOME pipeline stages together: collecting
traces, orchestrating the cache-hierarchy simulator across many
applications/runs, converting its output into DRAM-model input, optionally
cross-checking against DRAMSim3, and attributing DRAM latency back to
source-level basic blocks. See the top-level README's "Pipeline stages"
diagram for how these subfolders chain together; each subfolder has its own
README with per-script details.

| Folder | Role | Consumes | Produces |
|---|---|---|---|
| `memgaze/` | Collect raw memory-access traces + virtual->physical page mappings from a running application | A benchmark binary | `*.trace` files, `pagemap_info_*` dumps |
| `home/` | Orchestrate the cache-hierarchy simulator (`src/cache_hierarchy/main.py`) across apps/runs, resolve virtual->physical addresses, compute miss rates, build DRAM-model input | MemGaze traces + pagemaps | `*_stats.csv`, `*_stats_updated.csv`, `*_total_stats.json`, `*_dram_input.csv` |
| `dramsim3/` | Convert HOME's stats/trace output into a DRAMSim3 trace and run it, for cross-checking the HOME DRAM model | `*_stats.csv` + mappings | DRAMSim3 output + parsed summary metrics |
| `ip_analysis/` | Join per-IP DRAM latency (from the contention model) with a disassembly of the traced binary | `out_queue_*.csv` + `objdump` disassembly | Per-basic-block / per-function latency report (stdout) |

## Before running any of these

Every script's input/output paths, application lists, and config files are
command-line flags (run any script with `--help`). The exceptions are
per-application benchmark definitions with more structure than a single path
(working directory + CLI args per app, in `memgaze/memgaze_script.py` and
`home/course_sampling.py`), which stay as in-code configuration - the
per-subfolder READMEs call out exactly what to edit in those two files.
