'''
Trace-collection driver (pipeline step 1): for each application/run/buffer-size/period
combination, instruments the binary with memgaze-inst, launches it under memgaze-run
while pagemap_smap_monitor captures virtual->physical page mappings in parallel
(run_and_monitor), post-processes the raw trace with memgaze-xtrace, and files the
results into a timestamped results directory. See scripts/memgaze/README.md.

The per-application benchmark definitions (APPLICATIONS below: working directory + CLI
args for each app) are specific to the benchmarks this pipeline was validated against and
are configured in-code rather than via CLI flags, since each entry is a
(path, args) pair rather than a simple path. Edit APPLICATIONS directly to point at your
own benchmarks. Everything else (result path, MemGaze install dir, buffer size, etc.) is
a command-line flag - run with --help for the full list.
'''

import os
import argparse
import datetime
import shutil
import time
import subprocess

def copy_directory_contents(source_dir, destination_dir):
    # Ensure the destination directory exists
    os.makedirs(destination_dir, exist_ok=True)

    # Copy each item from source to destination
    for item in os.listdir(source_dir):
        source_item = os.path.join(source_dir, item)
        destination_item = os.path.join(destination_dir, item)

        if os.path.isdir(source_item):
            # Recursively copy directories
            shutil.copytree(source_item, destination_item, dirs_exist_ok=True)
        else:
            # Copy files
            shutil.copy2(source_item, destination_item)


def get_target_process_pid(app_name):
    """
    Attempt to find the PID of the target process launched by memgaze-run.
    This function needs to be adapted based on how you can best identify the process.
    """
    # Example using pgrep - this is a simplistic approach and might need refinement
    max_length = 15
    if len(app_name) > max_length:
        app_name = app_name[:max_length]
        print(app_name)
    try:
        pid = subprocess.check_output(["pgrep", "-x", app_name]).decode().strip()
        return pid
    except subprocess.CalledProcessError:
        return None

def run_and_monitor(app, buff, per, args, memgaze_dir):
    '''Launches memgaze-run for one app/buffer/period, locates its PID via pgrep (retrying
    up to 10 times since the process may not have started yet), then starts
    pagemap_smap_monitor (via sudo, since reading /proc/<pid>/pagemap needs elevated
    privileges) against that PID before waiting for memgaze-run to finish.'''
    # Assuming the target application is identifiable by a unique name pattern
    app_name_pattern = f"{app}-memgaze"

    destination = f"{app}_ls_b{buff}_p{per}"
    os.chdir(destination)
    cmd = f"{memgaze_dir}/memgaze-run -p {per} -b {buff} -e pt-load-store {memgaze_dir}/{destination}/{app_name_pattern} {args}"
    cmd_parts = cmd.split()

    # Start memgaze-run
    process = subprocess.Popen(cmd_parts)
    print("memgaze-run started, waiting for target process to launch...")

    max_attempts = 10
    found_pid = False
    target_pid = None

    for attempt in range(max_attempts):
        time.sleep(0.5)  # Wait a bit before each PID check to give the process time to start
        target_pid = get_target_process_pid(app_name_pattern)
        if target_pid:
            found_pid = True
            break  # Exit the loop if PID is found
        else:
            print(f"Attempt {attempt + 1} failed to find target process PID.")

    if not found_pid:
        print("Failed to find target process PID after 10 attempts. Exiting the capture map capture program")
        return

    print(f"Target process PID for {app_name_pattern}: {target_pid}")

    # Start the pagemap information capture for the target process
    output_file = f"{memgaze_dir}/{app}_ls_b{buff}_p{per}/pagemap_info_{app}_{target_pid}"
    monitor_cmd = ["sudo", f"{memgaze_dir}/pagemap_smap_monitor", target_pid, output_file]
    subprocess.Popen(monitor_cmd)
    print("Monitoring started.")

    # Additional logic to wait for the target process to finish and to check capture success...
    process.wait()
    print(f"Program {target_pid} has finished execution.")
    os.chdir(memgaze_dir)


def build_applications(nab_dir, fotonik3d_dir, mcf_dir, leela_dir):
    '''Per-application (working directory, CLI args) pairs. Edit this to point at your
    own benchmark binaries/inputs - see the module docstring for why this is in-code
    rather than a CLI flag.'''
    return {
        "nab": [nab_dir, "gcn4dna 1850041461 300 > gcn4dna_1.out 2>> gcn4dna_1.err"],
        "fotonik3d": [fotonik3d_dir, "> fotonik3d_s_1.log 2>> fotonik3d_s_1.err"],
        "mcf": [mcf_dir, "inp.in  > inp_1.out 2>> inp_1.err"],
        "leela": [leela_dir, "test.sgf > test_1.out 2>> test_1.err"],
    }


