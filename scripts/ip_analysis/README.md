# scripts/ip_analysis/ - attributing DRAM latency to source code

`ip_bb_analyze.py` answers "which basic blocks / functions in my application
are responsible for the most memory latency?" by joining the per-instruction
DRAM latency the contention model computed (`out_queue_*.csv` from
`src/mem_model_c` or `src/memory_model_contention`) with a disassembly of the
traced binary.

## What it does

1. `parse_disassembly(disasm_file)` - parses `objdump`-style disassembly
   text (function headers like `0000000000001234 <func_name>:` and
   instruction lines like `1234: 89 45 f8  mov ...`) into a list of basic
   blocks, splitting a block whenever it hits a `jmp`/`ret`/`call`. Returns
   `(block_map, functions)` where `functions` maps a function name to the
   list of its block ids.
2. `read_ip_latency(ip_latency_file)` - reads an `out_queue_*.csv` (see
   `src/mem_model_c/README.md`), keying by the raw address in column 0
   (`Physical Address`) and collecting the latency value from column 3
   (`Latency (ns)`).
3. `read_binanlys(binanlys_file)` - reads a MemGaze `.binanlys` file (column
   0: instrumented/compressed IP, column 5: original binary address) to
   build a mapping from the compressed IP space back to real addresses in
   the disassembly, since MemGaze's instrumentation can relocate/duplicate
   code.
4. `map_ips_to_blocks(blocks, ip_latency, ip_mapping)` - for every latency
   sample, look up its original address via `ip_mapping`, then find which
   basic block's `[min_addr, max_addr]` range contains it, accumulating
   latencies per block and per function. Prints any IPs it couldn't map, so
   you can tell if the offset/mapping assumptions don't hold for your binary.
5. `main()` - ties it together and prints:
   - per-block: function name, address range, average latency, IP count
     (optionally with the disassembled instructions themselves, unless
     `--no-source` is passed);
   - per-function aggregation, sorted by total IPs mapped (unless
     `--no-function-summary` is passed);
   - a final summary (total blocks/functions hit).

## Running it

```
python3 ip_bb_analyze.py --disasm-file <objdump output> \
    --ip-latency-file <out_queue_app_run.csv> --binanlys-file <app.binanlys>
```

- **Disassembly**: generate with `objdump -d <binary>` (or similar) and pass
  it as `--disasm-file`.
- **`.binanlys` file**: produced by MemGaze during instrumentation, alongside
  the trace.
- **Latency CSV**: `out_queue_<app>_<run>.csv` from either DRAM contention
  model implementation, passed as `--ip-latency-file`.

Run with `--help` for the full flag list (`--no-source`,
`--no-function-summary`).

## Fixed bug: latency column index

An earlier revision of this script read `parts[5]` from the latency CSV
expecting the `Latency (ns)` value, but in the current `out_queue_*.csv`
column order (see `model_contention_with_queue`'s `results` dict in either
DRAM model implementation) column 5 is `Operation` (the string
`READ`/`WRITE`), not latency - `Latency (ns)` is actually column 3.
`float(parts[5])` on an `Operation` string raised `ValueError`, which was
silently caught, so every row was dropped and the script reported zero hits
instead of raising an error. This is now fixed (`read_ip_latency` reads
`parts[3]`).

## Other files in this folder

The remaining files (`disasm_sw4lite.txt`, `disasm_sw4lite-memgaze.txt`,
`sw4lite-memgaze.binanlys`, `out_queue_sw4lite_0.csv`, and the various
`out*.txt` files) are example inputs/captured stdout from a real run of this
script against the `sw4lite` benchmark - useful as a reference for the exact
file formats above, and for the shape of this script's console output. Note
that the large ones (`disasm_sw4lite.txt`, `disasm_sw4lite-memgaze.txt`,
`out.txt`, `out1.txt`, `out_queue_sw4lite_0.csv`) were truncated to their
first ~2000 lines for this repository, so they illustrate the format but
won't reproduce the exact hit counts of a full run.
