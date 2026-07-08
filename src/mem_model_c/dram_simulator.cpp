// Implementation of the DRAMSimulator class declared in dram_simulator.h - see that
// file's header comment and mem_model_c/README.md for context.
#include "dram_simulator.h"
#include <iostream>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <iomanip>
#include <numeric>
#include <set>

DRAMSimulator::DRAMSimulator(const MemoryConfig& cfg) : config(cfg) {
    // Convert timing parameters to nanoseconds
    CL_ns = config.CL * config.tCK;
    tRCD_ns = config.tRCD * config.tCK;
    tRP_ns = config.tRP * config.tCK;
    tRAS_ns = config.tRAS * config.tCK;
    tWR_ns = config.tWR * config.tCK;
    tRTP_ns = config.tRTP * config.tCK;
    CWL_ns = config.CWL * config.tCK;
    tCCD_S_ns = config.tCCD_S * config.tCK;
    tCCD_L_ns = config.tCCD_L * config.tCK;
    tRRD_S_ns = config.tRRD_S * config.tCK;
    tRRD_L_ns = config.tRRD_L * config.tCK;
    tRTRS_ns = config.tRTRS * config.tCK;
    
    // Initialize statistics
    total_blp = 0.0;
    total_blp_samples = 0;
    total_accesses = 0;
    row_hits = 0;
    row_misses = 0;
    request_size_bytes = 64;
    
    reset_state();
}

void DRAMSimulator::reset_state() {
    open_rows.clear();
    bank_service_end_time.clear();
    channel_service_end_time.clear();
    rank_service_end_time.clear();
    last_completion_time.clear();
    previous_channel_state.clear();
    previous_rank_state.clear();
    previous_bg_state.clear();
    previous_bank_state.clear();
    channel_latencies.clear();
    
    total_accesses = 0;
    row_hits = 0;
    row_misses = 0;
    total_blp = 0.0;
    total_blp_samples = 0;
}

void DRAMSimulator::reset_for_queue() {
    // Reset only the structures needed for queue simulation
    bank_service_end_time.clear();
    open_rows.clear();
    channel_service_end_time.clear();
    rank_service_end_time.clear();
    transaction_queues.clear();
    bank_cmd_queue.clear();
    
    // Don't reset statistics as we want to accumulate
}

// Splits a physical address into (channel, rank, bank_group, bank, row) by walking
// config.address_mapping (default "rochrababgco") two characters at a time from the
// least-significant end, assigning each field the next block of bits toward the MSB.
std::tuple<int, int, int, int, int> DRAMSimulator::decode_address(uint64_t physical_address) {
    int num_channel_bits = static_cast<int>(std::log2(config.channels));
    int num_rank_bits = static_cast<int>(std::log2(config.ranks));
    int num_bankgroup_bits = static_cast<int>(std::log2(config.bankgroups));
    int num_banks_per_group_bits = static_cast<int>(std::log2(config.banks_per_group));
    int num_row_bits = static_cast<int>(std::log2(config.rows));
    int num_column_bits = static_cast<int>(std::log2(config.columns));
    
    std::unordered_map<std::string, int> field_widths = {
        {"ch", num_channel_bits}, {"ra", num_rank_bits}, {"bg", num_bankgroup_bits},
        {"ba", num_banks_per_group_bits}, {"ro", num_row_bits}, {"co", num_column_bits}
    };
    std::unordered_map<std::string, int> field_pos = {
        {"ch", 0}, {"ra", 0}, {"bg", 0}, {"ba", 0}, {"ro", 0}, {"co", 0}
    };
    
    int pos = 0;
    for (int i = config.address_mapping.length() - 2; i >= 0; i -= 2) {
        std::string token = config.address_mapping.substr(i, 2);
        field_pos[token] = pos;
        pos += field_widths[token];
    }
    
    int channel = (physical_address >> field_pos["ch"]) & ((1ULL << field_widths["ch"]) - 1);
    int rank = (physical_address >> field_pos["ra"]) & ((1ULL << field_widths["ra"]) - 1);
    int bank_group = (physical_address >> field_pos["bg"]) & ((1ULL << field_widths["bg"]) - 1);
    int bank = (physical_address >> field_pos["ba"]) & ((1ULL << field_widths["ba"]) - 1);
    int row = (physical_address >> field_pos["ro"]) & ((1ULL << field_widths["ro"]) - 1);
    
    return std::make_tuple(channel, rank, bank_group, bank, row);
}

