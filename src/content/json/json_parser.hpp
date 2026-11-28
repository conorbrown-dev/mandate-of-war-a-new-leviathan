#pragma once

// The reader of the data files' JSON. Numbers are held as content/json/decimal.hpp reads them from
// their text, in whole numbers; an object's members are held in the order of their names.

#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "content/json/decimal.hpp"

namespace rts::data {

class JsonValue;

class JsonParser {
public:
    static std::optional<JsonValue> parse(const std::string& json);
};

class JsonValue {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };
    // A name given twice keeps its last value.
    using Object = std::map<std::string, JsonValue>;

    JsonValue();
    explicit JsonValue(bool b);
    explicit JsonValue(data::Number n);
    explicit JsonValue(const std::string& s);
    explicit JsonValue(const char* s);
    explicit JsonValue(std::vector<JsonValue> arr);
    explicit JsonValue(Object obj);

    Type type() const;

    bool as_bool() const;
    data::Number as_number() const;
    std::string as_string() const;
    const std::vector<JsonValue>& as_array() const;
    const Object& as_object() const;

    std::optional<JsonValue> get(const std::string& key) const;
    size_t array_size() const;

private:
    Type type_;
    std::variant<std::monostate, bool, data::Number, std::string, std::vector<JsonValue>, Object> value_;
};

} // namespace rts::data
