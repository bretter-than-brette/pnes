#include "text.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace uitk {

namespace {

struct Escape {
    size_t start;
    size_t end;  // one past the last digit
    int number;
};

// Qt's placeholder: '%', an optional 'L', then one or two digits.
std::vector<Escape> findEscapes(std::string_view s) {
    std::vector<Escape> out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '%') continue;
        size_t j = i + 1;
        if (j < s.size() && s[j] == 'L') ++j;
        if (j >= s.size() || !std::isdigit(static_cast<unsigned char>(s[j]))) continue;
        int n = s[j] - '0';
        ++j;
        if (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j]))) {
            n = n * 10 + (s[j] - '0');
            ++j;
        }
        out.push_back({i, j, n});
        i = j - 1;
    }
    return out;
}

}  // namespace

std::string argv(std::string_view tmpl, const std::vector<std::string>& args) {
    const std::vector<Escape> escapes = findEscapes(tmpl);
    std::vector<int> numbers;
    for (const Escape& e : escapes) numbers.push_back(e.number);
    std::sort(numbers.begin(), numbers.end());
    numbers.erase(std::unique(numbers.begin(), numbers.end()), numbers.end());
    if (numbers.empty()) {
        std::fprintf(stderr, "uitk: arg: argument missing: \"%.*s\"\n", static_cast<int>(tmpl.size()),
                     tmpl.data());
        return std::string(tmpl);
    }

    std::string out;
    size_t pos = 0;
    for (const Escape& e : escapes) {
        const auto it = std::find(numbers.begin(), numbers.end(), e.number);
        const auto index = static_cast<size_t>(it - numbers.begin());
        if (index >= args.size()) continue;  // a higher placeholder, left for a later call
        out.append(tmpl.substr(pos, e.start - pos));
        out += args[index];
        pos = e.end;
    }
    out.append(tmpl.substr(pos));
    return out;
}

std::string hex(unsigned value, int width) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%0*x", width, value);
    return buf;
}

std::string join(const StrList& parts, std::string_view sep) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += sep;
        out += parts[i];
    }
    return out;
}

StrList split(std::string_view s, char sep) {
    StrList out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == sep) {
            out.emplace_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}

std::string trimmed(std::string_view s) {
    auto space = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
    size_t b = 0;
    size_t e = s.size();
    while (b < e && space(s[b])) ++b;
    while (e > b && space(s[e - 1])) --e;
    return std::string(s.substr(b, e - b));
}

std::string toLower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string replaceAll(std::string s, std::string_view from, std::string_view to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

}  // namespace uitk