// No-queue path: the request starts service the instant the target bank is free (or
// immediately, if it's already idle by `timestamp`) and runs for calculate_service_time().
// Updates the bank/rank/channel busy-until timestamps and the open row, and samples
// bank-level parallelism (count of banks busy at `timestamp`) for get_statistics().
std::pair<std::string, double> DRAMSimulator::access(int channel, int rank, int bank_group, int bank, int row, double timestamp, const std::string& operation) {
    total_accesses++;
    
    // Check if there's a previous row (default to -1 if not found)
    int previous_row = -1;
    if (open_rows[channel][rank][bank_group].find(bank) != open_rows[channel][rank][bank_group].end()) {
        previous_row = open_rows[channel][rank][bank_group][bank];
    }
    
    std::string access_type = (previous_row == row) ? "row_hit" : "row_miss";
    if (access_type == "row_hit") {
        row_hits++;
    } else {
        row_misses++;
    }
    
    double service_start_time = std::max(timestamp, bank_service_end_time[channel][rank][bank_group][bank]);
    double service_time = calculate_service_time(channel, rank, bank_group, bank, previous_row, row, access_type, operation);
    double completion_time = service_start_time + service_time;
    
    // Update timing structures
    bank_service_end_time[channel][rank][bank_group][bank] = completion_time;
    channel_service_end_time[channel] = std::max(channel_service_end_time[channel], completion_time);
    rank_service_end_time[channel][rank] = std::max(rank_service_end_time[channel][rank], completion_time);
    last_completion_time[channel] = std::max(completion_time, last_completion_time[channel]);
    
    double latency = completion_time - timestamp;
    channel_latencies[channel].push_back(latency);
    
    // Calculate busy banks for BLP
    int busy_banks = 0;
    for (auto& ch_pair : bank_service_end_time) {
        for (auto& rank_pair : ch_pair.second) {
            for (auto& bg_pair : rank_pair.second) {
                for (auto& bank_pair : bg_pair.second) {
                    if (bank_pair.second > timestamp) {
                        busy_banks++;
                    }
                }
            }
        }
    }
    total_blp += busy_banks;
    total_blp_samples++;
    
    // Update state
    open_rows[channel][rank][bank_group][bank] = row;
    previous_channel_state[std::to_string(channel) + "_" + std::to_string(rank) + "_" + std::to_string(bank_group) + "_" + std::to_string(bank)] = channel;
    previous_rank_state[channel] = rank;
    previous_bg_state[std::to_string(channel) + "_" + std::to_string(rank)] = bank_group;
    previous_bank_state[std::to_string(channel) + "_" + std::to_string(rank) + "_" + std::to_string(bank_group)] = bank;
    
    return std::make_pair(access_type, latency);
}

// Queue-aware counterpart to access(): identical timing model, but the caller
// (model_contention_with_queue) passes in the bank's current busy-until time explicitly
// instead of this method reading/updating shared timing state directly, since under
// queuing a bank's next request isn't known until it's dequeued FIFO.
std::pair<std::string, double> DRAMSimulator::access_queue(int channel, int rank, int bank_group, int bank, int row, double timestamp, const std::string& operation, double bank_end_time) {
    // Check if there's a previous row (default to -1 if not found)
    int previous_row = -1;
    if (open_rows[channel][rank][bank_group].find(bank) != open_rows[channel][rank][bank_group].end()) {
        previous_row = open_rows[channel][rank][bank_group][bank];
    }
    
    std::string access_type = (previous_row == row) ? "row_hit" : "row_miss";
    if (access_type == "row_hit") {
        row_hits++;
    } else {
        row_misses++;
    }
    
    double service_start_time = std::max(timestamp, bank_end_time);
    double service_time = calculate_service_time(channel, rank, bank_group, bank, previous_row, row, access_type, operation);
    double completion_time = service_start_time + service_time;
    
    double latency = completion_time - timestamp;
    
    // Update state
    open_rows[channel][rank][bank_group][bank] = row;
    previous_channel_state[std::to_string(channel) + "_" + std::to_string(rank) + "_" + std::to_string(bank_group) + "_" + std::to_string(bank)] = channel;
    previous_rank_state[channel] = rank;
    previous_bg_state[std::to_string(channel) + "_" + std::to_string(rank)] = bank_group;
    previous_bank_state[std::to_string(channel) + "_" + std::to_string(rank) + "_" + std::to_string(bank_group)] = bank;
    
    return std::make_pair(access_type, latency);
}

