#include "expr.hpp"

#include "text.hpp"

#include <cctype>
#include <charconv>

namespace uitk {

namespace {

class ExprParser {
public:
    explicit ExprParser(std::string_view src) : s_(src) {}

    ExprPtr parse() {
        bool ok = true;
        skipSpace();
        ExprPtr e = parseShift(ok);
        skipSpace();
        if (!ok || pos_ != s_.size()) return nullptr;
        return e;
    }

private:
    static bool isDigit(char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }
    static bool isLetter(char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; }

    void skipSpace() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }
    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    char peek2() const { return pos_ + 1 < s_.size() ? s_[pos_ + 1] : '\0'; }

    static ExprPtr binary(ExprNode::Kind kind, ExprPtr a, ExprPtr b) {
        auto node = std::make_shared<ExprNode>();
        node->kind = kind;
        node->a = std::move(a);
        node->b = std::move(b);
        return node;
    }

    ExprPtr parseShift(bool& ok) {
        ExprPtr left = parseSum(ok);
        while (ok) {
            skipSpace();
            const char c = peek();
            if ((c != '<' && c != '>') || peek2() != c) break;
            pos_ += 2;
            ExprPtr right = parseSum(ok);
            if (!ok) return nullptr;
            left = binary(c == '<' ? ExprNode::Kind::Shl : ExprNode::Kind::Shr, left, right);
        }
        return ok ? left : nullptr;
    }

    ExprPtr parseSum(bool& ok) {
        ExprPtr left = parseTerm(ok);
        while (ok) {
            skipSpace();
            const char c = peek();
            if (c != '+' && c != '-') break;
            ++pos_;
            ExprPtr right = parseTerm(ok);
            if (!ok) return nullptr;
            left = binary(c == '+' ? ExprNode::Kind::Add : ExprNode::Kind::Sub, left, right);
        }
        return ok ? left : nullptr;
    }

    ExprPtr parseTerm(bool& ok) {
        ExprPtr left = parseFactor(ok);
        while (ok) {
            skipSpace();
            const char c = peek();
            if (c != '*' && c != '/') break;
            ++pos_;
            ExprPtr right = parseFactor(ok);
            if (!ok) return nullptr;
            left = binary(c == '*' ? ExprNode::Kind::Mul : ExprNode::Kind::Div, left, right);
        }
        return ok ? left : nullptr;
    }

    ExprPtr parseFactor(bool& ok) {
        skipSpace();
        const char c = peek();
        if (c == '-') {
            ++pos_;
            ExprPtr inner = parseFactor(ok);
            if (!ok) return nullptr;
            auto node = std::make_shared<ExprNode>();
            node->kind = ExprNode::Kind::Neg;
            node->a = inner;
            return node;
        }
        if (c == '(') {
            ++pos_;
            ExprPtr inner = parseShift(ok);
            skipSpace();
            if (!ok || peek() != ')') {
                ok = false;
                return nullptr;
            }
            ++pos_;
            return inner;
        }
        if (isDigit(c)) {
            const size_t start = pos_;
            while (pos_ < s_.size() && isDigit(s_[pos_])) ++pos_;
            auto node = std::make_shared<ExprNode>();
            long long v = 0;
            const auto res = std::from_chars(s_.data() + start, s_.data() + pos_, v);
            node->number = (res.ec == std::errc()) ? v : 0;  // Qt's toLongLong yields 0 on overflow
            return node;
        }
        if (isLetter(c) || c == '_') {
            const size_t start = pos_;
            while (pos_ < s_.size() &&
                   (std::isalnum(static_cast<unsigned char>(s_[pos_])) || s_[pos_] == '_' || s_[pos_] == '.')) {
                ++pos_;
            }
            const std::string token(s_.substr(start, pos_ - start));
            const StrList parts = split(token, '.');
            auto node = std::make_shared<ExprNode>();
            node->kind = ExprNode::Kind::Ident;
            if (parts.size() == 1) {
                static const StrList kViewportIdents{"VIEWPORT_TX", "VIEWPORT_TY", "VIEWPORT_PX", "VIEWPORT_PY",
                                                     "PANEL1_X",    "PANEL1_Y",    "PANEL1_TX",   "PANEL1_TY"};
                bool known = false;
                for (const std::string& id : kViewportIdents) known = known || id == token;
                if (!known) {
                    ok = false;
                    return nullptr;
                }
                node->identName = token;
                node->identProp = -1;
                return node;
            }
            if (parts.size() == 3) {
                const std::string propKey = parts[1] + "." + parts[2];
                int prop = -1;
                if (propKey == "pos.x") prop = 0;
                else if (propKey == "pos.y") prop = 1;
                else if (propKey == "size.x") prop = 2;
                else if (propKey == "size.y") prop = 3;
                if (prop < 0) {
                    ok = false;
                    return nullptr;
                }
                node->identName = parts[0];
                node->identProp = prop;
                return node;
            }
            if (parts.size() == 2 && parts[1] == "textSize") {
                node->identName = parts[0];
                node->identProp = 4;
                return node;
            }
            if (parts.size() == 2 && parts[1] == "enabled") {
                node->identName = parts[0];
                node->identProp = 5;
                return node;
            }
            ok = false;
            return nullptr;
        }
        ok = false;
        return nullptr;
    }

