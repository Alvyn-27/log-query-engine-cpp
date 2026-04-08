#pragma once
#include "types.hpp"
#include <string>
#include <vector>
#include <stdexcept>
#include <cctype>
#include <algorithm>

namespace lqe {

// ── Tokenizer ─────────────────────────────────────────────────────────────────

enum class TokKind {
    Keyword, Ident, StringLit, NumberLit,
    Star, Comma, LParen, RParen, Op, Eof
};

struct Token {
    TokKind     kind;
    std::string value;
};

static const std::vector<std::string> KEYWORDS = {
    "SELECT","FROM","WHERE","AND","OR","NOT","ORDER","BY",
    "ASC","DESC","LIMIT","LIKE","COUNT","SUM","AVG","MIN","MAX","AS","LOGS","TRUE","FALSE"
};

inline bool is_keyword(const std::string& s) {
    std::string up = s;
    std::transform(up.begin(), up.end(), up.begin(), ::toupper);
    return std::find(KEYWORDS.begin(), KEYWORDS.end(), up) != KEYWORDS.end();
}

inline std::vector<Token> tokenize(const std::string& input) {
    std::vector<Token> tokens;
    size_t i = 0, n = input.size();

    while (i < n) {
        char ch = input[i];

        if (std::isspace(ch)) { ++i; continue; }

        if (ch == '*') { tokens.push_back({TokKind::Star,   "*"}); ++i; continue; }
        if (ch == ',') { tokens.push_back({TokKind::Comma,  ","}); ++i; continue; }
        if (ch == '(') { tokens.push_back({TokKind::LParen, "("}); ++i; continue; }
        if (ch == ')') { tokens.push_back({TokKind::RParen, ")"}); ++i; continue; }

        // Quoted string
        if (ch == '\'' || ch == '"') {
            char q = ch; ++i;
            std::string s;
            while (i < n && input[i] != q) s += input[i++];
            if (i < n) ++i; // closing quote
            tokens.push_back({TokKind::StringLit, s});
            continue;
        }

        // Operators
        if (ch == '!' && i+1 < n && input[i+1] == '=') { tokens.push_back({TokKind::Op, "!="}); i+=2; continue; }
        if (ch == '<' && i+1 < n && input[i+1] == '=') { tokens.push_back({TokKind::Op, "<="}); i+=2; continue; }
        if (ch == '>' && i+1 < n && input[i+1] == '=') { tokens.push_back({TokKind::Op, ">="}); i+=2; continue; }
        if (ch == '=') { tokens.push_back({TokKind::Op, "="}); ++i; continue; }
        if (ch == '<') { tokens.push_back({TokKind::Op, "<"}); ++i; continue; }
        if (ch == '>') { tokens.push_back({TokKind::Op, ">"}); ++i; continue; }

        // Numbers
        if (std::isdigit(ch) || ch == '.') {
            std::string num;
            while (i < n && (std::isdigit(input[i]) || input[i] == '.')) num += input[i++];
            tokens.push_back({TokKind::NumberLit, num});
            continue;
        }

        // Identifiers / keywords
        if (std::isalpha(ch) || ch == '_') {
            std::string word;
            while (i < n && (std::isalnum(input[i]) || input[i] == '_')) word += input[i++];
            std::string up = word;
            std::transform(up.begin(), up.end(), up.begin(), ::toupper);
            if (is_keyword(word))
                tokens.push_back({TokKind::Keyword, up});
            else
                tokens.push_back({TokKind::Ident, word});
            continue;
        }

        ++i; // skip unknown
    }

    tokens.push_back({TokKind::Eof, ""});
    return tokens;
}

// ── Recursive-descent parser ──────────────────────────────────────────────────

class Parser {
public:
    explicit Parser(std::vector<Token> tokens)
        : tokens_(std::move(tokens)), pos_(0) {}

    Query parse_query() {
        expect_keyword("SELECT");
        auto select = parse_select();

        if (try_keyword("FROM"))
            advance(); // consume table name / LOGS

        std::optional<Condition> filter;
        if (try_keyword("WHERE"))
            filter = parse_condition();

        std::optional<OrderBy> order_by;
        if (try_keyword("ORDER")) {
            expect_keyword("BY");
            std::string field = parse_ident();
            SortDir dir = try_keyword("DESC") ? SortDir::Desc : SortDir::Asc;
            if (dir == SortDir::Asc) try_keyword("ASC");
            order_by = OrderBy{field, dir};
        }

        std::optional<size_t> limit;
        if (try_keyword("LIMIT")) {
            auto& tok = peek();
            if (tok.kind != TokKind::NumberLit)
                throw std::runtime_error("Expected number after LIMIT");
            limit = (size_t)std::stoul(advance().value);
        }

        return Query{std::move(select), std::move(filter), std::move(order_by), limit};
    }

private:
    std::vector<Token> tokens_;
    size_t pos_;

    Token& peek() { return tokens_[pos_]; }

    Token advance() {
        Token t = tokens_[pos_];
        if (pos_ + 1 < tokens_.size()) ++pos_;
        return t;
    }

