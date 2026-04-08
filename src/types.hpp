#pragma once
#include <string>
#include <variant>
#include <vector>
#include <optional>
#include <unordered_map>
#include <memory>
#include <functional>

namespace lqe {

// ── QueryValue ────────────────────────────────────────────────────────────────
// Runtime value type used during query evaluation.
// Mirrors Rust enum QueryValue { Str, Int, Float, Bool, Null }

struct Null {};

using QueryValue = std::variant<std::string, int64_t, double, bool, Null>;

inline std::string qv_to_string(const QueryValue& v) {
    return std::visit([](const auto& x) -> std::string {
        using T = std::decay_t<decltype(x)>;
        if constexpr (std::is_same_v<T, std::string>) return x;
        if constexpr (std::is_same_v<T, int64_t>)    return std::to_string(x);
        if constexpr (std::is_same_v<T, double>) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.2f", x);
            return buf;
        }
        if constexpr (std::is_same_v<T, bool>) return x ? "true" : "false";
        if constexpr (std::is_same_v<T, Null>) return "NULL";
        return "";
    }, v);
}

inline bool qv_is_null(const QueryValue& v) {
    return std::holds_alternative<Null>(v);
}

// Coerce int↔float for comparisons
inline std::pair<QueryValue, QueryValue> coerce(QueryValue l, QueryValue r) {
    if (std::holds_alternative<int64_t>(l) && std::holds_alternative<double>(r))
        return { (double)std::get<int64_t>(l), r };
    if (std::holds_alternative<double>(l) && std::holds_alternative<int64_t>(r))
        return { l, (double)std::get<int64_t>(r) };
    return { l, r };
}

// Total ordering for sorting / min / max
inline int qv_compare(const QueryValue& a, const QueryValue& b) {
    auto [la, ra] = coerce(a, b);
    if (std::holds_alternative<int64_t>(la) && std::holds_alternative<int64_t>(ra))
        return (std::get<int64_t>(la) > std::get<int64_t>(ra)) - (std::get<int64_t>(la) < std::get<int64_t>(ra));
    if (std::holds_alternative<double>(la) && std::holds_alternative<double>(ra)) {
        double diff = std::get<double>(la) - std::get<double>(ra);
        return (diff > 0) - (diff < 0);
    }
    if (std::holds_alternative<std::string>(la) && std::holds_alternative<std::string>(ra)) {
        auto& sl = std::get<std::string>(la);
        auto& sr = std::get<std::string>(ra);
        return (sl > sr) - (sl < sr);
    }
    return 0;
}

// ── LogRecord ─────────────────────────────────────────────────────────────────
// A single structured log entry parsed from NDJSON.

struct LogRecord {
    std::optional<std::string> timestamp;
    std::optional<std::string> level;
    std::optional<std::string> message;
    std::optional<std::string> service;
    std::optional<double>      latency_ms;
    std::optional<uint16_t>    status_code;
    std::optional<std::string> user_id;
    std::unordered_map<std::string, QueryValue> extra;

    QueryValue get_field(const std::string& field) const {
        if (field == "timestamp")   return timestamp   ? QueryValue(*timestamp)  : QueryValue(Null{});
        if (field == "level")       return level       ? QueryValue(*level)      : QueryValue(Null{});
        if (field == "message")     return message     ? QueryValue(*message)    : QueryValue(Null{});
        if (field == "service")     return service     ? QueryValue(*service)    : QueryValue(Null{});
        if (field == "user_id")     return user_id     ? QueryValue(*user_id)    : QueryValue(Null{});
        if (field == "latency_ms")  return latency_ms  ? QueryValue(*latency_ms) : QueryValue(Null{});
        if (field == "status_code") return status_code ? QueryValue((int64_t)*status_code) : QueryValue(Null{});
        auto it = extra.find(field);
        return it != extra.end() ? it->second : QueryValue(Null{});
    }
};

// ── AST ───────────────────────────────────────────────────────────────────────

enum class CompareOp { Eq, Ne, Lt, Lte, Gt, Gte };
enum class SortDir   { Asc, Desc };
enum class AggFunc   { Count, Sum, Avg, Min, Max };

inline std::string agg_name(AggFunc f) {
    switch(f) {
        case AggFunc::Count: return "COUNT";
        case AggFunc::Sum:   return "SUM";
        case AggFunc::Avg:   return "AVG";
        case AggFunc::Min:   return "MIN";
        case AggFunc::Max:   return "MAX";
    }
    return "";
}

struct AggregateExpr {
    AggFunc func;
    std::string field;
    std::optional<std::string> alias;
};

// Condition nodes — recursive variant tree (mirrors Rust Box<Condition>)
struct Comparison { std::string field; CompareOp op; QueryValue value; };
struct Like        { std::string field; std::string pattern; };
struct AndCond;
struct OrCond;
struct NotCond;

using ConditionKind = std::variant<Comparison, Like,
                                   std::shared_ptr<AndCond>,
                                   std::shared_ptr<OrCond>,
                                   std::shared_ptr<NotCond>>;
struct Condition    { ConditionKind kind; };
struct AndCond      { Condition left; Condition right; };
struct OrCond       { Condition left; Condition right; };
struct NotCond      { Condition inner; };

struct OrderBy  { std::string field; SortDir direction; };

// SelectClause variants
struct SelectAll   {};
struct SelectFields   { std::vector<std::string> fields; };
struct SelectAggregates { std::vector<AggregateExpr> aggs; };
using SelectClause = std::variant<SelectAll, SelectFields, SelectAggregates>;

struct Query {
    SelectClause select;
    std::optional<Condition> filter;
    std::optional<OrderBy>   order_by;
    std::optional<size_t>    limit;
};

// ── Query stats ───────────────────────────────────────────────────────────────
struct QueryStats {
    size_t rows_scanned = 0;
    size_t rows_matched = 0;
    uint64_t load_ms    = 0;
    uint64_t exec_ms    = 0;
};

} // namespace lqe
