# Log Query Engine 🔍 (C++ Port)

A fast, SQL-like query engine for structured log files — C++17 rewrite of the original Rust `lqe` project. Supports parallel filtering, aggregations, sorting, and a live streaming mode.

## Architecture

```
src/
├── main.cpp     — CLI entry point (subcommands: query / stream / generate)
├── types.hpp    — Core types: LogRecord, Query AST, QueryValue (std::variant)
├── parser.hpp   — Tokenizer + recursive-descent SQL parser → AST
├── executor.hpp — Parallel query execution (std::thread work-splitting)
├── engine.hpp   — NDJSON I/O, output formatting, sample log generator
└── stream.hpp   — Live stdin streaming (BoundedQueue + 1-second refresh)
```

### Rust → C++17 mapping

| Rust                        | C++17 equivalent                          |
|-----------------------------|-------------------------------------------|
| `enum QueryValue`           | `std::variant<string,int64_t,double,...>` |
| `Box<Condition>`            | `std::shared_ptr<AndCond/OrCond/NotCond>` |
| `rayon::par_iter()`         | `std::thread` chunk-split + join          |
| `crossbeam_channel::bounded`| `BoundedQueue<T>` (mutex + condvar)       |
| `tokio::time::interval`     | `std::this_thread::sleep_for`             |
| `anyhow::Result`            | `std::optional` / `std::runtime_error`   |
| `serde_json`                | Hand-rolled flat NDJSON parser            |
| `clap`                      | Custom `parse_args()`                     |
| `regex` crate               | `std::regex` (ECMAScript + icase)         |

## Build

```bash
# With CMake (recommended)
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/lqe --help

# Direct compile (single translation unit)
g++ -std=c++17 -O2 -pthread src/main.cpp -o lqe
```

## Usage

### Generate sample logs
```bash
./lqe generate --count 10000 --output sample.log
```

### Run a query
```bash
# All ERROR logs
./lqe query -f sample.log -s "SELECT * FROM logs WHERE level = 'ERROR'"

# High-latency requests
./lqe query -f sample.log -s "SELECT timestamp, service, latency_ms FROM logs WHERE latency_ms > 1500 ORDER BY latency_ms DESC LIMIT 10"

# Aggregates
./lqe query -f sample.log -s "SELECT AVG(latency_ms) AS avg_latency, COUNT(*) AS total FROM logs WHERE level = 'ERROR'"

# LIKE pattern matching
./lqe query -f sample.log -s "SELECT * FROM logs WHERE message LIKE '%timeout%'"

# Compound conditions
./lqe query -f sample.log -s "SELECT service, status_code, latency_ms FROM logs WHERE status_code >= 500 AND latency_ms > 1000"

# JSON output
./lqe query -f sample.log -s "SELECT * FROM logs WHERE level = 'WARN'" -o json
```

### Live streaming mode
```bash
tail -f /var/log/app.log | ./lqe stream -s "SELECT AVG(latency_ms), COUNT(*) FROM logs WHERE level = 'ERROR'"
```

## SQL Support

| Feature          | Syntax                                        |
|------------------|-----------------------------------------------|
| Select all       | `SELECT *`                                    |
| Select fields    | `SELECT timestamp, service, latency_ms`       |
| Aggregates       | `COUNT(*)`, `AVG(f)`, `SUM(f)`, `MIN(f)`, `MAX(f)` |
| Alias            | `AS alias_name`                               |
| Filter           | `WHERE field op value`                        |
| Pattern match    | `WHERE message LIKE '%timeout%'`              |
| Boolean logic    | `AND`, `OR`, `NOT`, parentheses               |
| Sorting          | `ORDER BY field ASC|DESC`                     |
| Row limit        | `LIMIT n`                                     |

## Log Format (NDJSON)

Each line is a flat JSON object:

```json
{"timestamp":"1712345678","level":"ERROR","service":"api-gateway","message":"Connection timeout after retries","status_code":503,"latency_ms":1987.42,"user_id":"u00123"}
```

Built-in fields: `timestamp`, `level`, `service`, `message`, `status_code`, `latency_ms`, `user_id`. Any additional fields are accessible via the `extra` map.