    bool try_keyword(const std::string& kw) {
        if (peek().kind == TokKind::Keyword && peek().value == kw) {
            advance(); return true;
        }
        return false;
    }

    void expect_keyword(const std::string& kw) {
        if (!try_keyword(kw))
            throw std::runtime_error("Expected keyword '" + kw + "', got: " + peek().value);
    }

    std::string parse_ident() {
        auto tok = advance();
        if (tok.kind == TokKind::Ident)    return tok.value;
        if (tok.kind == TokKind::Keyword) {
            std::string lower = tok.value;
            std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
            return lower;
        }
        throw std::runtime_error("Expected identifier, got: " + tok.value);
    }

    SelectClause parse_select() {
        // Aggregate?
        static const std::vector<std::string> agg_kws = {"COUNT","SUM","AVG","MIN","MAX"};
        if (peek().kind == TokKind::Keyword &&
            std::find(agg_kws.begin(), agg_kws.end(), peek().value) != agg_kws.end())
            return SelectAggregates{parse_aggregates()};

        if (peek().kind == TokKind::Star) {
            advance();
            return SelectAll{};
        }

        std::vector<std::string> fields;
        do {
            fields.push_back(parse_ident());
        } while (peek().kind == TokKind::Comma && (advance(), true));
        return SelectFields{std::move(fields)};
    }

    std::vector<AggregateExpr> parse_aggregates() {
        std::vector<AggregateExpr> aggs;
        do {
            auto tok = advance();
            AggFunc func;
            if      (tok.value == "COUNT") func = AggFunc::Count;
            else if (tok.value == "SUM")   func = AggFunc::Sum;
            else if (tok.value == "AVG")   func = AggFunc::Avg;
            else if (tok.value == "MIN")   func = AggFunc::Min;
            else if (tok.value == "MAX")   func = AggFunc::Max;
            else throw std::runtime_error("Unknown aggregate: " + tok.value);

            advance(); // (
            std::string field;
            if (peek().kind == TokKind::Star) { advance(); field = "*"; }
            else field = parse_ident();
            advance(); // )

            std::optional<std::string> alias;
            if (try_keyword("AS")) alias = parse_ident();

            aggs.push_back({func, field, alias});
        } while (peek().kind == TokKind::Comma && (advance(), true));
        return aggs;
    }

    // Pratt-style precedence: OR < AND < NOT < primary
    Condition parse_condition() {
        auto left = parse_and_condition();
        if (try_keyword("OR")) {
            auto right = parse_condition();
            return Condition{std::make_shared<OrCond>(OrCond{left, right})};
        }
        return left;
    }

    Condition parse_and_condition() {
        auto left = parse_not_condition();
        if (try_keyword("AND")) {
            auto right = parse_and_condition();
            return Condition{std::make_shared<AndCond>(AndCond{left, right})};
        }
        return left;
    }

    Condition parse_not_condition() {
        if (try_keyword("NOT")) {
            auto inner = parse_primary_condition();
            return Condition{std::make_shared<NotCond>(NotCond{inner})};
        }
        return parse_primary_condition();
    }

    Condition parse_primary_condition() {
        if (peek().kind == TokKind::LParen) {
            advance();
            auto cond = parse_condition();
            advance(); // )
            return cond;
        }

        std::string field = parse_ident();

        if (try_keyword("LIKE")) {
            auto tok = advance();
            if (tok.kind != TokKind::StringLit)
                throw std::runtime_error("Expected string after LIKE");
            return Condition{Like{field, tok.value}};
        }

        auto op_tok = advance();
        CompareOp op;
        if      (op_tok.value == "=")  op = CompareOp::Eq;
        else if (op_tok.value == "!=") op = CompareOp::Ne;
        else if (op_tok.value == "<")  op = CompareOp::Lt;
        else if (op_tok.value == "<=") op = CompareOp::Lte;
        else if (op_tok.value == ">")  op = CompareOp::Gt;
        else if (op_tok.value == ">=") op = CompareOp::Gte;
        else throw std::runtime_error("Unknown operator: " + op_tok.value);

        auto val_tok = advance();
        QueryValue value;
        if (val_tok.kind == TokKind::StringLit) {
            value = val_tok.value;
        } else if (val_tok.kind == TokKind::NumberLit) {
            if (val_tok.value.find('.') != std::string::npos)
                value = std::stod(val_tok.value);
            else
                value = (int64_t)std::stoll(val_tok.value);
        } else if (val_tok.kind == TokKind::Keyword && val_tok.value == "TRUE") {
            value = true;
        } else if (val_tok.kind == TokKind::Keyword && val_tok.value == "FALSE") {
            value = false;
        } else {
            throw std::runtime_error("Expected value, got: " + val_tok.value);
        }

        return Condition{Comparison{field, op, value}};
    }
};

inline Query parse(const std::string& sql) {
    auto tokens = tokenize(sql);
    Parser p(std::move(tokens));
    return p.parse_query();
}

} // namespace lqe
