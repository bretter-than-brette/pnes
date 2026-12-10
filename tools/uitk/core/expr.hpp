// Geometry expressions: "PANEL1_X + (this.size.x >> 1)" and friends.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace uitk {

struct ExprNode {
    enum class Kind { Number, Ident, Add, Sub, Mul, Div, Shl, Shr, Neg };
    Kind kind = Kind::Number;
    long long number = 0;
    std::string identName;  // a node's bare name, "this", or a VIEWPORT_*/PANEL1_* constant
    int identProp = -1;     // -1 constant, 0-3 pos.x/pos.y/size.x/size.y, 4 textSize, 5 enabled
    std::shared_ptr<ExprNode> a;
    std::shared_ptr<ExprNode> b;
};
using ExprPtr = std::shared_ptr<ExprNode>;

// Null when @p src is not a valid expression.
ExprPtr parseExpr(std::string_view src);

using IdentResolver = std::function<std::optional<long long>(const std::string&, int)>;
std::optional<long long> evalExpr(const ExprPtr& node, const IdentResolver& resolveIdent);

std::string emitExprCpp(const ExprPtr& node, const std::function<long long(const std::string&, int)>& resolveIdent,
                        const std::function<std::optional<std::string>(const std::string&, int)>& substituteIdent =
                            nullptr);

}  // namespace uitk