// Core JEDEC timing formula. Row hit: CL + (read: tRTP | write: CWL+tWR). Row miss:
// (tRP if a different row was open) + tRCD + CL + (read: tRTP | write: CWL+tWR). Plus a
// same-bank-group (tCCD_L) vs different-bank-group (tCCD_S) command spacing penalty, and
// tRTRS if this access switches to a different rank than the previous one on this channel.
double DRAMSimulator::calculate_service_time(int channel, int rank, int bank_group, int /* bank */, int previous_row, int row, const std::string& access_type, const std::string& operation) {
    double service_time = 0.0;
    
    // Check for row conflict
    bool is_row_conflict = (previous_row != -1) && (previous_row != row);
    
    // Determine service time based on row hit or miss
    if (access_type == "row_hit") {
        service_time = CL_ns + (operation == "READ" ? tRTP_ns : CWL_ns + tWR_ns);
    } else {
        if (is_row_conflict) {
            service_time += tRP_ns;  // Precharge if previous row was different
        }
        service_time += tRCD_ns + CL_ns;
        if (operation == "READ") {
            service_time += tRTP_ns;
        } else {
            service_time += CWL_ns + tWR_ns;
        }
    }
    
    // Add bank group delay if accessing the same bank group
    std::string bg_key = std::to_string(channel) + "_" + std::to_string(rank);
    if (previous_bg_state.find(bg_key) != previous_bg_state.end() && previous_bg_state[bg_key] == bank_group) {
        service_time += tCCD_L_ns;
    } else {
        service_time += tCCD_S_ns;
    }
    
    // Add rank switching delay if switching to a different rank
    if (previous_rank_state.find(channel) != previous_rank_state.end() && previous_rank_state[channel] != rank) {
        service_time += tRTRS_ns;
    }
    
    return service_time;
}

std::vector<MemoryAccess> DRAMSimulator::read_input_file(const std::string& filename) {
    std::vector<MemoryAccess> accesses;
    std::ifstream file(filename);
    std::string line;
    
    if (!file.is_open()) {
        std::cerr << "Error: Cannot open file " << filename << std::endl;
        return accesses;
    }
    
    // Skip header
    std::getline(file, line);
    
    while (std::getline(file, line)) {
        // Strip a trailing '\r' left over from CRLF line endings (Python's csv module,
        // used by scripts/home/home_to_dram.py, writes \r\n by default per RFC4180).
        // Without this, the last field on every line (RW) silently keeps a trailing '\r'
        // and never compares equal to "READ", so every access gets mistimed as a write
        // regardless of its actual operation - this was a real, previously-undetected bug.
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::stringstream ss(line);
        std::string cell;
        MemoryAccess access;

        std::getline(ss, access.instruction_pointer, ',');
        std::getline(ss, access.access_type, ',');
        std::getline(ss, access.physical_address, ',');
        std::getline(ss, access.id, ',');
        std::getline(ss, cell, ',');
        access.timestamp = std::stod(cell);
        std::getline(ss, access.rw, ',');

        // Remove quotes if present
        access.physical_address.erase(std::remove(access.physical_address.begin(), access.physical_address.end(), '"'), access.physical_address.end());
        access.rw.erase(std::remove(access.rw.begin(), access.rw.end(), '"'), access.rw.end());
        
        accesses.push_back(access);
    }
    
    return accesses;
}

