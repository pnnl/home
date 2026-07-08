// CLI driver for DRAMSimulator (dram_simulator.h/.cpp) - see mem_model_c/README.md.
#include "dram_simulator.h"
#include <iostream>
#include <chrono>
#include <iomanip>
#include <ctime>
#include <cstdlib>

std::string get_timestamp() {
    auto now = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(now);
    std::stringstream ss;
    ss << std::put_time(std::localtime(&time_t), "%Y%m%d_%H%M%S");
    return ss.str();
}

// Loads memory_config.ini, then for every hard-coded application name (see README) reads
// its <app>_run<run>_dram_input.csv, runs model_contention and/or
// model_contention_with_queue per the run_contention/run_queue flags, and writes
// per-run results/queue CSVs (if write_files), execution_times.csv, and summary.txt
// into a timestamped subfolder of base_output_folder.
void run_simulation(const std::string& base_output_folder, const std::string& input_dir,
                     const std::string& config_file, const std::vector<std::string>& apps,
                     const std::vector<std::string>& runs, bool write_files, bool run_contention, bool run_queue) {
    std::string timestamp = get_timestamp();
    std::string write_status = write_files ? "with_files" : "no_files";
    std::string model_status = "";
    if (run_contention && run_queue) model_status = "both_models";
    else if (run_contention) model_status = "contention_only";
    else if (run_queue) model_status = "queue_only";

    std::string output_folder = base_output_folder + "/" + timestamp + "_dram_cpp_" + write_status + "_" + model_status;

    // Create directory using system call
    system(("mkdir -p " + output_folder).c_str());

    // Load configuration using static function
    MemoryConfig config = DRAMSimulator::load_memory_parameters(config_file);
    DRAMSimulator simulator(config);
    
    std::string summary_file = output_folder + "/summary.txt";
    std::ofstream summary(summary_file);
    
    summary << "DRAM Model Analysis Summary (C++)\n";
    summary << "Timestamp: " << timestamp << "\n";
    summary << "Write files enabled: " << (write_files ? "True" : "False") << "\n";
    summary << "Run contention model: " << (run_contention ? "True" : "False") << "\n";
    summary << "Run queue model: " << (run_queue ? "True" : "False") << "\n\n";
    
    std::cout << "Starting DRAM model processing (C++)..." << std::endl;
    std::cout << "Write files enabled: " << write_files << std::endl;
    std::cout << "Run contention model: " << run_contention << std::endl;
    std::cout << "Run queue model: " << run_queue << std::endl;
    std::cout << "Output directory: " << output_folder << std::endl;
    
    double total_contention_time = 0.0;
    double total_queue_time = 0.0;
    int successful_runs = 0;
    
    auto overall_start = std::chrono::high_resolution_clock::now();
    
    for (size_t app_idx = 0; app_idx < apps.size(); ++app_idx) {
        const std::string& app = apps[app_idx];
        
        std::cout << "\n" << std::string(60, '=') << std::endl;
        std::cout << "Processing application " << (app_idx + 1) << "/" << apps.size() << ": " << app << std::endl;
        
        for (const std::string& run : runs) {
            std::string input_file = input_dir + "/" + app + "_run" + run + "_dram_input.csv";
            
            // Check if file exists
            std::ifstream test_file(input_file);
            if (!test_file.good()) {
                std::cout << "Input file not found: " << input_file << std::endl;
                continue;
            }
            test_file.close();
            
            std::cout << "\n  Processing " << app << " run " << run << "..." << std::endl;
            
            // Read input data
            auto accesses = simulator.read_input_file(input_file);
            if (accesses.empty()) {
                std::cout << "  No data loaded from " << input_file << std::endl;
                continue;
            }
            
            std::cout << "  Loaded " << accesses.size() << " memory accesses" << std::endl;
            
            ExecutionTimes times = {0, 0, 0, 0};
            double contention_timestamp = 0, queue_timestamp = 0;
            std::unordered_map<int, double> avg_read_latency, avg_write_latency, avg_interarrival, avg_queue_latency;
            
            try {
                // Prepare output file names
                std::string results_file = write_files ? output_folder + "/results_" + app + "_" + run + ".csv" : "";
                std::string queue_file = write_files ? output_folder + "/out_queue_" + app + "_" + run + ".csv" : "";
                
                // Run model_contention if requested
                if (run_contention) {
                    simulator.reset_state();
                    int total_rows;
                    std::tie(avg_read_latency, avg_write_latency, avg_interarrival, contention_timestamp, total_rows, times.contention_time) = 
                        simulator.model_contention(accesses, results_file, write_files);
                }
                
                // Run model_contention_with_queue if requested
                if (run_queue) {
                    std::tie(avg_queue_latency, queue_timestamp, times.queue_time) = 
                        simulator.model_contention_with_queue(accesses, queue_file, write_files);
                }
                
                // Get statistics (only if we ran at least one model)
                if (run_contention || run_queue) {
                    auto [row_buffer_locality, bank_level_parallelism, bandwidth_gbps_sim, bandwidth_gbps_input, channel_avg_latencies, average_latency, total_time] = 
                        simulator.get_statistics(std::max(contention_timestamp, queue_timestamp), accesses.size());
                    
                    // Update totals
                    total_contention_time += times.contention_time;
                    total_queue_time += times.queue_time;
                    successful_runs++;
                    
                    // Write timing data to CSV
                    simulator.write_timing_csv(output_folder, app, run, times, contention_timestamp, queue_timestamp, write_files);
                    
                    // Write to summary with COMPLETE statistics including avg_queue_latency
                    std::string summary_content = app + " - Run " + run + "\n";
                    summary_content += "Execution Times:\n";
                    if (run_contention) {
                        summary_content += "model_contention execution time: " + std::to_string(times.contention_time) + " seconds (" + std::to_string(times.contention_time/60.0) + " minutes)\n";
                    }
                    if (run_queue) {
                        summary_content += "model_contention_with_queue execution time: " + std::to_string(times.queue_time) + " seconds (" + std::to_string(times.queue_time/60.0) + " minutes)\n";
                    }
                    summary_content += "Total execution time: " + std::to_string(times.contention_time + times.queue_time) + " seconds (" + std::to_string((times.contention_time + times.queue_time)/60.0) + " minutes)\n";
                    
                    if (run_contention && run_queue) {
                        summary_content += "Timestamps:\n";
                        summary_content += "model_contention last timestamp: " + std::to_string(static_cast<long long>(contention_timestamp)) + "\n";
                        summary_content += "model_contention_with_queue last timestamp: " + std::to_string(static_cast<long long>(queue_timestamp)) + "\n";
                        summary_content += "Timestamp difference: " + std::to_string(static_cast<long long>(std::abs(contention_timestamp - queue_timestamp))) + "\n";
                    }
                    
                    // Add latency calculations - INCLUDING avg_queue_latency
                    summary_content += "Latency Calculations:\n";
                    
                    // First, let's collect all unique channels from all the maps
                    std::set<int> all_channels;
                    for (const auto& pair : avg_read_latency) all_channels.insert(pair.first);
                    for (const auto& pair : avg_write_latency) all_channels.insert(pair.first);
                    for (const auto& pair : avg_interarrival) all_channels.insert(pair.first);
                    for (const auto& pair : avg_queue_latency) all_channels.insert(pair.first);
                    
                    if (all_channels.empty()) {
                        // If no channels found, default to channel 0
                        all_channels.insert(0);
                    }
                    
                    for (int channel : all_channels) {
                        if (run_contention) {
                            double read_lat = (avg_read_latency.find(channel) != avg_read_latency.end()) ? avg_read_latency[channel] : 0.0;
                            double write_lat = (avg_write_latency.find(channel) != avg_write_latency.end()) ? avg_write_latency[channel] : 0.0;
                            double interarrival_lat = (avg_interarrival.find(channel) != avg_interarrival.end()) ? avg_interarrival[channel] : 0.0;
                            
                            summary_content += "Channel " + std::to_string(channel) + " - Average Read Latency: " + 
                                              std::to_string(read_lat) + " ns, ";
                            summary_content += "Average Write Latency: " + std::to_string(write_lat) + " ns, ";
                            summary_content += "Average Interarrival Latency: " + std::to_string(interarrival_lat) + " ns\n";
                        }
                        
                        if (run_queue && avg_queue_latency.find(channel) != avg_queue_latency.end()) {
                            summary_content += "Channel " + std::to_string(channel) + " - Average Queue Latency: " + 
                                              std::to_string(avg_queue_latency[channel]) + " ns\n";
                        }
                    }
                    
                    summary_content += "\nOverall:\n";
                    summary_content += "Row Buffer Locality (hit ratio): " + std::to_string(row_buffer_locality) + "\n";
                    summary_content += "Bank Level Parallelism (avg busy banks): " + std::to_string(bank_level_parallelism) + "\n";
                    summary_content += "Bandwidth with last simulated time: " + std::to_string(bandwidth_gbps_sim) + " GB/s\n";
                    summary_content += "Bandwidth with last input timestamp: " + std::to_string(bandwidth_gbps_input) + " GB/s\n";
                    summary_content += "Averaged Latency Across Channels: " + std::to_string(average_latency) + " ns\n";
                    summary_content += "Total Simulated Time: " + std::to_string(total_time) + " ns\n\n";
                    
                    std::cout << "  ✓ " << app << " run " << run << " completed successfully" << std::endl;
                    std::cout << summary_content << std::endl;
                    summary << summary_content;
                }
                
            } catch (const std::exception& e) {
                std::cout << "  ✗ Error processing " << app << " run " << run << ": " << e.what() << std::endl;
                continue;
            }
        }
    }
    
    auto overall_end = std::chrono::high_resolution_clock::now();
    auto overall_duration = std::chrono::duration_cast<std::chrono::seconds>(overall_end - overall_start);
    
    // Write overall summary
    std::cout << "\n" << std::string(60, '=') << std::endl;
    std::cout << "OVERALL SUMMARY" << std::endl;
    std::cout << std::string(60, '=') << std::endl;
    std::cout << "Total applications processed: " << apps.size() << std::endl;
    std::cout << "Total successful runs: " << successful_runs << std::endl;
    std::cout << "Total overall execution time: " << overall_duration.count() << " seconds (" << overall_duration.count()/60.0 << " minutes)" << std::endl;
    
    if (run_contention) {
        std::cout << "Total model_contention time: " << std::fixed << std::setprecision(2) << total_contention_time << " seconds (" << total_contention_time/60.0 << " minutes)" << std::endl;
    }
    if (run_queue) {
        std::cout << "Total model_contention_with_queue time: " << std::fixed << std::setprecision(2) << total_queue_time << " seconds (" << total_queue_time/60.0 << " minutes)" << std::endl;
    }
    
    if (successful_runs > 0) {
        if (run_contention) {
            std::cout << "Average model_contention time per run: " << total_contention_time/successful_runs << " seconds" << std::endl;
        }
        if (run_queue) {
            std::cout << "Average model_contention_with_queue time per run: " << total_queue_time/successful_runs << " seconds" << std::endl;
        }
    }
    
    std::cout << "\nOutput files created:" << std::endl;
    std::cout << "- Summary: " << summary_file << std::endl;
    std::cout << "- Execution times: " << output_folder << "/execution_times.csv" << std::endl;
    
    // Write to summary file
    summary << "\n" << std::string(50, '=') << "\n";
    summary << "OVERALL SUMMARY\n";
    summary << std::string(50, '=') << "\n";
    summary << "Total overall execution time: " << overall_duration.count() << " seconds (" << overall_duration.count()/60.0 << " minutes)\n";
    if (run_contention) {
        summary << "Total model_contention time: " << total_contention_time << " seconds (" << total_contention_time/60.0 << " minutes)\n";
    }
    if (run_queue) {
        summary << "Total model_contention_with_queue time: " << total_queue_time << " seconds (" << total_queue_time/60.0 << " minutes)\n";
    }
    summary << "Total successful runs: " << successful_runs << "\n";
    if (successful_runs > 0) {
        if (run_contention) {
            summary << "Average model_contention time per run: " << total_contention_time/successful_runs << " seconds\n";
        }
        if (run_queue) {
            summary << "Average model_contention_with_queue time per run: " << total_queue_time/successful_runs << " seconds\n";
        }
    }
    
    summary.close();
}

