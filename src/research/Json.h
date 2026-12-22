#pragma once
// Bounded JSON reader for untrusted provider responses (M01). Strict RFC 8259 syntax,
// UTF-8 output for \u escapes (surrogate pairs checked), depth/size/node limits, duplicate
// object keys refused. Numbers are kept as their literal text plus a double value.
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>
namespace nanshe::research {
struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object } type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::string text;                                           // String value or number literal
    std::vector<JsonValue> items;                               // Array
    std::vector<std::pair<std::string, JsonValue>> members;     // Object, input order
    const JsonValue* get(const std::string& key) const noexcept;
    const std::string* str(const std::string& key) const noexcept;  // member that is a String
};
struct JsonLimits { std::size_t max_bytes = 1u << 20, max_depth = 32, max_nodes = 200000, max_string = 1u << 20; };
bool parse_json(const std::string& input, JsonValue& out, std::string& error, JsonLimits limits = {});
} // namespace nanshe::research
