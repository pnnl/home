#!/usr/bin/env python3
'''
End-to-end smoke test / validation harness for the HOME pipeline, run against the small
example files bundled in input_files/ and scripts/ip_analysis/. This does NOT replace the
paper's accuracy evaluation - it only checks that each stage runs successfully end-to-end
and produces output in the expected shape, which is exactly what changed when this repo
was prepared for release (CLI-arg refactors, dead-code removal, the ip_bb_analyze.py
column-index fix, and the mem_model_c CRLF parsing fix).

Covers:
  1. scripts/home/home_to_dram.py       (HOME_cache_output -> dram_input.csv)
  2. src/memory_model_contention        (Python DRAM contention model, both models)
  3. src/mem_model_c                    (C++ DRAM contention model, built fresh)
  4. scripts/ip_analysis/ip_bb_analyze.py (IP -> basic block latency attribution)

Does NOT cover pipeline step 1 (MemGaze trace collection) or step 2 (the cache hierarchy
simulator, src/cache_hierarchy/main.py) - no bundled example MemGaze *.trace file ships
with this repo (input_files/memgaze_trace/ only has a pagemap capture example), so there
is nothing to feed main.py here. Run those manually against your own trace.

Usage: python3 smoke_test.py [--keep]
Requires: pip install -r requirements.txt (pandas, numpy), a C++17 compiler (g++).
'''

import argparse
import glob
import os
import shutil
import subprocess
import sys
import tempfile

REPO_ROOT = os.path.dirname(os.path.abspath(__file__))


def run(cmd, **kwargs):
    print(f"$ {' '.join(cmd)}")
    return subprocess.run(cmd, cwd=REPO_ROOT, **kwargs)


def check(condition, ok_msg, fail_msg):
    if condition:
        print(f"  PASS: {ok_msg}")
        return True
    else:
        print(f"  FAIL: {fail_msg}")
        return False


def step_home_to_dram(tmp_dir):
    print("\n=== [1/4] scripts/home/home_to_dram.py ===")
    out_dir = os.path.join(tmp_dir, "dram_input")
    result = run([
        sys.executable, "scripts/home/home_to_dram.py",
        "--input-folder", "input_files/HOME_cache_output",
        "--output-folder", out_dir,
        "--apps", "bc,cc",
        "--run-numbers", "1",
        "--buffer-size", "8193",
        "--period", "0",
    ])
    ok = check(result.returncode == 0, "exited 0", f"exited {result.returncode}")

    subfolders = glob.glob(os.path.join(out_dir, "*"))
    if not check(len(subfolders) == 1, "created one timestamped output folder", "did not create exactly one output folder"):
        return None, False
    produced = os.path.join(out_dir, subfolders[0])
    for f in ["bc_run0_dram_input.csv", "cc_run0_dram_input.csv"]:
        ok &= check(os.path.exists(os.path.join(produced, f)), f"{f} produced", f"{f} MISSING")
    return produced, ok


def step_python_dram_model(dram_input_dir, tmp_dir):
    print("\n=== [2/4] src/memory_model_contention/contention_model_fin_m1_m2.py ===")
    out_dir = os.path.join(tmp_dir, "py_dram_out")
    config = os.path.join(REPO_ROOT, "src/memory_model_contention/memory_config.ini")
    result = run([
        sys.executable, "src/memory_model_contention/contention_model_fin_m1_m2.py",
        "--input-folder", dram_input_dir,
        "--output-folder", out_dir,
        "--config", config,
        "--apps", "bc,cc",
        "--runs", "0",
    ])
    ok = check(result.returncode == 0, "exited 0", f"exited {result.returncode}")
    matches = glob.glob(os.path.join(out_dir, "*", "results_bc_0.csv"))
    ok &= check(len(matches) == 1, "results_bc_0.csv produced (Model 1 output)", "results_bc_0.csv MISSING")
    matches = glob.glob(os.path.join(out_dir, "*", "out_queue_bc_0.csv"))
    ok &= check(len(matches) == 1, "out_queue_bc_0.csv produced (Model 2 output)", "out_queue_bc_0.csv MISSING")
    return ok


def step_cpp_dram_model(dram_input_dir, tmp_dir):
    print("\n=== [3/4] src/mem_model_c (C++ DRAM contention model) ===")
    build = run(["make", "-C", "src/mem_model_c"])
    ok = check(build.returncode == 0, "make succeeded", f"make exited {build.returncode}")
    if not ok:
        return False

    out_dir = os.path.join(tmp_dir, "cpp_dram_out")
    binary = os.path.join(REPO_ROOT, "src/mem_model_c/dram_simulator")
    config = os.path.join(REPO_ROOT, "src/mem_model_c/memory_config.ini")
    result = subprocess.run([
        binary,
        "--input-dir", dram_input_dir,
        "--config", config,
        "--apps", "bc,cc",
        "--runs", "0",
        "--output", out_dir,
        "--contention-only", "--files-only",
    ], cwd=os.path.join(REPO_ROOT, "src/mem_model_c"))
    ok &= check(result.returncode == 0, "exited 0", f"exited {result.returncode}")
    matches = glob.glob(os.path.join(out_dir, "*", "results_bc_0.csv"))
    ok &= check(len(matches) == 1, "results_bc_0.csv produced", "results_bc_0.csv MISSING")
    return ok


def step_ip_analysis():
    print("\n=== [4/4] scripts/ip_analysis/ip_bb_analyze.py ===")
    result = run([
        sys.executable, "scripts/ip_analysis/ip_bb_analyze.py",
        "--disasm-file", "scripts/ip_analysis/disasm_sw4lite.txt",
        "--ip-latency-file", "scripts/ip_analysis/out_queue_sw4lite_0.csv",
        "--binanlys-file", "scripts/ip_analysis/sw4lite-memgaze.binanlys",
        "--no-source",
    ], capture_output=True, text=True)
    ok = check(result.returncode == 0, "exited 0", f"exited {result.returncode}")
    # With the column-index fix, at least one non-zero-latency block should be reported.
    ok &= check("Avg Latency" in result.stdout, "produced a latency summary", "no latency summary in output")
    if not ok:
        print(result.stdout[-2000:])
        print(result.stderr[-2000:])
    return ok


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--keep', action='store_true', help="Don't delete the temporary output directory afterward.")
    args = parser.parse_args()

    try:
        import pandas  # noqa: F401
        import numpy  # noqa: F401
    except ImportError:
        print("pandas/numpy not found - run: pip install -r requirements.txt")
        sys.exit(2)

    tmp_dir = tempfile.mkdtemp(prefix="home_smoke_test_")
    print(f"Using temporary output directory: {tmp_dir}")

    results = []
    dram_input_dir, ok = step_home_to_dram(tmp_dir)
    results.append(ok)
    if dram_input_dir:
        results.append(step_python_dram_model(dram_input_dir, tmp_dir))
        results.append(step_cpp_dram_model(dram_input_dir, tmp_dir))
    else:
        print("Skipping DRAM model steps - home_to_dram.py step failed.")
        results.append(False)
        results.append(False)
    results.append(step_ip_analysis())

    if args.keep:
        print(f"\nKept output directory: {tmp_dir}")
    else:
        shutil.rmtree(tmp_dir, ignore_errors=True)

    print("\n" + "=" * 60)
    if all(results):
        print("ALL SMOKE TESTS PASSED")
        sys.exit(0)
    else:
        print(f"SMOKE TEST FAILURES: {results.count(False)} of {len(results)} steps failed")
        sys.exit(1)


if __name__ == "__main__":
    main()
