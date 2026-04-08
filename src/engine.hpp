#pragma once
#include "types.hpp"
#include "parser.hpp"
#include "executor.hpp"
#include <fstream>
#include <sstream>
#include <iostream>
#include <iomanip>
#include <chrono>
#include <ctime>
#include <cmath>
#include <random>
#include <stdexcept>
#include <algorithm>

namespace lqe {

// ── Minimal NDJSON parser ─────────────────────────────────────────────────────
// Parses a single flat JSON object {"key": value, ...}.
// No external dependency — hand-rolled to mirror the zero-copy spirit of
// the Rust version.

inline std::string json_unescape(const std::string& s) {
    std::string out; out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i+1 < s.size()) {
            ++i;
            switch (s[i]) {
                case '"':  out += '"';  break;
                case '\\': out += '\\'; break;
                case '/':  out += '/';  break;
                case 'n':  out += '\n'; break;
                case 'r':  out += '\r'; break;
                case 't':  out += '\t'; break;
                default:   out += s[i]; break;
            }
        } else {
            out += s[i];
        }
    }
    return out;
}

// Returns key-value pairs from a flat JSON object
inline std::vector<std::pair<std::string, std::string>>
parse_json_flat(const std::string& line) {
    std::vector<std::pair<std::string, std::string>> kv;
    size_t i = 0, n = line.size();

    // skip '{'
    while (i < n && line[i] != '{') ++i; ++i;

    while (i < n) {
        // skip whitespace / commas
        while (i < n && (std::isspace(line[i]) || line[i] == ',')) ++i;
        if (i >= n || line[i] == '}') break;

        // parse key
        if (line[i] != '"') break;
        ++i;
        std::string key;
        while (i < n && line[i] != '"') key += line[i++];
        if (i < n) ++i;

        // skip ':'
        while (i < n && (std::isspace(line[i]) || line[i] == ':')) ++i;

        // parse value
        std::string val;
        if (i < n && line[i] == '"') {
            ++i;
            while (i < n && line[i] != '"') {
                if (line[i] == '\\') { val += line[i++]; }
                val += line[i++];
            }
            if (i < n) ++i;
            val = json_unescape(val);
            kv.emplace_back(key, val);
        } else {
            // number / bool / null
            while (i < n && line[i] != ',' && line[i] != '}' && !std::isspace(line[i]))
                val += line[i++];
            kv.emplace_back(key, val);
        }
    }
    return kv;
}

inline std::optional<LogRecord> parse_ndjson_line(const std::string& line) {
    if (line.empty() || line.front() != '{') return std::nullopt;
    try {
        auto kv = parse_json_flat(line);
        LogRecord r;
        for (auto& [k, v] : kv) {
            if      (k == "timestamp")   r.timestamp   = v;
            else if (k == "level")       r.level       = v;
            else if (k == "message")     r.message     = v;
            else if (k == "service")     r.service     = v;
            else if (k == "user_id")     r.user_id     = v;
            else if (k == "latency_ms") {
                try { r.latency_ms = std::stod(v); } catch (...) {}
            }
            else if (k == "status_code") {
                try { r.status_code = (uint16_t)std::stoul(v); } catch (...) {}
            }
            else {
                // extra field: try int → float → string
                try {
                    size_t pos;
                    int64_t iv = std::stoll(v, &pos);
                    if (pos == v.size()) { r.extra[k] = iv; continue; }
                } catch (...) {}
                try {
                    size_t pos;
                    double dv = std::stod(v, &pos);
                    if (pos == v.size()) { r.extra[k] = dv; continue; }
                } catch (...) {}
                if (v == "true")  { r.extra[k] = true;  continue; }
                if (v == "false") { r.extra[k] = false; continue; }
                if (v == "null")  { r.extra[k] = Null{}; continue; }
                r.extra[k] = v;
            }
        }
        return r;
    } catch (...) {
        return std::nullopt;
    }
}

inline std::vector<LogRecord> load_ndjson(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Cannot open file: " + path);

    std::vector<LogRecord> records;
    std::string line;
    while (std::getline(file, line)) {
        // trim
        while (!line.empty() && std::isspace(line.back())) line.pop_back();
        if (line.empty()) continue;
        if (auto r = parse_ndjson_line(line))
            records.push_back(std::move(*r));
        else
            std::cerr << "Skipping malformed line\n";
    }
    return records;
}

// ── Output formatters ─────────────────────────────────────────────────────────

