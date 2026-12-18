// JSON-UI binding expression. Compiles a binding value — a single "#ref", a
// literal, or a parenthesised expression like "(not #x)" / "('Lvl ' + #level)" — into a
// form that evaluates against a PropertyBag. It is
// the UI's own little language (NOT MoLang), a shunting-yard
// RPN evaluator over #property refs and literals with operators
//   unary: not + -      binary (low→high prec): {and or} < {> < =} < {+ -} < {* /}
// `=` is equality; `+` adds numbers or concatenates strings.
#pragma once
#include "brera/property_bag.hpp"

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace brera {

// A number as JSON-UI text: whole numbers without decimals ("4", what '%.' + 4 + 's' needs), others
// in their shortest form ("0.5"), always with a '.' whatever the process locale.
std::string numberText(double d);

class UiExpression {
public:
    using Value = nlohmann::json;

    // Compiles a binding-value string. Variables ($) are assumed already substituted.
    static UiExpression parse(const std::string& src);
    // The same, compiled once per source string and kept (per thread): bindings evaluate the same
    // expressions every frame, and a server HUD's decoders are long string-slicing ones.
    static const UiExpression& cached(const std::string& src);

    // Evaluates against a property bag; unknown #refs resolve to null.
    Value evaluate(const PropertyBag& bag) const;

    bool empty() const { return mKind == Kind::Empty; }
    // True when the expression has no live #property references (constant — evaluate once).
    bool isStatic() const { return mProperties.empty(); }
    const std::vector<std::string>& properties() const { return mProperties; }

    // If this is exactly a single "#name" reference, returns that name (used for a binding
    // TARGET, where we need the property name to write, not a value). Empty otherwise.
    const std::string& singleProperty() const { return mSingleProperty; }

private:
    enum class Kind { Empty, Literal, PropRef, Expr };
    enum class Op { And = 1, Or = 2, Gt = 3, Lt = 4, Eq = 5, Add = 6, Sub = 7, Mul = 8, Div = 9, Not = 10 };
    enum class TokKind { Literal, PropRef, BinOp, UnOp };
    struct Token {
        TokKind kind = TokKind::Literal;
        Value literal;        // Literal
        std::string prop;     // PropRef (incl. leading '#')
        Op op{};              // BinOp / UnOp
    };

    Kind mKind = Kind::Empty;
    Value mLiteral;                     // Literal
    std::string mSingleProperty;        // PropRef
    std::vector<Token> mRpn;            // Expr, in RPN order
    std::vector<std::string> mProperties; // all #names referenced
};

} // namespace brera