std::tuple<std::unordered_map<int, double>, std::unordered_map<int, double>, std::unordered_map<int, double>, double, int, double>
// Unconstrained (no queue-depth limits) pass over `accesses`: every access is issued
// back-to-back and serviced as soon as its target bank/rank/channel is free. Returns
// per-channel average read/write/inter-arrival latency plus the last timestamp and row
// count; optionally writes a results_<app>_<run>.csv with one row per access.
DRAMSimulator::model_contention(const std::vector<MemoryAccess>& accesses, const std::string& output_file, bool write_files) {
    auto start_time = std::chrono::high_resolution_clock::now();
    std::cout << "  Starting model_contention..." << std::endl;
    
    std::unordered_map<int, double> read_latency_total;
    std::unordered_map<int, double> write_latency_total;
    std::unordered_map<int, int> read_count;
    std::unordered_map<int, int> write_count;
    std::unordered_map<int, double> interarrival_latency;
    double previous_timestamp = -1;
    
    // Results storage for file writing
    std::vector<std::vector<std::string>> results;
    if (write_files && !output_file.empty()) {
        results.push_back({"Instruction Pointer", "Access Type", "Physical Address", "ID", 
                          "Time Compressed Timestamp (ns)", "RW", "service_latency", "row_hit/miss", 
                          "operation", "channel", "rank", "bank_group", "bank", "row"});
    }
    
    for (const auto& access : accesses) {
        uint64_t physical_address = std::stoull(access.physical_address, nullptr, 16);
        double timestamp = access.timestamp;
        std::string operation = access.rw;
        
        auto [channel, rank, bank_group, bank, row] = decode_address(physical_address);
        auto [access_type, latency] = this->access(channel, rank, bank_group, bank, row, timestamp, operation);
        
        if (operation == "READ") {
            read_latency_total[channel] += latency;
            read_count[channel]++;
        } else {
            write_latency_total[channel] += latency;
            write_count[channel]++;
        }
        
        if (write_files && !output_file.empty()) {
            results.push_back({
                access.instruction_pointer, 
                access.access_type, 
                access.physical_address, 
                access.id,
                std::to_string(access.timestamp), 
                access.rw, 
                std::to_string(latency), 
                access_type,
                operation, 
                std::to_string(channel), 
                std::to_string(rank), 
                std::to_string(bank_group), 
                std::to_string(bank), 
                std::to_string(row)
            });
        }
        
        if (previous_timestamp >= 0) {
            interarrival_latency[channel] += (timestamp - previous_timestamp);
        }
        previous_timestamp = timestamp;
    }
    
    auto end_time = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time);
    double execution_time = duration.count() / 1000.0;
    
    std::cout << "  model_contention execution time: " << std::fixed << std::setprecision(2) 
              << execution_time << " seconds (" << execution_time/60.0 << " minutes)" << std::endl;
    
    // Calculate averages
    std::unordered_map<int, double> avg_read_latency;
    std::unordered_map<int, double> avg_write_latency;
    std::unordered_map<int, double> avg_interarrival;
    
    for (const auto& pair : read_latency_total) {
        int channel = pair.first;
        avg_read_latency[channel] = read_count[channel] > 0 ? pair.second / read_count[channel] : 0.0;
    }
    
    for (const auto& pair : write_latency_total) {
        int channel = pair.first;
        avg_write_latency[channel] = write_count[channel] > 0 ? pair.second / write_count[channel] : 0.0;
    }
    
    for (const auto& pair : interarrival_latency) {
        int channel = pair.first;
        int total_count = read_count[channel] + write_count[channel];
        avg_interarrival[channel] = total_count > 1 ? pair.second / (total_count - 1) : 0.0;
    }
    
    double last_timestamp = accesses.empty() ? 0 : accesses.back().timestamp;
    int total_rows = accesses.size();
    
    std::cout << "  model_contention last timestamp: " << std::fixed << std::setprecision(0) << last_timestamp << std::endl;
    
    // Write results to file if requested
    double file_write_time = 0.0;
    if (write_files && !output_file.empty()) {
        auto file_start = std::chrono::high_resolution_clock::now();
        write_contention_results(results, output_file);
        auto file_end = std::chrono::high_resolution_clock::now();
        auto file_duration = std::chrono::duration_cast<std::chrono::milliseconds>(file_end - file_start);
        file_write_time = file_duration.count() / 1000.0;
        std::cout << "  Results file writing time: " << std::fixed << std::setprecision(2) 
                  << file_write_time << " seconds" << std::endl;
    }
    
    return std::make_tuple(avg_read_latency, avg_write_latency, avg_interarrival, last_timestamp, total_rows, execution_time);
}

