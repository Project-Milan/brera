#include "brera/expression.hpp"

#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace brera {

using Value = nlohmann::json;

std::string numberText(double d) {
    if (d == static_cast<double>(static_cast<long long>(d))) return std::to_string(static_cast<long long>(d));
    char buf[64];
    auto r = std::to_chars(buf, buf + sizeof buf, d);
    return std::string(buf, r.ptr);
}

namespace {

void trim(std::string& s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
}

// Parses a bareword/number/bool/quoted token into a JSON literal, matching the order in
// Quoted string, then int, float, bool, else bareword string.
Value parseLiteralToken(const std::string& t) {
    if (t.size() >= 2 && (t.front() == '"' || t.front() == '\'') && t.back() == t.front())
        return t.substr(1, t.size() - 2); // quoted string
    // int
    if (!t.empty()) {
        char* end = nullptr;
        long iv = std::strtol(t.c_str(), &end, 10);
        if (*end == '\0') return static_cast<long long>(iv);
        end = nullptr;
        float fv = std::strtof(t.c_str(), &end);
        if (*end == '\0' && end != t.c_str()) return static_cast<double>(fv);
    }
    if (t == "true") return true;
    if (t == "false") return false;
    return t; // bareword string
}

// --- value coercions -------
bool asBool(const Value& v) {
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number()) return v.get<double>() != 0.0;
    if (v.is_string()) return v.get<std::string>() == "true";
    return false;
}
double asNum(const Value& v) {
    if (v.is_number()) return v.get<double>();
    if (v.is_boolean()) return v.get<bool>() ? 1.0 : 0.0;
    if (v.is_string()) {
        try {
            return std::stod(v.get<std::string>());
        } catch (...) {
            return 0.0;
        }
    }
    return 0.0;
}
std::string asStr(const Value& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
    if (v.is_number_integer()) return std::to_string(v.get<long long>());
    if (v.is_number()) return numberText(v.get<double>());
    return v.is_null() ? std::string{} : v.dump();
}

// `format * value`: a printf conversion applied to the value — the packs' '%.3s' * #text keeps the
// first three characters; %d / %i an integer, %f / %e / %g a number (with precision), %s text.
Value formatValue(const std::string& fmt, const Value& v) {
    const size_t pct = fmt.find('%');
    size_t i = pct + 1;
    while (i < fmt.size() && std::strchr("-+ #0", fmt[i])) ++i;
    while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) ++i;
    int precision = -1;
    if (i < fmt.size() && fmt[i] == '.') {
        ++i;
        precision = 0;
        while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i])))
            precision = precision * 10 + (fmt[i++] - '0');
    }
    if (i >= fmt.size()) return fmt;
    const char conv = fmt[i];
    const std::string before = fmt.substr(0, pct), after = fmt.substr(i + 1);
    std::string body;
    if (conv == 's') {
        body = asStr(v);
        // Precision counts bytes, as printf does (a '§' is two): the server HUD's offsets into its
        // title data assume it.
        if (precision >= 0 && static_cast<size_t>(precision) < body.size()) body.resize(static_cast<size_t>(precision));
    } else if (conv == 'd' || conv == 'i') {
        body = std::to_string(static_cast<long long>(asNum(v)));
    } else if (conv == 'f' || conv == 'e' || conv == 'g') {
        char buf[64];
        const std::string spec = "%." + std::to_string(precision < 0 ? 6 : precision) + conv;
        std::snprintf(buf, sizeof buf, spec.c_str(), asNum(v));
        body = buf;
        for (char& c : body)
            if (c == ',') c = '.'; // the process locale's decimal comma
    } else {
        return fmt;
    }
    return before + body + after;
}

// Operator precedence (higher binds tighter): {and,or}=1 < {>,<,=}=2 < {+,-}=3 < {*,/}=4.
int precedence(int op) {
    switch (op) {
    case 1:
    case 2: return 1;      // and or
    case 3:
    case 4:
    case 5: return 2; // > < =
    case 6:
    case 7: return 3;      // + -
    case 8:
    case 9: return 4;      // * /
    }
    return 0;
}

} // namespace

