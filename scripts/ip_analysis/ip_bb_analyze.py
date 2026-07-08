'''
Attributes per-instruction DRAM latency (from an out_queue_*.csv produced by the DRAM
contention model) to source-level basic blocks and functions, by parsing an objdump
disassembly of the traced binary and resolving MemGaze's instrumented/compressed
instruction pointers back to real addresses via a .binanlys file. See
scripts/ip_analysis/README.md.
'''

import re
import csv
import argparse
from collections import defaultdict


def parse_disassembly(disasm_file):
    """
    Parses the disassembly file and returns a list of basic blocks and a dict mapping function names
    to lists of block IDs.
    Each block: (block_id, func_name, block_instructions)
    """
    with open(disasm_file, 'r') as f:
        lines = f.readlines()
    functions = {}
    current_func = None
    current_block = []
    block_id = 0
    block_map = []
    for line in lines:
        line = line.rstrip()
        func_match = re.match(r'^([0-9a-f]+)\s+<(.+)>:$', line)
        inst_match = re.match(r'^\s*([0-9a-f]+):\s+(.*)$', line)
        if func_match:
            if current_func is not None and current_block:
                block_map.append((block_id, current_func, current_block))
                functions[current_func].append(block_id)
                block_id += 1
                current_block = []
            current_func = func_match.group(2)
            functions[current_func] = []
            continue
        if inst_match:
            addr = int(inst_match.group(1), 16)
            line_text = line.strip()
            current_block.append((addr, line_text))
            # Block ends at control transfer instructions
            if any(kw in line_text for kw in ['jmp', 'ret', 'call']):
                block_map.append((block_id, current_func, current_block))
                functions[current_func].append(block_id)
                block_id += 1
                current_block = []
    if current_block and current_func:
        block_map.append((block_id, current_func, current_block))
        functions[current_func].append(block_id)
    return block_map, functions

def read_ip_latency(ip_latency_file):
    """
    Reads the IP latency CSV file (an out_queue_*.csv produced by either DRAM contention
    model implementation).
    Returns: {mapped_ip (int): [latency, latency, ...], ...}
    """
    ip_latency = defaultdict(list)
    with open(ip_latency_file, 'r') as f:
        reader = csv.reader(f)
        next(reader, None)  # Skip header
        for parts in reader:
            if not parts or len(parts) < 6 or not parts[0].strip():
                continue
            try:
                # Remove 0x if present, convert to int
                ip = int(parts[0].strip().replace('0x', ''), 16)
                # Column order (see src/mem_model_c or src/memory_model_contention):
                # Physical Address, Input Timestamp, Output Timestamp, Latency (ns),
                # Accepted into Queue, Operation, ... - latency is column 3.
                latency = float(parts[3].strip())
                ip_latency[ip].append(latency)
            except ValueError:
                continue
    return ip_latency

def read_binanlys(binanlys_file):
    """
    Reads binanlys file and returns a mapping:
        {mapped_ip (int, col0): final_addr (int, col5)}
    """
    ip_mapping = {}
    with open(binanlys_file, 'r') as f:
        for line in f:
            parts = line.strip().split()
            if len(parts) < 6:
                continue
            # mapped_ip (col 0), final_addr (col 5)
            # Accept addresses with or without 0x
            try:
                mapped_ip_str = parts[0]
                mapped_ip = int(mapped_ip_str.replace('0x',''), 16)
                final_addr_str = parts[5]
                final_addr = int(final_addr_str.replace('0x',''), 16)
                ip_mapping[mapped_ip] = final_addr
            except Exception:
                continue
    return ip_mapping