// CLI entry point. With no flags, runs run_simulation() twice (with and without
// per-access file writing) so you get both a fast timing-only pass and a pass that also
// emits the per-access CSVs; --*-only flags narrow which combination(s) actually run.
// See usage.txt / mem_model_c/README.md for the full flag list.
// Splits a comma-separated string into a vector (used for --apps and --runs).
std::vector<std::string> split_csv(const std::string& csv) {
    std::vector<std::string> result;
    std::stringstream ss(csv);
    std::string item;
    while (std::getline(ss, item, ',')) {
        result.push_back(item);
    }
    return result;
}

int main(int argc, char* argv[]) {
    std::string output_folder = "./dram_model_results";
    std::string input_dir = ".";
    std::string config_file = "memory_config.ini";
    std::string apps_csv = "bc,bfs,cc,pr,sssp,tc,cc_sv,pr_spmv,bt.A.x,cg.B.x,ep.C.x,ft.B.x,"
                           "is.C.x,lu.A.x,mg.C.x,sp.B.x,miniVite-v1,miniVite-v2,miniVite-v3,"
                           "miniVite-v4,amg,sw4lite";
    std::string runs_csv = "0";

    // Parse command line arguments
    bool run_with_files = true;
    bool run_without_files = true;
    bool run_contention = true;
    bool run_queue = true;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--no-files-only") {
            run_with_files = false;
        } else if (arg == "--files-only") {
            run_without_files = false;
        } else if (arg == "--contention-only") {
            run_queue = false;
        } else if (arg == "--queue-only") {
            run_contention = false;
        } else if (arg == "--output" && i + 1 < argc) {
            output_folder = argv[++i];
        } else if (arg == "--input-dir" && i + 1 < argc) {
            input_dir = argv[++i];
        } else if (arg == "--config" && i + 1 < argc) {
            config_file = argv[++i];
        } else if (arg == "--apps" && i + 1 < argc) {
            apps_csv = argv[++i];
        } else if (arg == "--runs" && i + 1 < argc) {
            runs_csv = argv[++i];
        } else if (arg == "--help") {
            std::cout << "Usage: " << argv[0] << " [options]\n";
            std::cout << "Options:\n";
            std::cout << "  --no-files-only    Run only without file writing\n";
            std::cout << "  --files-only       Run only with file writing\n";
            std::cout << "  --contention-only  Run only contention model\n";
            std::cout << "  --queue-only       Run only queue model\n";
            std::cout << "  --output <dir>     Set base output directory (default: ./dram_model_results)\n";
            std::cout << "  --input-dir <dir>  Folder containing <app>_run<run>_dram_input.csv files (default: .)\n";
            std::cout << "  --config <file>    Path to memory_config.ini (default: memory_config.ini)\n";
            std::cout << "  --apps <a,b,c>     Comma-separated application names (default: built-in example list)\n";
            std::cout << "  --runs <0,1,2>     Comma-separated run numbers (default: 0)\n";
            std::cout << "  --help             Show this help message\n";
            return 0;
        }
    }

    std::vector<std::string> apps = split_csv(apps_csv);
    std::vector<std::string> runs = split_csv(runs_csv);

    std::cout << "C++ DRAM Simulator\n";
    std::cout << "==================" << std::endl;

    // Run with file writing enabled
    if (run_with_files) {
        std::cout << "\n" << std::string(80, '=') << std::endl;
        std::cout << "Running with file writing ENABLED" << std::endl;
        std::cout << std::string(80, '=') << std::endl;
        run_simulation(output_folder, input_dir, config_file, apps, runs, true, run_contention, run_queue);
    }

    // Run with file writing disabled
    if (run_without_files) {
        std::cout << "\n" << std::string(80, '=') << std::endl;
        std::cout << "Running with file writing DISABLED" << std::endl;
        std::cout << std::string(80, '=') << std::endl;
        run_simulation(output_folder, input_dir, config_file, apps, runs, false, run_contention, run_queue);
    }

    return 0;
}

