// String helpers for the Qt-free core. arg() reproduces QString::arg exactly,
// since generated code must stay byte-identical to what uitk-qt emitted.
#pragma once

#include <concepts>
#include <string>
#include <string_view>
#include <vector>

namespace uitk {

using StrList = std::vector<std::string>;

// One pass of QString::arg: the k lowest-numbered %N placeholders take the k
// args in order, every occurrence of each. Inserted text is not rescanned, but
// a later chained call scans the whole result, as Qt does.
std::string argv(std::string_view tmpl, const std::vector<std::string>& args);

inline std::string toArg(std::string_view s) { return std::string(s); }
inline std::string toArg(const std::string& s) { return s; }
inline std::string toArg(const char* s) { return s; }
template <std::integral T>
    requires(!std::same_as<T, bool> && !std::same_as<T, char>)
std::string toArg(T v) { return std::to_string(v); }

template <typename... A>
std::string arg(std::string_view tmpl, const A&... a) {
    return argv(tmpl, {toArg(a)...});
}

// QString::arg(n, width, 16, '0'): lowercase hex, zero-padded.
std::string hex(unsigned value, int width);

std::string join(const StrList& parts, std::string_view sep);
StrList split(std::string_view s, char sep);  // keeps empty parts, as Qt's default
std::string trimmed(std::string_view s);
std::string toLower(std::string_view s);
std::string replaceAll(std::string s, std::string_view from, std::string_view to);

inline bool startsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
inline bool contains(std::string_view s, std::string_view p) { return s.find(p) != std::string_view::npos; }

}  // namespace uitk
