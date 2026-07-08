'''
Converts a *_stats.csv + *_mappings.txt pair (from scripts/home/miss_rates.py /
src/cache_hierarchy) into the compact *_dram_input.csv format the DRAM contention models
consume (src/mem_model_c, src/memory_model_contention). See scripts/home/README.md for
the "compression factor / drop rate" explanation of why timestamps get scaled here.
'''

import os
import csv
import argparse
from datetime import datetime

# Per-application MemGaze drop rates (percentage of accesses NOT sampled), used to
# time-scale timestamps so inter-access timing approximates a full (unsampled) trace.
# Recompute these for your own traces (see scripts/home/course_sampling.py) rather than
# reusing these example values - --drop-rate overrides this default for every app.
DEFAULT_DROP_RATES = {
    "bc": 97.95, "bfs": 98.34, "cc": 98.33, "pr": 98.39, "sssp": 99.11, "tc": 98.9,
    "cc_sv": 98.09, "pr_spmv": 98.41, "bt.A.x": 99.66, "cg.B.x": 99.96, "ep.C.x": 98.80,
    "ft.B.x": 98.67, "is.C.x": 96.205, "lu.A.x": 98.429, "mg.C.x": 99.28, "sp.B.x": 99.93,
    "miniVite-v1": 99.59, "miniVite-v2": 98.98, "miniVite-v3": 99.37, "miniVite-v4": 99.49,
    "amg": 99.841, "sw4lite": 99.9
}

DEFAULT_APPS = list(DEFAULT_DROP_RATES.keys())

def load_page_map(page_map_file):
    page_map = {}
    with open(page_map_file, 'r') as infile:
        for line in infile:
            virtual, physical = line.strip().split()
            page_map[int(virtual, 16) // 4096] = int(physical, 16)
    return page_map

def convert_virtual_to_physical(virtual_address, page_map, page_size=4096):
    page_number = virtual_address // page_size
    offset = virtual_address % page_size
    if page_number not in page_map:
        return None
    physical_address_base = page_map[page_number]
    physical_address = physical_address_base + offset
    return physical_address

def generate_dram_input(input_csv, output_csv, page_map, compression_factor, page_size=4096):
    '''Translates each stats.csv row's virtual address to physical, converts its timestamp
    from seconds to (compression_factor-scaled) nanoseconds, and writes it in the DRAM
    model's input format. Rows whose page isn't in page_map (not captured by the pagemap
    monitor) are dropped rather than guessed.'''
    with open(input_csv, 'r') as infile, open(output_csv, 'w', newline='') as outfile:
        reader = csv.reader(infile)
        writer = csv.writer(outfile)

        writer.writerow([
            "Instruction Pointer", "Access Type", "Physical Address",
            "ID", "Time Compressed Timestamp (ns)", "RW"
        ])

        next(reader)  # Skip the header
        for row in reader:
            instruction_pointer = row[0]
            access_type = row[1]
            virtual_address = int(row[2], 16)
            process_id = row[3]
            time_seconds = float(row[4])
            rw_flag = row[5]

            physical_address = convert_virtual_to_physical(virtual_address, page_map, page_size)
            if physical_address is None:
                continue

            compressed_time_ns = int((time_seconds * 1e9) * compression_factor)
            rw_operation = "READ" if rw_flag == '1' else "WRITE"

            writer.writerow([
                instruction_pointer, access_type, f"0x{physical_address:x}",
                process_id, compressed_time_ns, rw_operation
            ])

def process_applications(input_folder, base_output_folder, app_names, drop_rates, run_numbers, buffer_size, period):
    timestamp = datetime.now().strftime('%Y%m%d_%H%M%S')
    output_folder = os.path.join(base_output_folder, timestamp)
    os.makedirs(output_folder, exist_ok=True)

    for app_name in app_names:
        drop_rate = drop_rates.get(app_name, 0)
        compression_factor = 1 - (drop_rate / 100)

        for run_number in range(run_numbers):
            stats_file = f"{input_folder}/{app_name}_run{run_number}_b{buffer_size}_p{period}_stats.csv"
            mapping_file = f"{input_folder}/{app_name}_run{run_number}_b{buffer_size}_p{period}_mappings.txt"

            if not (os.path.exists(stats_file) and os.path.exists(mapping_file)):
                print(f"Missing files for {app_name} run {run_number}; skipping this configuration.")
                continue

            page_map = load_page_map(mapping_file)

            output_csv = f"{output_folder}/{app_name}_run{run_number}_dram_input.csv"
            generate_dram_input(stats_file, output_csv, page_map, compression_factor)
            print(f"Generated DRAM input for {app_name} run {run_number} at {output_csv}")

def parse_args():
    parser = argparse.ArgumentParser(
        description="Convert HOME cache-hierarchy *_stats.csv + *_mappings.txt into *_dram_input.csv for the DRAM contention models.")
    parser.add_argument('--input-folder', type=str, required=True,
                        help='Folder containing <app>_run<run>_b<buf>_p<per>_stats.csv / _mappings.txt (see scripts/home/miss_rates.py).')
    parser.add_argument('--output-folder', type=str, default='./dram_model_results',
                        help='Base folder to write *_dram_input.csv into; a timestamped subfolder is created underneath.')
    parser.add_argument('--apps', type=str, default=None,
                        help='Comma-separated application names. Default: the built-in example list.')
    parser.add_argument('--run-numbers', type=int, default=1, help='Number of runs to process (0..run_numbers-1). Default: 1')
    parser.add_argument('--buffer-size', type=int, default=8193, help='MemGaze buffer size used when the input files were generated. Default: 8193')
    parser.add_argument('--period', type=int, default=0, help='MemGaze period used when the input files were generated. Default: 0')
    parser.add_argument('--drop-rate', type=float, default=None,
                        help='Apply this drop rate (percent) to every app instead of the built-in per-app DEFAULT_DROP_RATES table.')
    return parser.parse_args()


if __name__ == "__main__":
    args = parse_args()
    apps = args.apps.split(',') if args.apps else DEFAULT_APPS
    drop_rates = {app: args.drop_rate for app in apps} if args.drop_rate is not None else DEFAULT_DROP_RATES

    process_applications(args.input_folder, args.output_folder, apps, drop_rates,
                          args.run_numbers, args.buffer_size, args.period)