Value UiExpression::evaluate(const PropertyBag& bag) const {
    switch (mKind) {
    case Kind::Empty: return Value();
    case Kind::Literal: return mLiteral;
    case Kind::PropRef: {
        const Value* v = bag.get(mSingleProperty);
        return v ? *v : Value();
    }
    case Kind::Expr: break;
    }

    std::vector<Value> st;
    auto pop = [&]() -> Value {
        if (st.empty()) return Value();
        Value v = std::move(st.back());
        st.pop_back();
        return v;
    };
    for (const auto& tk : mRpn) {
        switch (tk.kind) {
        case TokKind::Literal: st.push_back(tk.literal); break;
        case TokKind::PropRef: {
            const Value* v = bag.get(tk.prop);
            st.push_back(v ? *v : Value());
            break;
        }
        case TokKind::UnOp: {
            Value a = pop();
            if (tk.op == Op::Not) st.push_back(!asBool(a));
            else if (tk.op == Op::Sub) st.push_back(-asNum(a));
            else st.push_back(asNum(a)); // unary +
            break;
        }
        case TokKind::BinOp: {
            Value b = pop(), a = pop();
            switch (tk.op) {
            case Op::And: st.push_back(asBool(a) && asBool(b)); break;
            case Op::Or: st.push_back(asBool(a) || asBool(b)); break;
            case Op::Gt: st.push_back(asNum(a) > asNum(b)); break;
            case Op::Lt: st.push_back(asNum(a) < asNum(b)); break;
            case Op::Eq:
                if (a.is_string() || b.is_string()) st.push_back(asStr(a) == asStr(b));
                else st.push_back(asNum(a) == asNum(b));
                break;
            case Op::Add: {
                // Text joins, unless it is numeric text meeting a number: the decoders' '%.' + (4 +
                // #size) + 's' adds the size they cut out of a string ("015") as a number.
                auto numeric = [](const Value& v) {
                    if (v.is_number()) return true;
                    if (!v.is_string() || v.get<std::string>().empty()) return false;
                    const std::string& t = v.get<std::string>();
                    char* end = nullptr;
                    std::strtod(t.c_str(), &end);
                    return end && *end == '\0';
                };
                const bool arithmetic = (a.is_number() || b.is_number()) && numeric(a) && numeric(b);
                if ((a.is_string() || b.is_string()) && !arithmetic) st.push_back(asStr(a) + asStr(b));
                else st.push_back(asNum(a) + asNum(b));
                break;
            }
            case Op::Sub:
                if (a.is_string() || b.is_string()) { // text - text: every occurrence removed
                    std::string s = asStr(a);
                    const std::string cut = asStr(b);
                    if (!cut.empty())
                        for (size_t p = s.find(cut); p != std::string::npos; p = s.find(cut, p)) s.erase(p, cut.size());
                    st.push_back(s);
                } else {
                    st.push_back(asNum(a) - asNum(b));
                }
                break;
            case Op::Mul:
                if (a.is_string() && a.get<std::string>().find('%') != std::string::npos)
                    st.push_back(formatValue(a.get<std::string>(), b));
                else st.push_back(asNum(a) * asNum(b));
                break;
            case Op::Div: {
                double d = asNum(b);
                st.push_back(d != 0.0 ? asNum(a) / d : 0.0);
                break;
            }
            default: break;
            }
            break;
        }
        }
    }
    return st.empty() ? Value() : st.back();
}

const UiExpression& UiExpression::cached(const std::string& src) {
    thread_local std::unordered_map<std::string, UiExpression> cache;
    auto it = cache.find(src);
    if (it == cache.end()) {
        if (cache.size() > 65536) cache.clear(); // bounded (sources come from the UI definitions)
        it = cache.emplace(src, parse(src)).first;
    }
    return it->second;
}