std::tuple<std::unordered_map<int, double>, double, double>
// Queue-aware pass over `accesses`: each channel has a bounded transaction_queue and
// each bank a bounded bank_cmd_queue (FIFO, depths from memory_config.ini). An incoming
// access is accepted straight into its target bank's command queue if there's room,
// else it waits in the channel's transaction queue; every access also drains as many
// already-queued, now-completed transactions as possible (bounded by the current
// access's timestamp), backfilling command queues from transaction queues as slots free
// up. This models realistic queuing/back-pressure instead of assuming unlimited issue
// bandwidth like model_contention() does. Optionally writes out_queue_<app>_<run>.csv.
DRAMSimulator::model_contention_with_queue(const std::vector<MemoryAccess>& accesses, const std::string& output_file, bool write_files) {
    auto start_time = std::chrono::high_resolution_clock::now();
    std::cout << "  Starting model_contention_with_queue..." << std::endl;
    
    // Reset DRAM state for queue simulation
    reset_for_queue();
    
    std::vector<QueueResult> results;
    std::unordered_map<int, double> avg_queue_latencies;
    std::unordered_map<int, int> queue_counts;
    double last_timestamp_queue = 0;
    
    for (const auto& access : accesses) {
        uint64_t physical_address = std::stoull(access.physical_address, nullptr, 16);
        double timestamp = access.timestamp;
        std::string operation = access.rw;
        last_timestamp_queue = std::max(last_timestamp_queue, timestamp);
        
        auto [channel, rank, bank_group, bank, row] = decode_address(physical_address);
        
        // Add to bank_cmd_queue or transaction_queues based on queue length
        bool accepted = false;
        if (transaction_queues[channel].size() < static_cast<size_t>(config.transaction_queue_length)) {
            accepted = true;
            int tqueue_length_issue = transaction_queues[channel].size();
            int cmdqueue_length_issue = bank_cmd_queue[channel][rank][bank_group][bank].size();
            std::vector<int> all_tqueue_lengths_issue;
            for (int ch = 0; ch < config.channels; ++ch) {
                all_tqueue_lengths_issue.push_back(transaction_queues[ch].size());
            }
            
            QueueTransaction trans = {physical_address, timestamp, operation, accepted, channel, rank, bank_group, bank, row, tqueue_length_issue, all_tqueue_lengths_issue, cmdqueue_length_issue};
            
            if (bank_cmd_queue[channel][rank][bank_group][bank].size() < static_cast<size_t>(config.cmd_queue_length)) {
                bank_cmd_queue[channel][rank][bank_group][bank].push_back(trans);
            } else {
                transaction_queues[channel].push_back(trans);
            }
        }
        
        // Process queues
        std::vector<int> channels_to_process;
        for (auto& ch_pair : bank_cmd_queue) {
            channels_to_process.push_back(ch_pair.first);
        }
        
        for (int f_channel : channels_to_process) {
            std::vector<int> ranks_to_process;
            for (auto& rank_pair : bank_cmd_queue[f_channel]) {
                ranks_to_process.push_back(rank_pair.first);
            }
            
            for (int f_rank : ranks_to_process) {
                std::vector<int> bgs_to_process;
                for (auto& bg_pair : bank_cmd_queue[f_channel][f_rank]) {
                    bgs_to_process.push_back(bg_pair.first);
                }
                
                for (int f_bank_group : bgs_to_process) {
                    std::vector<int> banks_to_process;
                    for (auto& bank_pair : bank_cmd_queue[f_channel][f_rank][f_bank_group]) {
                        banks_to_process.push_back(bank_pair.first);
                    }
                    
                    for (int f_bank : banks_to_process) {
                        while (!bank_cmd_queue[f_channel][f_rank][f_bank_group][f_bank].empty()) {
                            // Get and process first transaction (FIFO)
                            QueueTransaction& queued_trans = bank_cmd_queue[f_channel][f_rank][f_bank_group][f_bank][0];
                            
                            auto [access_type, lat] = access_queue(queued_trans.channel, queued_trans.rank, queued_trans.bank_group, 
                                                                 queued_trans.bank, queued_trans.row, queued_trans.timestamp, 
                                                                 queued_trans.operation, bank_service_end_time[queued_trans.channel][queued_trans.rank][queued_trans.bank_group][queued_trans.bank]);
                            
                            double output_timestamp = queued_trans.timestamp + lat;
                            if (output_timestamp <= timestamp) {
                                // Remove processed transaction (FIFO)
                                bank_cmd_queue[f_channel][f_rank][f_bank_group][f_bank].erase(bank_cmd_queue[f_channel][f_rank][f_bank_group][f_bank].begin());
                                bank_service_end_time[f_channel][f_rank][f_bank_group][f_bank] = output_timestamp;
                                
                                // Store results
                                QueueResult result = {
                                    queued_trans.physical_address,
                                    queued_trans.timestamp,
                                    output_timestamp,
                                    lat,
                                    queued_trans.accepted,
                                    queued_trans.operation,
                                    static_cast<int>(transaction_queues[queued_trans.channel].size()),
                                    static_cast<int>(bank_cmd_queue[f_channel][f_rank][f_bank_group][f_bank].size()),
                                    queued_trans.channel,
                                    queued_trans.rank,
                                    queued_trans.bank_group,
                                    queued_trans.bank,
                                    queued_trans.all_tqueue_lengths_issue,
                                    queued_trans.tqueue_length_issue,
                                    queued_trans.cmdqueue_length_issue
                                };
                                results.push_back(result);
                                
                                avg_queue_latencies[queued_trans.channel] += lat;
                                queue_counts[queued_trans.channel]++;
                                
                                // Move matching transactions from transaction queue to bank command queue
                                for (int i = transaction_queues[f_channel].size() - 1; i >= 0; --i) {
                                    QueueTransaction& t_trans = transaction_queues[f_channel][i];
                                    if (t_trans.channel == f_channel && t_trans.rank == f_rank && 
                                        t_trans.bank_group == f_bank_group && t_trans.bank == f_bank) {
                                        
                                        if (bank_cmd_queue[f_channel][f_rank][f_bank_group][f_bank].size() < static_cast<size_t>(config.cmd_queue_length)) {
                                            bank_cmd_queue[f_channel][f_rank][f_bank_group][f_bank].push_back(t_trans);
                                            transaction_queues[f_channel].erase(transaction_queues[f_channel].begin() + i);
                                        } else {
                                            break;
                                        }
                                    }
                                }
                            } else {
                                break;
                            }
                        }
                    }
                }
            }
        }
    }
    
    auto end_time = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time);
    double execution_time = duration.count() / 1000.0;
    
    std::cout << "  model_contention_with_queue execution time: " << std::fixed << std::setprecision(2) 
              << execution_time << " seconds (" << execution_time/60.0 << " minutes)" << std::endl;
    std::cout << "  model_contention_with_queue last timestamp: " << std::fixed << std::setprecision(0) << last_timestamp_queue << std::endl;
    
    // Calculate average queue latencies
    std::unordered_map<int, double> avg_queue_latency;
    for (const auto& pair : avg_queue_latencies) {
        int channel = pair.first;
        avg_queue_latency[channel] = queue_counts[channel] > 0 ? pair.second / queue_counts[channel] : 0.0;
    }
    
    // Write to file only if requested
    if (write_files && !output_file.empty()) {
        auto file_start = std::chrono::high_resolution_clock::now();
        write_queue_results(results, output_file);
        auto file_end = std::chrono::high_resolution_clock::now();
        auto file_duration = std::chrono::duration_cast<std::chrono::milliseconds>(file_end - file_start);
        std::cout << "  Queue results file writing time: " << std::fixed << std::setprecision(2) 
                  << file_duration.count() / 1000.0 << " seconds" << std::endl;
    }
    
    return std::make_tuple(avg_queue_latency, last_timestamp_queue, execution_time);
}