    std::string_view s_;
    size_t pos_ = 0;
};

}  // namespace

ExprPtr parseExpr(std::string_view src) { return ExprParser(src).parse(); }

std::optional<long long> evalExpr(const ExprPtr& node, const IdentResolver& resolveIdent) {
    if (!node) return std::nullopt;
    switch (node->kind) {
        case ExprNode::Kind::Number: return node->number;
        case ExprNode::Kind::Ident: return resolveIdent(node->identName, node->identProp);
        case ExprNode::Kind::Neg: {
            const auto v = evalExpr(node->a, resolveIdent);
            return v ? std::optional<long long>(-*v) : std::nullopt;
        }
        default: {
            const auto a = evalExpr(node->a, resolveIdent);
            const auto b = evalExpr(node->b, resolveIdent);
            if (!a || !b) return std::nullopt;
            switch (node->kind) {
                case ExprNode::Kind::Add: return *a + *b;
                case ExprNode::Kind::Sub: return *a - *b;
                case ExprNode::Kind::Mul: return *a * *b;
                case ExprNode::Kind::Div: return (*b != 0) ? std::optional<long long>(*a / *b) : std::nullopt;
                case ExprNode::Kind::Shl:
                    return (*b >= 0 && *b < 63) ? std::optional<long long>(*a << *b) : std::nullopt;
                case ExprNode::Kind::Shr:
                    return (*b >= 0 && *b < 63) ? std::optional<long long>(*a >> *b) : std::nullopt;
                default: return std::nullopt;
            }
        }
    }
}

std::string emitExprCpp(const ExprPtr& node, const std::function<long long(const std::string&, int)>& resolveIdent,
                        const std::function<std::optional<std::string>(const std::string&, int)>& substituteIdent) {
    if (!node) return "0";
    auto sub = [&](const ExprPtr& n) { return emitExprCpp(n, resolveIdent, substituteIdent); };
    switch (node->kind) {
        case ExprNode::Kind::Number: return std::to_string(node->number);
        case ExprNode::Kind::Ident:
            if (node->identProp < 0) {
                const std::string& n = node->identName;
                if (n == "VIEWPORT_TX") return "video::viewport_tx()";
                if (n == "VIEWPORT_TY") return "video::viewport_ty()";
                if (n == "VIEWPORT_PX") return "video::viewport_px()";
                if (n == "VIEWPORT_PY") return "video::viewport_py()";
                if (n == "PANEL1_X") return "static_cast<u16>(video::panel_rect(1).x >> 3)";
                if (n == "PANEL1_Y") return "static_cast<u16>(video::panel_rect(1).y >> 3)";
                if (n == "PANEL1_TX") return "video::panel_tx(1)";
                if (n == "PANEL1_TY") return "video::panel_ty(1)";
            }
            if (substituteIdent) {
                if (const auto s = substituteIdent(node->identName, node->identProp)) return *s;
            }
            return std::to_string(resolveIdent(node->identName, node->identProp));
        case ExprNode::Kind::Neg: return arg("-(%1)", sub(node->a));
        case ExprNode::Kind::Add: return arg("(%1 + %2)", sub(node->a), sub(node->b));
        case ExprNode::Kind::Sub: return arg("(%1 - %2)", sub(node->a), sub(node->b));
        case ExprNode::Kind::Mul: return arg("(%1 * %2)", sub(node->a), sub(node->b));
        case ExprNode::Kind::Div: return arg("(%1 / %2)", sub(node->a), sub(node->b));
        case ExprNode::Kind::Shl: return arg("(%1 << %2)", sub(node->a), sub(node->b));
        case ExprNode::Kind::Shr: return arg("(%1 >> %2)", sub(node->a), sub(node->b));
    }
    return "0";
}

}  // namespace uitk