UiExpression UiExpression::parse(const std::string& srcIn) {
    UiExpression e;
    std::string src = srcIn;
    trim(src);
    if (src.empty()) return e; // Empty

    // A lone "#name" reference (the common case): no outer parentheses.
    if (src[0] == '#') {
        e.mKind = Kind::PropRef;
        e.mSingleProperty = src;
        e.mProperties.push_back(src);
        return e;
    }
    // Not a parenthesised expression → a literal value.
    if (src[0] != '(') {
        e.mKind = Kind::Literal;
        e.mLiteral = parseLiteralToken(src);
        return e;
    }

    // Parenthesised expression: tokenise (whitespace-separated; '(' ')' are own tokens;
    // quotes group), then shunting-yard to RPN.
    struct Lexeme {
        std::string text;
        bool paren;
        char parenCh;
    };
    std::vector<Lexeme> lex;
    {
        std::string cur;
        auto flush = [&]() {
            if (!cur.empty()) {
                lex.push_back({cur, false, 0});
                cur.clear();
            }
        };
        for (size_t i = 0; i < src.size();) {
            char c = src[i];
            if (c == '"' || c == '\'') {
                char q = c;
                size_t j = i + 1;
                while (j < src.size() && src[j] != q) ++j;
                cur += src.substr(i, (j < src.size() ? j + 1 : j) - i);
                i = (j < src.size()) ? j + 1 : j;
            } else if (std::isspace(static_cast<unsigned char>(c))) {
                flush();
                ++i;
            } else if (c == '(' || c == ')') {
                flush();
                lex.push_back({std::string(1, c), true, c});
                ++i;
            } else {
                cur += c;
                ++i;
            }
        }
        flush();
    }

    // Classify a non-paren lexeme into a Token.
    auto opOf = [](const std::string& t) -> int {
        if (t == "and") return 1;
        if (t == "or") return 2;
        if (t == "not") return 10;
        if (t.size() == 1) switch (t[0]) {
            case '>': return 3;
            case '<': return 4;
            case '=': return 5;
            case '+': return 6;
            case '-': return 7;
            case '*': return 8;
            case '/': return 9;
            }
        return 0;
    };

    // Shunting-yard. Unary detection: not is always unary; + / - are unary at expression
    // start or right after another operator or '('.
    std::vector<Token> output;
    std::vector<int> ops;        // operator stack: 1-10, or 100 for '('
    std::vector<bool> opUnary;   // parallel: is the operator unary
    bool expectOperand = true;   // at start / after an operator or '('

    auto emitOp = [&](int op, bool unary) {
        Token t;
        t.kind = unary ? TokKind::UnOp : TokKind::BinOp;
        t.op = static_cast<Op>(op);
        output.push_back(t);
    };

    for (const auto& lx : lex) {
        if (lx.paren) {
            if (lx.parenCh == '(') {
                ops.push_back(100);
                opUnary.push_back(false);
                expectOperand = true;
            } else { // ')': pop to matching '('
                while (!ops.empty() && ops.back() != 100) {
                    emitOp(ops.back(), opUnary.back());
                    ops.pop_back();
                    opUnary.pop_back();
                }
                if (!ops.empty()) {
                    ops.pop_back();
                    opUnary.pop_back();
                } // discard '('
                expectOperand = false;
            }
            continue;
        }
        int op = opOf(lx.text);
        if (op != 0) {
            bool unary = (op == 10) || ((op == 6 || op == 7) && expectOperand);
            if (unary) {
                ops.push_back(op);
                opUnary.push_back(true); // unary binds tightest; keep on stack
            } else {
                // `not` binds looser than comparison/arithmetic but tighter than and/or — the packs
                // write "(not $x = '')" for not(x = '') and "(not $a or not $b)" for (not a) or (not b)
                // (tab_button_content's conditional variables rely on the former). Unary +/- bind
                // tightest.
                auto popsBefore = [&](int top, bool topUnary) {
                    if (top == 10 && topUnary) return precedence(op) <= 1;
                    return topUnary || precedence(top) >= precedence(op);
                };
                while (!ops.empty() && ops.back() != 100 && popsBefore(ops.back(), opUnary.back())) {
                    emitOp(ops.back(), opUnary.back());
                    ops.pop_back();
                    opUnary.pop_back();
                }
                ops.push_back(op);
                opUnary.push_back(false);
            }
            expectOperand = true;
        } else {
            // operand: #ref or literal
            Token t;
            if (!lx.text.empty() && lx.text[0] == '#') {
                t.kind = TokKind::PropRef;
                t.prop = lx.text;
                e.mProperties.push_back(lx.text);
            } else {
                t.kind = TokKind::Literal;
                t.literal = parseLiteralToken(lx.text);
            }
            output.push_back(t);
            expectOperand = false;
        }
    }
    while (!ops.empty()) {
        if (ops.back() != 100) emitOp(ops.back(), opUnary.back());
        ops.pop_back();
        opUnary.pop_back();
    }

    e.mKind = Kind::Expr;
    e.mRpn = std::move(output);
    return e;
}

} // namespace brera
