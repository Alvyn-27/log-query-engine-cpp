#pragma once
#include "types.hpp"
#include "parser.hpp"
#include "executor.hpp"
#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <chrono>
#include <queue>
#include <csignal>

namespace lqe {

// ── Lock-free-style bounded queue ─────────────────────────────────────────────
// Mirrors crossbeam_channel::bounded() from stream.rs.
// Uses a mutex + condition_variable (std:: equivalent of tokio::select! + channel).

template<typename T>
class BoundedQueue {
public:
    explicit BoundedQueue(size_t cap) : cap_(cap) {}

    bool push(T item) {
        std::unique_lock<std::mutex> lock(mu_);
        if (queue_.size() >= cap_) return false; // drop if full (backpressure)
        queue_.push(std::move(item));
        cv_.notify_one();
        return true;
    }

    bool try_pop(T& out) {
        std::unique_lock<std::mutex> lock(mu_);
        if (queue_.empty()) return false;
        out = std::move(queue_.front());
        queue_.pop();
        return true;
    }

    void drain(std::vector<T>& out) {
        std::unique_lock<std::mutex> lock(mu_);
        while (!queue_.empty()) {
            out.push_back(std::move(queue_.front()));
            queue_.pop();
        }
    }

    void close() { closed_.store(true); cv_.notify_all(); }
    bool is_closed() const { return closed_.load(); }

private:
    std::mutex              mu_;
    std::condition_variable cv_;
    std::queue<T>           queue_;
    size_t                  cap_;
    std::atomic<bool>       closed_{false};
};

// ── Stream query runner ───────────────────────────────────────────────────────
// Reads NDJSON from stdin on a background thread.
// Main thread refreshes query results every second (mirrors tokio::interval).

inline void run_stream_query(const std::string& sql) {
    auto query = parse(sql);

    BoundedQueue<LogRecord> channel(4096);

    // Stdin reader thread (mirrors the tokio::spawn blocking thread in stream.rs)
    std::thread reader([&channel]() {
        std::string line;
        while (std::getline(std::cin, line)) {
            // trim trailing whitespace
            while (!line.empty() && std::isspace(line.back())) line.pop_back();
            if (line.empty()) continue;
            if (auto r = parse_ndjson_line(line))
                channel.push(std::move(*r));
        }
        channel.close();
    });
    reader.detach();

    std::vector<LogRecord> buffer;
    size_t total_ingested = 0;

    std::cout << "Streaming mode — paste/pipe NDJSON log lines. Results refresh every second.\n";
    std::cout << "Press Ctrl+C to stop.\n\n";

    while (true) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        // Drain channel into buffer
        std::vector<LogRecord> fresh;
        channel.drain(fresh);
        total_ingested += fresh.size();
        for (auto& r : fresh) buffer.push_back(std::move(r));

        if (buffer.empty()) {
            if (channel.is_closed()) break;
            continue;
        }

        // Clear screen
        std::cout << "\033[2J\033[H";
        std::cout << "── Live Query Result ── ingested: " << total_ingested << " records\n\n";

        auto result = execute(buffer, query);

        if (auto* rows = std::get_if<RowsResult>(&result)) {
            std::cout << "Matched: " << rows->rows_matched << "/" << total_ingested << "\n";
            for (auto& c : rows->columns) std::cout << c << "\t|\t";
            std::cout << "\n" << std::string(80, '-') << "\n";
            size_t shown = std::min(rows->rows.size(), (size_t)20);
            for (size_t i = 0; i < shown; ++i) {
                for (auto& cell : rows->rows[i]) std::cout << cell << "\t|\t";
                std::cout << "\n";
            }
            if (rows->rows.size() > 20)
                std::cout << "... and " << rows->rows.size()-20 << " more rows\n";

        } else if (auto* agg = std::get_if<AggregatedResult>(&result)) {
            std::cout << "Matched: " << agg->rows_matched << "/" << total_ingested << "\n";
            for (auto& [k, v] : agg->result)
                std::cout << "  " << k << ": " << qv_to_string(v) << "\n";
        }

        if (channel.is_closed() && fresh.empty()) break;
    }
}

} // namespace lqe