std::tuple<double, double, double, double, std::unordered_map<int, double>, double, double> 
// Aggregates stats across the whole run: row buffer locality (row-hit ratio), bank
// level parallelism (average simultaneously-busy banks, sampled once per access in
// access()), and bandwidth computed two ways - against the simulated completion time
// and against the raw input trace's last timestamp.
DRAMSimulator::get_statistics(double last_timestamp, int tot_rows, double total_time_simulated) {
    if (total_time_simulated < 0) {
        total_time_simulated = 0;
        for (const auto& pair : last_completion_time) {
            total_time_simulated = std::max(total_time_simulated, pair.second);
        }
    }
    
    double row_buffer_locality = total_accesses > 0 ? static_cast<double>(row_hits) / total_accesses : 0.0;
    double bank_level_parallelism = total_blp_samples > 0 ? total_blp / total_blp_samples : 0.0;
    
    double total_bytes = total_accesses * request_size_bytes;
    double bandwidth_gbps_sim = total_time_simulated > 0 ? (total_bytes * 1e9) / (total_time_simulated * std::pow(1024, 3)) : 0.0;
    double bandwidth_gbps_input = last_timestamp > 0 ? (tot_rows * request_size_bytes) / last_timestamp : 0.0;
    
    std::unordered_map<int, double> channel_avg_latencies;
    for (const auto& pair : channel_latencies) {
        int channel = pair.first;
        const auto& latencies = pair.second;
        if (!latencies.empty()) {
            double sum = std::accumulate(latencies.begin(), latencies.end(), 0.0);
            channel_avg_latencies[channel] = sum / latencies.size();
        } else {
            channel_avg_latencies[channel] = 0.0;
        }
    }
    
    double average_latency = 0.0;
    if (!channel_avg_latencies.empty()) {
        double sum = 0.0;
        for (const auto& pair : channel_avg_latencies) {
            sum += pair.second;
        }
        average_latency = sum / channel_avg_latencies.size();
    }
    
    return std::make_tuple(row_buffer_locality, bank_level_parallelism, bandwidth_gbps_sim, bandwidth_gbps_input, channel_avg_latencies, average_latency, total_time_simulated);
}

