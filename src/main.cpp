/**
 * Log Query Engine — C++ rewrite of the Rust lqe project
 *
 * Faithfully ports every module from Rust to idiomatic modern C++17:
 *   parser.hpp   ← parser.rs   (recursive-descent tokenizer + AST builder)
 *   types.hpp    ← types.rs    (QueryValue variant, LogRecord, Query AST)
 *   executor.hpp ← executor.rs (parallel filter via std::thread, aggregation)
 *   engine.hpp   ← engine.rs   (NDJSON I/O, table/JSON output, log generator)
 *   stream.hpp   ← stream.rs   (live stdin streaming, 1-second refresh)
 *
 * Build:
 *   g++ -std=c++17 -O2 -pthread src/main.cpp -o lqe
 *
 * Usage:
 *   ./lqe generate --count 10000 --output sample.log
 *   ./lqe query -f sample.log -s "SELECT * FROM logs WHERE level = 'ERROR'"
 *   ./lqe query -f sample.log -s "SELECT AVG(latency_ms), COUNT(*) FROM logs WHERE status_code >= 500"
 *   ./lqe query -f sample.log -s "SELECT service, latency_ms FROM logs ORDER BY latency_ms DESC LIMIT 10"
 *   ./lqe query -f sample.log -s "SELECT * FROM logs WHERE message LIKE '%timeout%'"
 *   tail -f /var/log/app.log | ./lqe stream -s "SELECT COUNT(*) FROM logs WHERE level = 'ERROR'"
 */

#include "engine.hpp"
#include "stream.hpp"
#include <iostream>
#include <string>
#include <cstring>
#include <stdexcept>

// ── Minimal argument parser (replaces clap) ───────────────────────────────────

struct Args {
    std::string subcommand;  // query | stream | generate
    std::string file;        // -f / --file
    std::string sql;         // -s / --sql
    std::string output_fmt;  // -o / --output  (table | json)
    size_t      count  = 1000;
    std::string outfile = "sample.log";
};

inline void usage(const char* argv0) {
    std::cerr
        << "Usage:\n"
        << "  " << argv0 << " query    -f <file> -s <sql> [-o table|json]\n"
        << "  " << argv0 << " stream   -s <sql>\n"
        << "  " << argv0 << " generate [-c <count>] [-o <output_file>]\n";
}

inline Args parse_args(int argc, char** argv) {
    if (argc < 2) { usage(argv[0]); std::exit(1); }

    Args args;
    args.subcommand = argv[1];
    args.output_fmt = "table";

    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if ((a == "-f" || a == "--file")   && i+1 < argc) { args.file       = argv[++i]; }
        else if ((a == "-s" || a == "--sql") && i+1 < argc) { args.sql        = argv[++i]; }
        else if ((a == "-o" || a == "--output") && i+1 < argc) {
            std::string next = argv[i+1];
            // --output for generate is the output file; for query it's format
            if (args.subcommand == "generate") args.outfile    = argv[++i];
            else                               args.output_fmt = argv[++i];
        }
        else if ((a == "-c" || a == "--count") && i+1 < argc) {
            args.count = std::stoul(argv[++i]);
        }
    }
    return args;
}

// ── Entry point ───────────────────────────────────────────────────────────────

int main(int argc, char** argv) {
    try {
        auto args = parse_args(argc, argv);

        if (args.subcommand == "query") {
            if (args.file.empty()) throw std::runtime_error("Missing -f <file>");
            if (args.sql.empty())  throw std::runtime_error("Missing -s <sql>");
            lqe::run_file_query(args.file, args.sql, args.output_fmt);

        } else if (args.subcommand == "stream") {
            if (args.sql.empty()) throw std::runtime_error("Missing -s <sql>");
            lqe::run_stream_query(args.sql);

        } else if (args.subcommand == "generate") {
            lqe::generate_sample_logs(args.outfile, args.count);

        } else {
            std::cerr << "Unknown subcommand: " << args.subcommand << "\n";
            usage(argv[0]);
            return 1;
        }

    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
