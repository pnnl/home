'''
Converts HOME's *_stats.csv output into a plain-text DRAMSim3 trace, runs DRAMSim3
against it, and parses its summary metrics - used only to cross-check HOME's own DRAM
contention model (src/mem_model_c, src/memory_model_contention) against a cycle-accurate
reference simulator. See scripts/dramsim3/README.md for setup.
'''

import os
import csv
import re
import argparse
import subprocess
from datetime import datetime

# Per-application MemGaze drop rates (percentage of accesses NOT sampled), used to
# time-scale the DRAMSim3 trace timestamps so inter-access timing approximates what a
# full (unsampled) trace's timing would look like. Recompute these for your own traces
# (see scripts/home/course_sampling.py) rather than reusing these example values -
# --drop-rate overrides this default for every app on the command line if you'd rather
# not maintain a per-app table.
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
            page_map[int(virtual, 16) // 4096] = int(physical, 16)  # Map page number to physical base address
    return page_map

def convert_virtual_to_physical(virtual_address, page_map, page_size=4096):
    page_number = virtual_address // page_size
    offset = virtual_address % page_size
    if page_number not in page_map:
        return None
    physical_address_base = page_map[page_number]
    physical_address = physical_address_base + offset
    return physical_address

def convert_stats_to_dramsim(input_csv, output_file, page_map, page_size=4096):
    '''No-time-compression path: writes "0x<physical> READ|WRITE <timestamp_ns>" per row.'''
    with open(input_csv, 'r') as infile, open(output_file, 'w') as outfile:
        reader = csv.reader(infile)
        next(reader)  # Skip header
        for row in reader:
            virtual_address = int(row[2], 16)
            time_seconds = float(row[4])
            rw_flag = row[5]
            physical_address = convert_virtual_to_physical(virtual_address, page_map, page_size)
            if physical_address is None:
                continue
            time_ns = int(time_seconds * 1e9)
            rw_operation = "READ" if rw_flag == '1' else "WRITE"
            outfile.write(f"0x{physical_address:x} {rw_operation} {time_ns}\n")

def time_compression(input_csv, output_file, drop_percentage, page_map, page_size=4096):
    '''Applies MemGaze drop-rate time compression, then converts ns to DRAM clock cycles
    (divides by tCK=0.63ns) since DRAMSim3 traces are specified in cycles.'''
    compression_factor = 1 - (drop_percentage / 100)
    with open(input_csv, 'r') as infile, open(output_file, 'w') as outfile:
        reader = csv.reader(infile)
        next(reader)  # Skip the header row
        for row in reader:
            virtual_address = int(row[2], 16)
            time_seconds = float(row[4])
            rw_flag = row[5]
            physical_address = convert_virtual_to_physical(virtual_address, page_map, page_size)
            if physical_address is None:
                continue  # Skip if address translation failed
            compressed_time_ns = int(((time_seconds * 1e9) * compression_factor) / 0.63)  # Convert ns to cycles
            rw_operation = "READ" if rw_flag == '1' else "WRITE"
            outfile.write(f"0x{physical_address:x} {rw_operation} {compressed_time_ns}\n")

def get_last_timestamp_from_trace(trace_file):
    """Retrieve the last timestamp from the trace file."""
    with open(trace_file, 'r') as file:
        last_line = file.readlines()[-1]
        timestamp = int(last_line.split()[-1])
    return timestamp

def run_dramsim3_with_trace(dramsim3_exec, config_file, trace_file, output_dir, last_timestamp):
    """Run DRAMSim3 with the provided trace file and store the output in the specified directory."""
    os.makedirs(output_dir, exist_ok=True)
    cmd = f"{dramsim3_exec} {config_file} -c {last_timestamp} -t {trace_file} -o {output_dir}"
    print(f"Running command: {cmd}")
    subprocess.run(cmd, shell=True, check=True)

def parse_metrics(dramsim3_txt_file):
    metrics = {}
    patterns = {
        'average_read_latency': re.compile(r'average_read_latency\s+=\s+([\d.]+)'),
        'average_interarrival': re.compile(r'average_interarrival\s+=\s+([\d.]+)'),
        'average_bandwidth': re.compile(r'average_bandwidth\s+=\s+([\d.]+)')
    }
    with open(dramsim3_txt_file, 'r') as file:
        content = file.read()
        for key, pattern in patterns.items():
            match = pattern.search(content)
            if match:
                metrics[key] = float(match.group(1))
    return metrics

def write_summary(summary_file, app_name, run_number, metrics, tc_enabled, drop_rate):
    with open(summary_file, 'a') as file:
        tc_status = "TC_enabled" if tc_enabled else "TC_disabled"
        file.write(f"\nApp: {app_name}, Run: {run_number}, TimeCompression: {tc_status}, DropRate: {drop_rate}%\n")
        for metric, value in metrics.items():
            file.write(f"{metric}: {value}\n")

def process_applications(input_folder, app_names, dramsim3_exec, config_file, run_numbers, buffer_size, period, output_folder, tc_enabled, drop_rates):
    # Define timestamped folder based on TC setting
    timestamp = datetime.now().strftime('%Y%m%d_%H%M%S')
    tc_status = "TC_enabled" if tc_enabled else "TC_disabled"
    base_output_folder = os.path.join(output_folder, f"{timestamp}_dramsim3_{tc_status}")
    os.makedirs(base_output_folder, exist_ok=True)
    # Summary file path
    summary_file = os.path.join(base_output_folder, "summary.txt")
    # Folder for storing input traces
    input_traces_folder = os.path.join(base_output_folder, "input_traces")
    os.makedirs(input_traces_folder, exist_ok=True)
    for app_name in app_names:
        drop_rate = drop_rates.get(app_name, 0)  # Get drop rate for application; default to 0 if not specified
        for run_number in range(run_numbers):
            stats_file = f"{input_folder}/{app_name}_run{run_number}_b{buffer_size}_p{period}_stats.csv"
            mapping_file = f"{input_folder}/{app_name}_run{run_number}_b{buffer_size}_p{period}_mappings.txt"
            if not (os.path.exists(stats_file) and os.path.exists(mapping_file)):
                print(f"Files for {app_name} run {run_number} missing; skipping.")
                continue
            page_map = load_page_map(mapping_file)
            # Define output file for each application's trace file within the input_traces_folder
            trace_file = f"{input_traces_folder}/{app_name}_run{run_number}_trace.txt"
            # Apply time compression if enabled, otherwise use standard conversion
            if tc_enabled:
                time_compression(stats_file, trace_file, drop_rate, page_map)
            else:
                convert_stats_to_dramsim(stats_file, trace_file, page_map)
            # Calculate the last timestamp for the trace file
            last_timestamp = get_last_timestamp_from_trace(trace_file)
            # Folder for DRAMSim3 output for each application run
            run_output_folder = os.path.join(base_output_folder, f"{app_name}_run{run_number}")
            os.makedirs(run_output_folder, exist_ok=True)
            run_dramsim3_with_trace(dramsim3_exec, config_file, trace_file, run_output_folder, last_timestamp)
            # Parse metrics and write to summary
            dramsim3_txt_file = os.path.join(run_output_folder, "dramsim3.txt")
            metrics = parse_metrics(dramsim3_txt_file)
            write_summary(summary_file, app_name, run_number, metrics, tc_enabled, drop_rate)


def parse_args():
    parser = argparse.ArgumentParser(
        description="Convert HOME cache-hierarchy output into a DRAMSim3 trace, run DRAMSim3, and summarize its metrics.")
    parser.add_argument('--input-folder', type=str, required=True,
                        help='Folder containing <app>_run<run>_b<buf>_p<per>_stats.csv / _mappings.txt (see scripts/home/miss_rates.py).')
    parser.add_argument('--dramsim3-exec', type=str, required=True, help='Path to the DRAMSim3 executable.')
    parser.add_argument('--config-file', type=str, required=True, help='Path to the DRAMSim3 DRAM config .ini (e.g. DDR4_8Gb_x8_3200.ini).')
    parser.add_argument('--output-folder', type=str, default='./dramsim3_results', help='Base folder for DRAMSim3 output; a timestamped subfolder is created underneath.')
    parser.add_argument('--apps', type=str, default=None, help='Comma-separated application names. Default: the built-in example list.')
    parser.add_argument('--run-numbers', type=int, default=1, help='Number of runs to process (0..run_numbers-1). Default: 1')
    parser.add_argument('--buffer-size', type=int, default=8193, help='MemGaze buffer size used when the input files were generated. Default: 8193')
    parser.add_argument('--period', type=int, default=0, help='MemGaze period used when the input files were generated. Default: 0')
    parser.add_argument('--no-time-compression', action='store_true', help='Disable MemGaze drop-rate time compression (use raw timestamps).')
    parser.add_argument('--drop-rate', type=float, default=None,
                        help='Apply this drop rate (percent) to every app instead of the built-in per-app DEFAULT_DROP_RATES table.')
    return parser.parse_args()


if __name__ == "__main__":
    args = parse_args()
    apps = args.apps.split(',') if args.apps else DEFAULT_APPS
    drop_rates = {app: args.drop_rate for app in apps} if args.drop_rate is not None else DEFAULT_DROP_RATES

    process_applications(args.input_folder, apps, args.dramsim3_exec, args.config_file,
                          args.run_numbers, args.buffer_size, args.period, args.output_folder,
                          tc_enabled=not args.no_time_compression, drop_rates=drop_rates)