void DRAMSimulator::write_contention_results(const std::vector<std::vector<std::string>>& results, const std::string& filename) {
    std::ofstream file(filename);
    for (const auto& row : results) {
        for (size_t i = 0; i < row.size(); ++i) {
            file << row[i];
            if (i < row.size() - 1) file << ",";
        }
        file << "\n";
    }
    file.close();
}

/*void DRAMSimulator::write_queue_results(const std::vector<QueueResult>& results, const std::string& filename) {
    std::ofstream file(filename);
    
    // Write header
    file << "Physical Address,Input Timestamp (ns),Output Timestamp (ns),Latency (ns),Accepted into Queue,Operation,Tque_completion,CMD_que_completion,Channel,Rank,BG,bank,Tque_issue_all,Tque_issue,CMD_que_issue\n";
    
    // Write data
    for (const auto& result : results) {
        file << "0x" << std::hex << result.physical_address << std::dec << ","
             << result.input_timestamp << ","
             << result.output_timestamp << ","
             << result.latency << ","
             << (result.accepted ? "True" : "False") << ","
             << result.operation << ","
             << result.tqueue_completion << ","
             << result.cmd_queue_completion << ","
             << result.channel << ","
             << result.rank << ","
             << result.bank_group << ","
             << result.bank << ","
             << "\"[";
        
        for (size_t i = 0; i < result.tqueue_issue_all.size(); ++i) {
            file << result.tqueue_issue_all[i];
            if (i < result.tqueue_issue_all.size() - 1) file << " ";
        }
        
        file << "]\","
             << result.tqueue_issue << ","
             << result.cmd_queue_issue << "\n";
    }
    
    file.close();
}*/

void DRAMSimulator::write_queue_results(const std::vector<QueueResult>& results, const std::string& filename) {
    std::ofstream file(filename);
    
    // Write header
    file << "Physical Address,Input Timestamp (ns),Output Timestamp (ns),Latency (ns),Accepted into Queue,Operation,Tque_completion,CMD_que_completion,Channel,Rank,BG,bank,Tque_issue_all,Tque_issue,CMD_que_issue\n";
    
    // Write data
    for (const auto& result : results) {
        // Convert address to hex string
        std::stringstream hex_addr;
        hex_addr << "0x" << std::hex << result.physical_address;
        
        // Convert tqueue_issue_all to string
        std::stringstream tqueue_all_str;
        tqueue_all_str << "\"[";
        for (size_t i = 0; i < result.tqueue_issue_all.size(); ++i) {
            tqueue_all_str << result.tqueue_issue_all[i];
            if (i < result.tqueue_issue_all.size() - 1) tqueue_all_str << " ";
        }
        tqueue_all_str << "]\"";
        
        // Write all fields in a single line
        file << hex_addr.str() << ","
             << std::fixed << std::setprecision(2) << result.input_timestamp << ","
             << std::fixed << std::setprecision(2) << result.output_timestamp << ","
             << std::fixed << std::setprecision(2) << result.latency << ","
             << (result.accepted ? "True" : "False") << ","
             << result.operation << ","
             << result.tqueue_completion << ","
             << result.cmd_queue_completion << ","
             << result.channel << ","
             << result.rank << ","
             << result.bank_group << ","
             << result.bank << ","
             << tqueue_all_str.str() << ","
             << result.tqueue_issue << ","
             << result.cmd_queue_issue << "\n";
    }
    
    file.close();
}