def main(result_path, exp_info, memgaze_dir, nab_dir, fotonik3d_dir, mcf_dir, leela_dir,
         buffer_size, num_runs, period, num_threads, spec_flag):
    applications = build_applications(nab_dir, fotonik3d_dir, mcf_dir, leela_dir)

    today = datetime.date.today()
    directory_name = "{}/{}_{}".format(result_path, today.strftime("%Y-%m-%d"), exp_info)
    if not os.path.exists(directory_name):
        os.makedirs(directory_name)

    timing_info = []
    for app, (path, args) in applications.items():
        for per in period:
            for buff in buffer_size:
                for run in range(num_runs):
                    new_dir_name = "{}/run_{}".format(directory_name, run)
                    if not os.path.exists(new_dir_name):
                        os.makedirs(new_dir_name)

                    os.environ['OMP_PROC_BIND'] = "close"
                    os.environ['OMP_PLACES'] = "{0:1}:8:2"
                    os.environ['OMP_NUM_THREADS'] = num_threads
                    print("OMP_PROC_BIND is set to:", os.environ.get('OMP_PROC_BIND'))
                    print("OMP_PLACES is set to:", os.environ.get('OMP_PLACES'))
                    print("OMP_NUM_THREADS is set to:", os.environ.get('OMP_NUM_THREADS'))
                    print(app, path, args)

                    cmd = "./memgaze-inst -o {}_ls_b{}_p{} -s 1 -f 1 {}/{}".format(app, buff, per, path, app)
                    print(cmd)
                    start_time = time.time()
                    os.system(cmd)
                    time_inst = time.time() - start_time

                    if spec_flag:
                        destination = "{}_ls_b{}_p{}".format(app, buff, per)
                        copy_directory_contents(path, destination)

                    start_time = time.time()
                    run_and_monitor(app, buff, per, args, memgaze_dir)
                    time_run = time.time() - start_time

                    os.chdir(memgaze_dir)
                    cmd = "./memgaze-xtrace {}/{}_ls_b{}_p{}/{}-memgaze-trace-b{}-p{}/".format(memgaze_dir, app, buff, per, app, buff, per)
                    start_time = time.time()
                    os.system(cmd)
                    time_xtrace = time.time() - start_time

                    timing_string = "The inst, run and xtrace timing information for {}_{}:{};{};{}".format(app, run, time_inst, time_run, time_xtrace)
                    timing_info.append(timing_string)
                    shutil.move("{}/{}_ls_b{}_p{}/{}-memgaze-trace-b{}-p{}".format(memgaze_dir, app, buff, per, app, buff, per), new_dir_name)
                    shutil.move("{}_ls_b{}_p{}".format(app, buff, per), new_dir_name)

    with open(f"{directory_name}/elapsed_times.txt", "w") as file:
        print("Elapsed times:")
        for i in timing_info:
            print(f" {i} ")
            file.write(f" {i}\n")


def parse_args():
    parser = argparse.ArgumentParser(description="Collect MemGaze traces + pagemap captures for a set of benchmarks.")
    parser.add_argument('--result-path', type=str, required=True, help='Base directory to store dated results under.')
    parser.add_argument('--exp-info', type=str, default='spec_apps', help='Short label appended to the dated results directory name.')
    parser.add_argument('--memgaze-dir', type=str, required=True, help='MemGaze install directory (contains memgaze-inst/memgaze-run/memgaze-xtrace/pagemap_smap_monitor).')
    parser.add_argument('--nab-dir', type=str, required=True, help="nab benchmark's working directory.")
    parser.add_argument('--fotonik3d-dir', type=str, required=True, help="fotonik3d benchmark's working directory.")
    parser.add_argument('--mcf-dir', type=str, required=True, help="mcf benchmark's working directory.")
    parser.add_argument('--leela-dir', type=str, required=True, help="leela benchmark's working directory.")
    parser.add_argument('--buffer-size', type=str, default='8193', help='Comma-separated MemGaze buffer sizes. Default: 8193')
    parser.add_argument('--num-runs', type=int, default=1, help='Number of runs per app/buffer/period. Default: 1')
    parser.add_argument('--period', type=str, default='0', help='Comma-separated MemGaze periods. Default: 0')
    parser.add_argument('--num-threads', type=str, default='4', help='OMP_NUM_THREADS to set for each run. Default: 4')
    parser.add_argument('--no-spec-copy', action='store_true',
                        help="Don't copy the benchmark's working directory contents into the per-run instrumented folder (SPEC-style benchmarks need this; simpler benchmarks may not).")
    return parser.parse_args()


if __name__ == "__main__":
    args = parse_args()
    main(result_path=args.result_path, exp_info=args.exp_info, memgaze_dir=args.memgaze_dir,
         nab_dir=args.nab_dir, fotonik3d_dir=args.fotonik3d_dir, mcf_dir=args.mcf_dir, leela_dir=args.leela_dir,
         buffer_size=args.buffer_size.split(','), num_runs=args.num_runs, period=args.period.split(','),
         num_threads=args.num_threads, spec_flag=not args.no_spec_copy)
