'''
Estimates MemGaze's sampling rate: for each application, runs `perf record -e
mem_inst_retired.any` to get a ground-truth memory-instruction count, then compares it to
the number of non-discarded samples in the corresponding MemGaze trace. The resulting
ratio is the basis for the per-application `drop_rates` used in
scripts/home/home_to_dram.py's time compression. See scripts/home/README.md.

The per-application benchmark definitions (APPLICATIONS below: working directory + CLI
args for each app) are configured in-code rather than via CLI flags, since each entry is
a (location, input_command) pair rather than a simple path - edit APPLICATIONS directly
to point at your own benchmarks. Everything else is a command-line flag - run with
--help for the full list.
'''

import os
import argparse
import subprocess

APPLICATIONS = [
    {"name": "bc", "location": "/path/to/gapbs", "input_command": "-g 22"},
    {"name": "bfs", "location": "/path/to/gapbs", "input_command": "-g 22"},
    {"name": "cc", "location": "/path/to/gapbs", "input_command": "-g 22"},
    {"name": "sssp", "location": "/path/to/gapbs", "input_command": "-g 22"},
    {"name": "pr", "location": "/path/to/gapbs", "input_command": "-g 22"}
]

header_line = "TRACE: <IP> <LoadClass/Store> <Addrs> <CPU> <time> <sampleID> <DSO_id>"

# Function to process a single trace file and gather information
def process_trace_file(file_path):
    '''Counts non-discarded samples (load class != 10) in one MemGaze trace, and the
    per-load-class distribution, between the first and last such sample's timestamps.'''
    sample_count = 0
    start_time = None
    end_time = None
    overall_time = None
    class_distribution = {0: 0, 1: 0, 2: 0, 90: 0}

    with open(file_path, 'r') as f:
        for line in f:
            if line.strip() == header_line:
                break

        first_line = f.readline().strip()
        parts = first_line.split()
        init_timestamp = float(parts[4])
        load_store_class = int(parts[1])

        start_time = init_timestamp
        if load_store_class != 10:
            sample_count = 1
            class_distribution[load_store_class] += 1
            end_time = init_timestamp

        for line in f:
            line = line.strip()
            if line:
                parts = line.split()
                load_store_class = int(parts[1])
                if load_store_class != 10:
                    timestamp = float(parts[4])
                    sample_count += 1
                    class_distribution[load_store_class] += 1
                    end_time = timestamp

    if start_time is not None and end_time is not None:
        overall_time = end_time - start_time

    return sample_count, start_time, end_time, overall_time, class_distribution

# Function to run perf record
def run_perf_record(app_info, perf_binary, output_folder, num_threads):
    app_name = app_info["name"]
    app_path = app_info["location"]
    input_cmd = app_info["input_command"]

    # Set OpenMP environment variables for multi-threaded execution
    os.environ['OMP_PROC_BIND'] = "close"
    os.environ['OMP_PLACES'] = "{0:1}:8:2"
    os.environ['OMP_NUM_THREADS'] = str(num_threads)

    perf_data_filename = f"{output_folder}/{app_name}-perf.data"
    record_cmd = f"{perf_binary} record -e mem_inst_retired.any -o {perf_data_filename} {app_path}/{app_name} {input_cmd}"
    subprocess.run(record_cmd, shell=True, check=True)
    return perf_data_filename

# Function to parse perf report
def parse_perf_report(perf_data_filename, perf_binary):
    report_cmd = f"{perf_binary} report -i {perf_data_filename} --stdio"
    result = subprocess.run(report_cmd, shell=True, check=True, capture_output=True, text=True)

    lines = result.stdout.split('\n')
    final_answer = None
    for line in lines:
        if "Event count (approx.):" in line:
            final_answer = int(line.split()[-1])  # Adjust parsing as needed
            break

    return final_answer


def main(input_folder, output_folder, perf_binary, applications, runs, buffers, periods, num_threads):
    os.makedirs(output_folder, exist_ok=True)

    output_file_path = os.path.join(output_folder, "sample_info.txt")
    summary_file_path = os.path.join(output_folder, "summary.txt")

    with open(output_file_path, 'w') as output_file, open(summary_file_path, 'w') as summary_file:
        for app_info in applications:
            print(f"Running perf record for {app_info['name']}")
            perf_data_filename = run_perf_record(app_info, perf_binary, output_folder, num_threads)
            final_answer = parse_perf_report(perf_data_filename, perf_binary)

            for run in range(runs):
                for buff in buffers:
                    for period in periods:
                        app_name = app_info["name"]
                        final_input = f"{input_folder}/run_{run}/{app_name}-memgaze-trace-b{buff}-p{period}/{app_name}-memgaze.trace"

                        if os.path.exists(final_input):
                            print(f"Processing {app_name}: Run {run}, Buffer {buff}, Period {period}")
                            sample_count, start_time, end_time, overall_time, class_distribution = process_trace_file(final_input)

                            ratio = sample_count * 100 / final_answer if final_answer else None

                            output_line = (
                                f"{app_name}_{run}_{buff}_{period}:  Samples: {sample_count}, Class Distribution: {class_distribution}, "
                                f"Start Time: {start_time}, End Time: {end_time}, Overall Time: {overall_time}\n"
                            )
                            output_file.write(output_line)

                            summary_line = (
                                f"{app_name}_{run}_{buff}_{period}:  Samples: {sample_count}, Perf Report: {final_answer}, Ratio: {ratio}\n"
                            )
                            summary_file.write(summary_line)
                        else:
                            print(f"File not found: {final_input}")

    print(f"Processing complete. Information saved to {output_file_path} and {summary_file_path}")


def parse_args():
    parser = argparse.ArgumentParser(description="Estimate MemGaze's sampling rate against a perf-derived ground truth.")
    parser.add_argument('--input-folder', type=str, required=True, help='Folder containing run_<n>/<app>-memgaze-trace-b<buf>-p<per>/ subfolders.')
    parser.add_argument('--output-folder', type=str, required=True, help='Folder to write sample_info.txt / summary.txt / perf.data into.')
    parser.add_argument('--perf-binary', type=str, default='perf', help='Path to the perf binary. Default: perf (assumes it is on PATH).')
    parser.add_argument('--runs', type=int, default=5, help='Number of runs to process (0..runs-1). Default: 5')
    parser.add_argument('--num-threads', type=int, default=4, help='OMP_NUM_THREADS to set for each perf record run. Default: 4')
    parser.add_argument('--buffers', type=str, default='8193', help='Comma-separated MemGaze buffer sizes. Default: 8193')
    parser.add_argument('--periods', type=str, default='0', help='Comma-separated MemGaze periods. Default: 0')
    return parser.parse_args()


if __name__ == "__main__":
    args = parse_args()
    main(args.input_folder, args.output_folder, args.perf_binary, APPLICATIONS,
         args.runs, args.buffers.split(','), args.periods.split(','), args.num_threads)