MemoryConfig DRAMSimulator::load_memory_parameters(const std::string& filename) {
    MemoryConfig config;
    std::ifstream file(filename);
    std::string line;
    
    if (!file.is_open()) {
        std::cerr << "Warning: Cannot open config file " << filename << ", using default values" << std::endl;
        // Return default configuration
        config.channels = 1;
        config.ranks = 1;
        config.bankgroups = 4;
        config.banks_per_group = 4;
        config.rows = 65536;
        config.columns = 1024;
        config.channel_size_mb = 1024;
        config.dram_size_mb = 1024;
        config.transaction_queue_length = 32;
        config.cmd_queue_length = 8;
        config.cmd_queue_per = "bank";
        config.tCK = 0.625;
        config.CL = 22;
        config.tRCD = 22;
        config.tRP = 22;
        config.tRAS = 52;
        config.tWR = 24;
        config.tRTP = 12;
        config.CWL = 20;
        config.tCCD_S = 4;
        config.tCCD_L = 8;
        config.tRRD_S = 4;
        config.tRRD_L = 9;
        config.tRTRS = 2;
        config.address_mapping = "rochrababgco";
        return config;
    }
    
    bool in_memory_section = false;
    while (std::getline(file, line)) {
        // Remove whitespace
        line.erase(std::remove_if(line.begin(), line.end(), ::isspace), line.end());
        
        if (line == "[MemoryParameters]") {
            in_memory_section = true;
            continue;
        }
        
        if (line.empty() || line[0] == '#' || !in_memory_section) continue;
        
        if (line[0] == '[' && line != "[MemoryParameters]") {
            in_memory_section = false;
            continue;
        }
        
        size_t pos = line.find('=');
        if (pos == std::string::npos) continue;
        
        std::string key = line.substr(0, pos);
        std::string value = line.substr(pos + 1);
        
        // Parse configuration values
        if (key == "channels") config.channels = std::stoi(value);
        else if (key == "ranks") config.ranks = std::stoi(value);
        else if (key == "bankgroups") config.bankgroups = std::stoi(value);
        else if (key == "banks_per_group") config.banks_per_group = std::stoi(value);
        else if (key == "rows") config.rows = std::stoi(value);
        else if (key == "columns") config.columns = std::stoi(value);
        else if (key == "channel_size_mb") config.channel_size_mb = std::stoi(value);
        else if (key == "dram_size_mb") config.dram_size_mb = std::stoi(value);
        else if (key == "transaction_queue_length") config.transaction_queue_length = std::stoi(value);
        else if (key == "cmd_queue_length") config.cmd_queue_length = std::stoi(value);
        else if (key == "cmd_queue_per") config.cmd_queue_per = value;
        else if (key == "tCK") config.tCK = std::stod(value);
        else if (key == "CL") config.CL = std::stoi(value);
        else if (key == "tRCD") config.tRCD = std::stoi(value);
        else if (key == "tRP") config.tRP = std::stoi(value);
        else if (key == "tRAS") config.tRAS = std::stoi(value);
        else if (key == "tWR") config.tWR = std::stoi(value);
        else if (key == "tRTP") config.tRTP = std::stoi(value);
        else if (key == "CWL") config.CWL = std::stoi(value);
        else if (key == "tCCD_S") config.tCCD_S = std::stoi(value);
        else if (key == "tCCD_L") config.tCCD_L = std::stoi(value);
        else if (key == "tRRD_S") config.tRRD_S = std::stoi(value);
        else if (key == "tRRD_L") config.tRRD_L = std::stoi(value);
        else if (key == "tRTRS") config.tRTRS = std::stoi(value);
        else if (key == "address_mapping") config.address_mapping = value;
    }
    
    return config;
}

void DRAMSimulator::write_timing_csv(const std::string& output_folder, const std::string& app, const std::string& run_number, 
                                    const ExecutionTimes& times, double contention_timestamp, double queue_timestamp, bool write_files) {
    std::string timing_csv = output_folder + "/execution_times.csv";
    bool file_exists = std::ifstream(timing_csv).good();
    
    std::ofstream csvfile(timing_csv, std::ios::app);
    if (!file_exists) {
        csvfile << "App,Run,Write_Files,Contention_Time_Seconds,Contention_Time_Minutes,Contention_Last_Timestamp,Queue_Time_Seconds,Queue_Time_Minutes,Queue_Last_Timestamp,Total_Time_Seconds,Total_Time_Minutes,Contention_File_Write_Time,Queue_File_Write_Time\n";
    }
    
    double total_time = times.contention_time + times.queue_time;
    csvfile << app << "," << run_number << "," << (write_files ? "True" : "False") << ","
            << std::fixed << std::setprecision(2) << times.contention_time << "," << times.contention_time/60.0 << ","
            << std::fixed << std::setprecision(0) << contention_timestamp << ","
            << std::fixed << std::setprecision(2) << times.queue_time << "," << times.queue_time/60.0 << ","
            << std::fixed << std::setprecision(0) << queue_timestamp << ","
            << std::fixed << std::setprecision(2) << total_time << "," << total_time/60.0 << ","
            << times.contention_file_write_time << "," << times.queue_file_write_time << "\n";
    
    csvfile.close();
}

