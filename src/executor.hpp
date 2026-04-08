#pragma once
#include "types.hpp"
#include <vector>
#include <string>
#include <unordered_map>
#include <algorithm>
#include <numeric>
#include <regex>
#include <mutex>
#include <thread>
#include <future>
#include <stdexcept>
#include <cmath>

namespace lqe {

// ── Result types ──────────────────────────────────────────────────────────────

struct RowsResult {
    std::vector<std::string>              columns;
    std::vector<std::vector<std::string>> rows;
    size_t rows_matched;
};

struct AggregatedResult {
    std::vector<std::pair<std::string, QueryValue>> result; // ordered pairs
    size_t rows_matched;
};

using ExecutionResult = std::variant<RowsResult, AggregatedResult>;

// ── Condition evaluation ──────────────────────────────────────────────────────

bool eval_condition(const LogRecord& record, const Condition& cond);

inline bool compare_values(const QueryValue& left, CompareOp op, const QueryValue& right) {
    auto [l, r] = coerce(left, right);
    int cmp = qv_compare(l, r);
    switch (op) {
        case CompareOp::Eq:  return cmp == 0;
        case CompareOp::Ne:  return cmp != 0;
        case CompareOp::Lt:  return cmp <  0;
        case CompareOp::Lte: return cmp <= 0;
        case CompareOp::Gt:  return cmp >  0;
        case CompareOp::Gte: return cmp >= 0;
    }
    return false;
}

// Convert LIKE pattern (% = .*, _ = .) to regex
inline std::string like_to_regex(const std::string& pattern) {
    std::string re;
    for (char c : pattern) {
        if (c == '%')      re += ".*";
        else if (c == '_') re += ".";
        else if (std::string("^$.|?*+()[]{}\\").find(c) != std::string::npos)
            re += std::string("\\") + c;
        else
            re += c;
    }
    return re;
}

inline bool eval_condition(const LogRecord& record, const Condition& cond) {
    return std::visit([&](const auto& kind) -> bool {
        using T = std::decay_t<decltype(kind)>;

        if constexpr (std::is_same_v<T, Comparison>) {
            auto rv = record.get_field(kind.field);
            return compare_values(rv, kind.op, kind.value);
        }
        if constexpr (std::is_same_v<T, Like>) {
            auto rv = record.get_field(kind.field);
            std::string s = qv_to_string(rv);
            try {
                std::regex re(like_to_regex(kind.pattern),
                              std::regex::ECMAScript | std::regex::icase);
                return std::regex_search(s, re);
            } catch (...) { return false; }
        }
        if constexpr (std::is_same_v<T, std::shared_ptr<AndCond>>) {
            return eval_condition(record, kind->left) &&
                   eval_condition(record, kind->right);
        }
        if constexpr (std::is_same_v<T, std::shared_ptr<OrCond>>) {
            return eval_condition(record, kind->left) ||
                   eval_condition(record, kind->right);
        }
        if constexpr (std::is_same_v<T, std::shared_ptr<NotCond>>) {
            return !eval_condition(record, kind->inner);
        }
        return true;
    }, cond.kind);
}

// ── Parallel filter using std::thread ────────────────────────────────────────
// Mirrors rayon::par_iter() from executor.rs.
// Splits records into N chunks (one per hardware thread), filters in parallel,
// then merges results maintaining original order.

inline std::vector<const LogRecord*> parallel_filter(
    const std::vector<LogRecord>& records,
    const std::optional<Condition>& filter)
{
    if (records.empty()) return {};

    const size_t n_threads = std::max(1u, std::thread::hardware_concurrency());
    const size_t chunk     = (records.size() + n_threads - 1) / n_threads;

    // Each thread writes to its own output slot → no mutex needed
    std::vector<std::vector<const LogRecord*>> partial(n_threads);
    std::vector<std::thread> threads;
    threads.reserve(n_threads);

    for (size_t t = 0; t < n_threads; ++t) {
        size_t lo = t * chunk;
        size_t hi = std::min(lo + chunk, records.size());
        if (lo >= hi) break;

        threads.emplace_back([&, t, lo, hi]() {
            for (size_t i = lo; i < hi; ++i) {
                if (!filter || eval_condition(records[i], *filter))
                    partial[t].push_back(&records[i]);
            }
        });
    }
    for (auto& th : threads) th.join();

    // Merge in order (preserves document order within each chunk)
    std::vector<const LogRecord*> matched;
    matched.reserve(records.size());
    for (auto& p : partial)
        for (auto* r : p)
            matched.push_back(r);

    return matched;
}

// ── Aggregation ───────────────────────────────────────────────────────────────

inline double to_double(const QueryValue& v) {
    if (std::holds_alternative<int64_t>(v)) return (double)std::get<int64_t>(v);
    if (std::holds_alternative<double>(v))  return std::get<double>(v);
    return std::numeric_limits<double>::quiet_NaN();
}

inline std::vector<std::pair<std::string, QueryValue>>
compute_aggregates(const std::vector<const LogRecord*>& records,
                   const std::vector<AggregateExpr>& aggs)
{
    std::vector<std::pair<std::string, QueryValue>> result;

    for (auto& agg : aggs) {
        std::string key = agg.alias.value_or(agg_name(agg.func) + "(" + agg.field + ")");
        QueryValue  val;

        switch (agg.func) {
            case AggFunc::Count:
                val = (int64_t)records.size();
                break;

            case AggFunc::Sum: {
                double sum = 0;
                for (auto* r : records) {
                    double v = to_double(r->get_field(agg.field));
                    if (!std::isnan(v)) sum += v;
                }
                val = sum;
                break;
            }

            case AggFunc::Avg: {
                double sum = 0; size_t cnt = 0;
                for (auto* r : records) {
                    double v = to_double(r->get_field(agg.field));
                    if (!std::isnan(v)) { sum += v; ++cnt; }
                }
                val = cnt > 0 ? QueryValue(sum / cnt) : QueryValue(Null{});
                break;
            }

            case AggFunc::Min: {
                const QueryValue* best = nullptr;
                for (auto* r : records) {
                    // We need a stable ref — store a local copy per iteration
                    // then compare. We accumulate into result after the loop.
                    (void)r; // handled below
                }
                // Re-do cleanly:
                QueryValue mn = Null{};
                for (auto* r : records) {
                    auto v = r->get_field(agg.field);
                    if (qv_is_null(v)) continue;
                    if (qv_is_null(mn) || qv_compare(v, mn) < 0) mn = v;
                }
                val = mn;
                break;
            }

            case AggFunc::Max: {
                QueryValue mx = Null{};
                for (auto* r : records) {
                    auto v = r->get_field(agg.field);
                    if (qv_is_null(v)) continue;
                    if (qv_is_null(mx) || qv_compare(v, mx) > 0) mx = v;
                }
                val = mx;
                break;
            }
        }

        result.emplace_back(key, val);
    }
    return result;
}

// ── Row projection ────────────────────────────────────────────────────────────

inline std::vector<std::string> default_columns() {
    return {"timestamp","level","service","status_code","latency_ms","message"};
}

inline std::vector<std::string> record_to_row(
    const LogRecord& r,
    const std::vector<std::string>& cols)
{
    std::vector<std::string> row;
    row.reserve(cols.size());
    for (auto& c : cols)
        row.push_back(qv_to_string(r.get_field(c)));
    return row;
}

// ── Top-level execute ─────────────────────────────────────────────────────────

inline ExecutionResult execute(const std::vector<LogRecord>& records, const Query& query) {
    // 1. Parallel filter
    auto matched = parallel_filter(records, query.filter);
    size_t rows_matched = matched.size();

    // 2. Sort
    if (query.order_by) {
        auto& ob = *query.order_by;
        std::stable_sort(matched.begin(), matched.end(),
            [&](const LogRecord* a, const LogRecord* b) {
                int cmp = qv_compare(a->get_field(ob.field), b->get_field(ob.field));
                return ob.direction == SortDir::Desc ? cmp > 0 : cmp < 0;
            });
    }

    // 3. Limit
    if (query.limit && matched.size() > *query.limit)
        matched.resize(*query.limit);

    // 4. Project / aggregate
    return std::visit([&](const auto& sel) -> ExecutionResult {
        using T = std::decay_t<decltype(sel)>;

        if constexpr (std::is_same_v<T, SelectAll>) {
            auto cols = default_columns();
            std::vector<std::vector<std::string>> rows;
            rows.reserve(matched.size());
            for (auto* r : matched) rows.push_back(record_to_row(*r, cols));
            return RowsResult{cols, std::move(rows), rows_matched};
        }

        if constexpr (std::is_same_v<T, SelectFields>) {
            auto cols = sel.fields;
            std::vector<std::vector<std::string>> rows;
            rows.reserve(matched.size());
            for (auto* r : matched) rows.push_back(record_to_row(*r, cols));
            return RowsResult{cols, std::move(rows), rows_matched};
        }

        if constexpr (std::is_same_v<T, SelectAggregates>) {
            auto agg_result = compute_aggregates(matched, sel.aggs);
            return AggregatedResult{std::move(agg_result), rows_matched};
        }

        throw std::runtime_error("Unknown select clause");
    }, query.select);
}

} // namespace lqe
