// Minimal read-only JSON, enough for .uis files. Accessors follow QJsonValue's
// rules (a wrong type yields the default) so loading matches uitk-qt.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace uitk::json {

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::string string;
    std::vector<Value> array;
    std::map<std::string, Value, std::less<>> object;

    bool has(std::string_view key) const { return object.find(key) != object.end(); }
    const Value& operator[](std::string_view key) const;  // Null when missing

    std::string toString(std::string_view def = {}) const;
    int toInt(int def = 0) const;
    bool toBool(bool def = false) const;
};

// Empty on malformed input.
std::optional<Value> parse(std::string_view text);

}  // namespace uitk::json