def map_ips_to_blocks(blocks, ip_latency, ip_mapping):
    """
    For each mapped IP (from latency), look up the final address (binanlys col5),
    and map that to the correct basic block.
    Returns stats about block and function hits/latency.
    """
    block_latencies = defaultdict(list)
    block_hits = defaultdict(int)
    function_blocks = set()
    function_hits = defaultdict(int)
    unmapped_ips = []

    # Precompute block address ranges for fast lookup
    block_ranges = []
    for block_id, func_name, block in blocks:
        if block:
            addrs = [inst[0] for inst in block]
            block_ranges.append((block_id, func_name, min(addrs), max(addrs)))

    for mapped_ip, latencies in ip_latency.items():
        final_addr = ip_mapping.get(mapped_ip)
        if final_addr is None:
            unmapped_ips.append(mapped_ip)
            continue
        found = False
        for block_id, func_name, addr_min, addr_max in block_ranges:
            if addr_min <= final_addr <= addr_max:
                block_latencies[block_id].extend(latencies)
                block_hits[block_id] += len(latencies)
                function_blocks.add(func_name)
                function_hits[func_name] += len(latencies)
                found = True
                break
        if not found:
            unmapped_ips.append(mapped_ip)

    if unmapped_ips:
        print("\nWarning: The following mapped IPs were not mapped to any block (showing first 30):")
        for ip in unmapped_ips[:30]:
            print(f"  0x{ip:x}")

    return block_latencies, block_hits, function_blocks, function_hits

def calculate_average(latencies):
    return sum(latencies) / len(latencies) if latencies else 0.0


def main(disasm_file, ip_latency_file, binanlys_file, source_code_print, function_aggregation):
    blocks, functions = parse_disassembly(disasm_file)
    ip_latency = read_ip_latency(ip_latency_file)
    ip_mapping = read_binanlys(binanlys_file)
    block_latencies, block_hits, function_blocks, function_hits = map_ips_to_blocks(blocks, ip_latency, ip_mapping)

    print("\nBasic Block Latency Summary:")
    for block_id, func_name, block in blocks:
        count_ips = block_hits.get(block_id, 0)
        if count_ips > 0:
            latencies = block_latencies.get(block_id, [])
            average_latency = calculate_average(latencies)
            addr_min = min(addr for addr, _ in block)
            addr_max = max(addr for addr, _ in block)
            print(f"\n Block {block_id} | Function: {func_name} | Range: 0x{addr_min:x} - 0x{addr_max:x} | Avg Latency: {average_latency:.2f} ns | IP Count: {count_ips}")
            if source_code_print:
                for addr, line in block:
                    print(f"  {line}")

    if function_aggregation:
        print("\nFunction-Level Aggregation (Total IPs Mapped, Avg Latency):")
        for func, total_ips in sorted(function_hits.items(), key=lambda x: -x[1]):
            # Gather all latencies for this function's blocks
            func_latencies = []
            for block_id in functions.get(func, []):
                func_latencies.extend(block_latencies.get(block_id, []))
            avg_latency = calculate_average(func_latencies) if func_latencies else 0.0
            print(f" Function '{func}': Total IPs = {total_ips} | Avg Latency = {avg_latency:.2f} ns")

    print("\nSummary:")
    print(f"Total Blocks hit: {len(block_hits)}")
    print(f"Total Functions hit: {len(function_blocks)}")


def parse_args():
    parser = argparse.ArgumentParser(
        description="Attribute per-IP DRAM latency to source-level basic blocks/functions.")
    parser.add_argument('--disasm-file', type=str, required=True,
                        help='objdump-style disassembly of the traced binary (e.g. from `objdump -d <binary>`).')
    parser.add_argument('--ip-latency-file', type=str, required=True,
                        help='out_queue_<app>_<run>.csv produced by the DRAM contention model.')
    parser.add_argument('--binanlys-file', type=str, required=True,
                        help='MemGaze .binanlys file produced alongside the trace during instrumentation.')
    parser.add_argument('--no-source', action='store_true',
                        help="Don't print each basic block's disassembled instructions (summary only).")
    parser.add_argument('--no-function-summary', action='store_true',
                        help="Don't print the function-level aggregation.")
    return parser.parse_args()


if __name__ == "__main__":
    args = parse_args()
    main(args.disasm_file, args.ip_latency_file, args.binanlys_file,
         source_code_print=not args.no_source, function_aggregation=not args.no_function_summary)
