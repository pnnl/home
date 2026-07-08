// C++ port of HOME's interval-based DRAM contention model - see
// src/memory_model_contention/contention_model_fin_m1_m2.py for the verified Python
// reference this mirrors, and mem_model_c/README.md for build/run instructions.
#ifndef DRAM_SIMULATOR_H
#define DRAM_SIMULATOR_H

#include <unordered_map>
#include <vector>
#include <queue>
#include <string>
#include <fstream>
#include <memory>
#include <tuple>
#include <map>
#include <sstream>
#include <set>

// One row of a *_dram_input.csv file (see scripts/home/home_to_dram.py / mem_model_c/README.md).
struct MemoryAccess {
    std::string instruction_pointer;
    std::string access_type;
    std::string physical_address;
    std::string id;
    double timestamp;
    std::string rw;
};

// One request waiting in a transaction_queue or bank_cmd_queue in the queueing model,
// with the queue-depth snapshot observed at the moment it was issued.
struct QueueTransaction {
    uint64_t physical_address;
    double timestamp;
    std::string operation;
    bool accepted;
    int channel, rank, bank_group, bank, row;
    int tqueue_length_issue;
    std::vector<int> all_tqueue_lengths_issue;
    int cmdqueue_length_issue;
};

// One completed queued request, as written to an out_queue_<app>_<run>.csv row.
struct QueueResult {
    uint64_t physical_address;
    double input_timestamp;
    double output_timestamp;
    double latency;
    bool accepted;
    std::string operation;
    int tqueue_completion;
    int cmd_queue_completion;
    int channel, rank, bank_group, bank;
    std::vector<int> tqueue_issue_all;
    int tqueue_issue;
    int cmd_queue_issue;
};

// DRAM geometry + JEDEC timing parameters, loaded from memory_config.ini.
struct MemoryConfig {
    int channels;
    int ranks;
    int bankgroups;
    int banks_per_group;
    int rows;
    int columns;
    int channel_size_mb;
    int dram_size_mb;
    int transaction_queue_length;
    int cmd_queue_length;
    std::string cmd_queue_per;
    double tCK;
    int CL, tRCD, tRP, tRAS, tWR, tRTP, CWL;
    int tCCD_S, tCCD_L, tRRD_S, tRRD_L, tRTRS;
    std::string address_mapping;
};

struct ExecutionTimes {
    double contention_time;
    double queue_time;
    double contention_file_write_time;
    double queue_file_write_time;
};

// C++ port of the interval-based DRAM contention model (see
// src/memory_model_contention/contention_model_fin_m1_m2.py for the verified Python
// reference this mirrors, and mem_model_c/README.md for build/run instructions).
// Computes per-access DRAM service time analytically from row-buffer hit/miss state and
// JEDEC timing parameters instead of simulating clock cycles, which is what makes it
// fast enough to sweep many traces/configurations.
class DRAMSimulator {
private:
    MemoryConfig config;
    
    // Timing parameters (converted to ns)
    double CL_ns, tRCD_ns, tRP_ns, tRAS_ns, tWR_ns, tRTP_ns, CWL_ns;
    double tCCD_S_ns, tCCD_L_ns, tRRD_S_ns, tRRD_L_ns, tRTRS_ns;
    
    // Data structures - using nested unordered_maps to match Python defaultdict behavior
    std::unordered_map<int, std::unordered_map<int, std::unordered_map<int, std::unordered_map<int, int>>>> open_rows;
    std::unordered_map<int, std::unordered_map<int, std::unordered_map<int, std::unordered_map<int, double>>>> bank_service_end_time;
    std::unordered_map<int, double> channel_service_end_time;
    std::unordered_map<int, std::unordered_map<int, double>> rank_service_end_time;
    std::unordered_map<int, double> last_completion_time;
    
    // State tracking
    std::unordered_map<std::string, int> previous_channel_state;
    std::unordered_map<int, int> previous_rank_state;
    std::unordered_map<std::string, int> previous_bg_state;
    std::unordered_map<std::string, int> previous_bank_state;
    