inline void print_table(const ExecutionResult& result) {
    if (auto* rows = std::get_if<RowsResult>(&result)) {
        if (rows->rows.empty()) { std::cout << "(no results)\n"; return; }

        // Compute column widths
        std::vector<size_t> widths(rows->columns.size());
        for (size_t i = 0; i < rows->columns.size(); ++i)
            widths[i] = rows->columns[i].size();
        for (auto& row : rows->rows)
            for (size_t i = 0; i < row.size() && i < widths.size(); ++i)
                widths[i] = std::max(widths[i], std::min(row[i].size(), (size_t)60));

        auto hr_top = [&](char l, char m, char r, char fill) {
            std::cout << l;
            for (size_t i = 0; i < widths.size(); ++i) {
                std::cout << std::string(widths[i]+2, fill);
                std::cout << (i+1 < widths.size() ? m : r);
            }
            std::cout << '\n';
        };

        hr_top('+', '+', '+', '-');

        // Header
        std::cout << '|';
        for (size_t i = 0; i < rows->columns.size(); ++i)
            std::cout << ' ' << std::left << std::setw(widths[i]) << rows->columns[i] << " |";
        std::cout << '\n';

        hr_top('+', '+', '+', '-');

        // Rows
        for (auto& row : rows->rows) {
            std::cout << '|';
            for (size_t i = 0; i < row.size(); ++i) {
                std::string cell = row[i];
                if (cell.size() > widths[i])
                    cell = cell.substr(0, widths[i]-1) + "~";
                std::cout << ' ' << std::left << std::setw(widths[i]) << cell << " |";
            }
            std::cout << '\n';
        }

        hr_top('+', '+', '+', '-');
        std::cout << rows->rows.size() << " row(s)\n";

    } else if (auto* agg = std::get_if<AggregatedResult>(&result)) {
        for (auto& [k, v] : agg->result)
            std::cout << k << ": " << qv_to_string(v) << '\n';
    }
}

inline void print_json(const ExecutionResult& result) {
    if (auto* rows = std::get_if<RowsResult>(&result)) {
        std::cout << "[\n";
        for (size_t ri = 0; ri < rows->rows.size(); ++ri) {
            std::cout << "  {";
            for (size_t i = 0; i < rows->columns.size(); ++i) {
                std::cout << "\"" << rows->columns[i] << "\": \""
                          << rows->rows[ri][i] << "\"";
                if (i+1 < rows->columns.size()) std::cout << ", ";
            }
            std::cout << "}" << (ri+1 < rows->rows.size() ? "," : "") << "\n";
        }
        std::cout << "]\n";
    } else if (auto* agg = std::get_if<AggregatedResult>(&result)) {
        std::cout << "{\n";
        for (size_t i = 0; i < agg->result.size(); ++i) {
            auto& [k, v] = agg->result[i];
            std::cout << "  \"" << k << "\": \"" << qv_to_string(v) << "\""
                      << (i+1 < agg->result.size() ? "," : "") << "\n";
        }
        std::cout << "}\n";
    }
}

// ── File query runner ─────────────────────────────────────────────────────────

inline void run_file_query(const std::string& path,
                           const std::string& sql,
                           const std::string& fmt)
{
    auto query = parse(sql);

    auto t0      = std::chrono::steady_clock::now();
    auto records = load_ndjson(path);
    auto t1      = std::chrono::steady_clock::now();
    auto result  = execute(records, query);
    auto t2      = std::chrono::steady_clock::now();

    uint64_t load_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1-t0).count();
    uint64_t exec_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t2-t1).count();

    size_t matched = std::visit([](const auto& r) {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, RowsResult>)      return r.rows_matched;
        if constexpr (std::is_same_v<T, AggregatedResult>) return r.rows_matched;
        return (size_t)0;
    }, result);

    if (fmt == "json") print_json(result);
    else               print_table(result);

    std::cerr << "\n── Stats ── scanned: " << records.size()
              << "  matched: " << matched
              << "  load: " << load_ms << "ms"
              << "  exec: " << exec_ms << "ms\n";
}

// ── Sample log generator ──────────────────────────────────────────────────────
// LCG PRNG — same algorithm as the Rust version for reproducible output.

inline void generate_sample_logs(const std::string& path, size_t count) {
    static const char* services[]     = {"auth-service","api-gateway","user-service","payment-service","search-service"};
    static const char* levels[]       = {"INFO","INFO","INFO","WARN","ERROR"};
    static const char* messages[]     = {
        "Request processed successfully",
        "Database query executed",
        "Cache miss, fetching from DB",
        "Rate limit threshold approaching",
        "Connection timeout after retries",
        "Authentication token refreshed",
        "Background job completed",
        "Upstream service returned 5xx"
    };
    static const uint16_t status_codes[] = {200,200,200,201,400,401,403,404,500,503};

    std::ofstream file(path);
    if (!file) throw std::runtime_error("Cannot create file: " + path);

    uint64_t rng = 6364136223846793005ULL;
    auto next = [&]() -> size_t {
        rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
        return (size_t)(rng >> 33);
    };

    auto now = std::chrono::system_clock::now();
    uint64_t base_ts = (uint64_t)std::chrono::system_clock::to_time_t(now);

    for (size_t i = 0; i < count; ++i) {
        const char* svc    = services[next() % 5];
        const char* level  = levels[next() % 5];
        const char* msg    = messages[next() % 8];
        uint16_t    status = status_codes[next() % 10];
        double      lat    = (double)(next() % 2000) + (double)(next() % 100) / 100.0;
        uint64_t    uid    = next() % 10000;
        uint64_t    ts     = base_ts - (uint64_t)(count - i);

        file << "{"
             << "\"timestamp\":\"" << ts << "\","
             << "\"level\":\""     << level << "\","
             << "\"service\":\""   << svc << "\","
             << "\"message\":\""   << msg << "\","
             << "\"status_code\":" << status << ","
             << "\"latency_ms\":"  << std::fixed << std::setprecision(2) << lat << ","
             << "\"user_id\":\"u"  << std::setfill('0') << std::setw(5) << uid << "\""
             << "}\n";
    }

    std::cout << "Generated " << count << " log entries to '" << path << "'\n";
}

} // namespace lqe
