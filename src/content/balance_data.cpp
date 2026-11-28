// data/balance.json as the rules' balance figures. Which figures there are, what they are called in
// the file and what they may hold is the list in data/balance_rules.hpp.
#include "content/definitions.hpp"

#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "content/json/json_parser.hpp"

namespace rts {

namespace {

using data::JsonValue;

[[noreturn]] void refuse(const std::string& what) { throw std::runtime_error("balance.json: " + what); }

class FigureReader {
public:
    explicit FigureReader(JsonValue root) { open_.push_back({std::move(root), "", {}}); }

    template <class Body>
    void group(const char* name, Body&& body) {
        const JsonValue value = take(name, JsonValue::Type::Object, "an object");
        open_.push_back({value, open_.back().path + name + ".", {}});
        body();
        finish();
        open_.pop_back();
    }
    // A length, speed or factor: the figure as single precision holds it, to 1/65536.
    void length(const char* name, Fixed& out, Fixed, Fixed) { out = geometry(name, number(name)); }
    // Money, health and rates: the decimal figure, in whole millionths.
    void amount(const char* name, Amount& out, Amount, Amount) { out = number(name).amount(); }
    // Seconds in the file, which must be a whole number of ticks.
    void ticks(const char* name, std::uint32_t& out, std::uint32_t, std::uint32_t) {
        constexpr std::int64_t kTickMillionths = Amount::kOneRaw / mow::sim::kTicksPerSecond;
        const std::int64_t seconds = number(name).amount().raw();
        if (seconds < 0) out_of_range(name);
        if (seconds % kTickMillionths != 0) {
            refuse(open_.back().path + name + " must be a whole number of ticks (a multiple of 0.05 seconds)");
        }
        const std::int64_t ticks = seconds / kTickMillionths;
        if (ticks >= kUnsetTicks) out_of_range(name);
        out = static_cast<std::uint32_t>(ticks);
    }
    void count(const char* name, int& out, int, int) {
        const data::Number value = number(name);
        if (!value.is_whole()) refuse(open_.back().path + name + " must be a whole number");
        const std::int64_t whole = value.toward_zero();
        if (whole <= kUnsetCount || whole > std::numeric_limits<int>::max()) out_of_range(name);
        out = static_cast<int>(whole);
    }
    void unit(const char* name, int& id, UnitType& type) {
        count(name, id, 0, 255);
        if (id < 0 || id > 255) out_of_range(name);
        type = static_cast<UnitType>(id);
    }
    void flag(const char* name, bool& out) { out = take(name, JsonValue::Type::Bool, "true or false").as_bool(); }
    void angle(const char* name, Fixed& radians, mow::sim::Angle& binary, Fixed, Fixed) {
        const data::Number value = number(name);
        radians = geometry(name, value);
        binary = value.angle_through_single();
    }

    // The open group may hold nothing it was not asked for, so that a misspelt figure is not
    // quietly ignored. "notes" (a string) may stand anywhere.
    void finish() const {
        const Open& group = open_.back();
        for (const auto& [key, value] : group.object.as_object()) {
            if (group.taken.contains(key) || (key == "notes" && value.type() == JsonValue::Type::String)) continue;
            refuse("unknown figure " + group.path + key);
        }
    }
    JsonValue take(const char* name, JsonValue::Type type, const char* kind) {
        auto value = open_.back().object.get(name);
        if (!value) refuse(open_.back().path + name + " is missing");
        if (value->type() != type) refuse(open_.back().path + name + " must be " + kind);
        open_.back().taken.insert(name);
        return *value;
    }

private:
    struct Open {
        JsonValue object;
        std::string path;
        std::set<std::string> taken;
    };

    data::Number number(const char* name) { return take(name, JsonValue::Type::Number, "a number").as_number(); }
    Fixed geometry(const char* name, data::Number value) const {
        if (!value.finite_as_single()) out_of_range(name);
        return value.fixed_through_single();
    }
    [[noreturn]] void out_of_range(const char* name) const { refuse(open_.back().path + name + " is out of range"); }

    std::vector<Open> open_;
};

}  // namespace

BalanceRules parse_balance_rules(const std::string& json) {
    auto parsed = data::JsonParser::parse(json);
    if (!parsed || parsed->type() != JsonValue::Type::Object) refuse("not a JSON object");
    FigureReader reader(std::move(*parsed));
    const JsonValue version = reader.take("version", JsonValue::Type::Number, "a number");
    if (version.as_number() != data::Number::whole(1)) refuse("version must be 1");
    BalanceRules rules;
    visit_figures(rules, reader);
    reader.finish();
    if (const std::string fault = balance_rules_fault(rules); !fault.empty()) refuse(fault);
    return rules;
}

}  // namespace rts