    // Transaction queues
    std::unordered_map<int, std::vector<QueueTransaction>> transaction_queues;
    std::unordered_map<int, std::unordered_map<int, std::unordered_map<int, std::unordered_map<int, std::vector<QueueTransaction>>>>> bank_cmd_queue;
    
    // Statistics
    std::unordered_map<int, std::vector<double>> channel_latencies;
    double total_blp;
    int total_blp_samples;
    int total_accesses;
    int row_hits, row_misses;
    int request_size_bytes;

public:
    DRAMSimulator(const MemoryConfig& cfg);

    // Core functions
    // Splits a physical address into (channel, rank, bank_group, bank, row) by walking
    // config.address_mapping (default "rochrababgco") two chars at a time from the LSB end.
    std::tuple<int, int, int, int, int> decode_address(uint64_t physical_address);
    // No-queue service model: issues the access the instant its bank is free and returns
    // (row_hit/row_miss, latency). Used by model_contention().
    std::pair<std::string, double> access(int channel, int rank, int bank_group, int bank, int row, double timestamp, const std::string& operation);
    // Queue-aware counterpart to access(): caller supplies the bank's current busy-until
    // time explicitly (it isn't known ahead of time once requests can queue). Used by
    // model_contention_with_queue().
    std::pair<std::string, double> access_queue(int channel, int rank, int bank_group, int bank, int row, double timestamp, const std::string& operation, double bank_end_time);
    // JEDEC timing formula: CL/tRTP/CWL/tWR on a row hit; +tRCD/tRP/tCCD/tRTRS penalties
    // on a row miss, bank-group switch, or rank switch respectively.
    double calculate_service_time(int channel, int rank, int bank_group, int bank, int previous_row, int row, const std::string& access_type, const std::string& operation);

    // Main simulation functions
    // Unconstrained (no queue depth limits) pass over `accesses`; returns per-channel
    // average read/write/inter-arrival latency, the last timestamp, row count, and
    // wall-clock execution time.
    std::tuple<std::unordered_map<int, double>, std::unordered_map<int, double>, std::unordered_map<int, double>, double, int, double>
    model_contention(const std::vector<MemoryAccess>& accesses, const std::string& output_file = "", bool write_files = true);

    // Bounded per-channel transaction queue + per-bank command queue (FIFO) pass over
    // `accesses`, modeling queuing/back-pressure; returns per-channel average queue
    // latency, the last timestamp, and wall-clock execution time.
    std::tuple<std::unordered_map<int, double>, double, double>
    model_contention_with_queue(const std::vector<MemoryAccess>& accesses, const std::string& output_file = "", bool write_files = true);

    // Statistics
    // Aggregates row buffer locality, bank-level parallelism, and simulated/input
    // bandwidth across the whole run.
    std::tuple<double, double, double, double, std::unordered_map<int, double>, double, double>
    get_statistics(double last_timestamp, int tot_rows, double total_time_simulated = -1);
    
    // Utility functions
    std::vector<MemoryAccess> read_input_file(const std::string& filename);
    void reset_state();
    void reset_for_queue();
    static MemoryConfig load_memory_parameters(const std::string& filename);
    
    // File I/O
    void write_contention_results(const std::vector<std::vector<std::string>>& results, const std::string& filename);
    void write_queue_results(const std::vector<QueueResult>& results, const std::string& filename);
    void write_timing_csv(const std::string& output_folder, const std::string& app, const std::string& run_number, 
                         const ExecutionTimes& times, double contention_timestamp, double queue_timestamp, bool write_files);
    void write_summary(const std::string& summary_file, const std::string& app, const std::string& run_number,
                      const ExecutionTimes& times, double contention_timestamp, double queue_timestamp,
                      const std::unordered_map<int, double>& avg_read_latency,
                      const std::unordered_map<int, double>& avg_write_latency,
                      const std::unordered_map<int, double>& avg_interarrival,
                      const std::unordered_map<int, double>& avg_queue_latency,
                      double row_buffer_locality, double bank_level_parallelism,
                      double bandwidth_gbps_sim, double bandwidth_gbps_input,
                      double average_latency, double total_time, bool write_files);
};

#endif // DRAM_SIMULATOR_H