#include "simulation/number_types.hpp"
#include "simulation/match_record.hpp"

#include <limits>
#include <sstream>

#include "data/json_parser.hpp"
#include "data/parsed_numbers.hpp"
#include "mow/sim/ticks.hpp"

namespace rts {

namespace {

// The last `digits` hexadecimal digits of a number.
void write_hex(std::ostringstream& out, uint64_t value, int digits) {
    for (int digit = digits - 1; digit >= 0; --digit) out << "0123456789abcdef"[(value >> (4 * digit)) & 15u];
}

void write_string(std::ostringstream& out, const std::string& text) {
    out << '"';
    for (const char c : text) {
        switch (c) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    out << "\\u";
                    write_hex(out, static_cast<unsigned char>(c), 4);
                } else {
                    out << c;
                }
        }
    }
    out << '"';
}

// A count of millionths as a decimal, in full and without trailing zeros.
void write_number(std::ostringstream& out, Amount value) {
    const int64_t raw = value.raw();
    const uint64_t size = raw < 0 ? 0u - static_cast<uint64_t>(raw) : static_cast<uint64_t>(raw);
    const auto one = static_cast<uint64_t>(Amount::kOneRaw);
    if (raw < 0) out << '-';
    out << size / one;
    uint64_t rest = size % one;
    if (rest == 0) return;
    out << '.';
    for (uint64_t place = one / 10; rest != 0; place /= 10) {
        out << static_cast<char>('0' + rest / place);
        rest %= place;
    }
}
// A length, to the nearest millionth.
void write_number(std::ostringstream& out, Fixed value) {
    const int64_t whole = value.raw() / Fixed::kOneRaw, part = value.raw() % Fixed::kOneRaw;
    const int64_t half = part < 0 ? -Fixed::kOneRaw / 2 : Fixed::kOneRaw / 2;
    write_number(out, Amount::from_raw(whole * Amount::kOneRaw + (part * Amount::kOneRaw + half) / Fixed::kOneRaw));
}

} // namespace

void MatchRecord::clear() { *this = MatchRecord{}; }

void MatchRecord::begin(uint32_t tick, Fixed command_position_scale) {
    clear();
    started_ = recording_ = true;
    start_tick_ = end_tick_ = tick;
    command_position_scale_ = command_position_scale;
}

void MatchRecord::add_action(uint32_t tick, std::string name, std::vector<std::optional<Amount>> args) {
    if (recording_) actions_.push_back({tick, std::move(name), std::move(args)});
}

void MatchRecord::note_first_contact(size_t faction, uint32_t tick) {
    if (recording_ && faction < first_contact_.size() && !first_contact_[faction]) first_contact_[faction] = tick;
}

void MatchRecord::finish(uint32_t tick, int result, uint32_t match_ticks) {
    if (!recording_) return;
    recording_ = false;
    end_tick_ = tick;
    result_ = result;
    match_ticks_ = match_ticks;
}

std::string MatchRecord::to_json() const {
    std::ostringstream out;
    out << "{\n  \"format\": \"mandate-of-war-match-record\",\n  \"format_version\": " << kFormatVersion;
    out << ",\n  \"info\": {";
    bool first = true;
    for (const auto& [key, value] : info_) {
        out << (first ? "\n    " : ",\n    ");
        write_string(out, key);
        out << ": ";
        write_string(out, value);
        first = false;
    }
    out << (info_.empty() ? "}" : "\n  }");
    out << ",\n  \"start_tick\": " << start_tick_ << ",\n  \"end_tick\": " << end_tick_;
    out << ",\n  \"finished\": " << (started_ && !recording_ ? "true" : "false");
    out << ",\n  \"result\": " << result_ << ",\n  \"match_seconds\": ";
    write_number(out, Amount::from_raw((recording_ ? int64_t{0} : int64_t{match_ticks_}) *
                                       (Amount::kOneRaw / static_cast<int64_t>(mow::sim::kTicksPerSecond))));
    out << ",\n  \"first_contact_tick\": [";
    for (size_t faction = 0; faction < first_contact_.size(); ++faction) {
        if (faction) out << ", ";
        if (first_contact_[faction]) out << *first_contact_[faction];
        else out << "null";
    }
    out << "],\n  \"command_position_scale\": ";
    write_number(out, command_position_scale_);
    out << ",\n  \"command_fields\": [\"tick\", \"faction\", \"type\", \"entity\", \"x\", \"y\", \"extra\"]";
    out << ",\n  \"commands\": [";
    for (size_t index = 0; index < commands_.size(); ++index) {
        const auto& command = commands_[index];
        out << (index ? ",\n    [" : "\n    [") << command.tick_id << ", " << static_cast<int>(command.player_id) << ", "
            << static_cast<int>(command.cmd_type) << ", " << command.entity_id << ", " << command.target_x << ", "
            << command.target_y << ", " << command.extra << "]";
    }
    out << (commands_.empty() ? "]" : "\n  ]");
    out << ",\n  \"actions\": [";
    for (size_t index = 0; index < actions_.size(); ++index) {
        const auto& action = actions_[index];
        out << (index ? ",\n    {" : "\n    {") << "\"tick\": " << action.tick << ", \"name\": ";
        write_string(out, action.name);
        out << ", \"args\": [";
        for (size_t arg = 0; arg < action.args.size(); ++arg) {
            if (arg) out << ", ";
            if (action.args[arg]) write_number(out, *action.args[arg]);
            else out << "null";
        }
        out << "]}";
    }
    out << (actions_.empty() ? "]" : "\n  ]");
    out << ",\n  \"state_hashes\": [";
    for (size_t index = 0; index < hashes_.size(); ++index) {
        out << (index ? ", " : "") << "[" << hashes_[index].first << ", \"";
        write_hex(out, hashes_[index].second, 16);
        out << "\"]";
    }
    out << "]";
    out << ",\n  \"sample_fields\": [\"units\", \"fighters\", \"materials\", \"army_x\", \"army_y\"]";
    out << ",\n  \"samples\": [";
    for (size_t index = 0; index < samples_.size(); ++index) {
        const auto& sample = samples_[index];
        out << (index ? ",\n    {" : "\n    {") << "\"tick\": " << sample.tick << ", \"factions\": [";
        for (size_t faction = 0; faction < sample.factions.size(); ++faction) {
            const auto& summary = sample.factions[faction];
            out << (faction ? ", [" : "[") << summary.units << ", " << summary.fighters << ", ";
            write_number(out, summary.materials);
            out << ", ";
            write_number(out, summary.army_x);
            out << ", ";
            write_number(out, summary.army_y);
            out << "]";
        }
        out << "]}";
    }
    out << (samples_.empty() ? "]" : "\n  ]");
    out << "\n}\n";
    return out.str();
}

bool MatchRecord::commands_from_json(const std::string& json, std::vector<InputCommand>& commands) {
    commands.clear();
    const auto parsed = data::JsonParser::parse(json);
    if (!parsed || parsed->type() != data::JsonValue::Type::Object) return false;
    const auto version = parsed->get("format_version");
    const auto list = parsed->get("commands");
    if (!version || version->type() != data::JsonValue::Type::Number || data::amount_from_data(version->as_number()) != Amount::from_int(kFormatVersion) ||
        !list || list->type() != data::JsonValue::Type::Array) return false;
    std::vector<InputCommand> read;
    for (const auto& entry : list->as_array()) {
        if (entry.type() != data::JsonValue::Type::Array || entry.array_size() != 7) return false;
        // The least and most each field may be; a number outside would not fit the command.
        constexpr int64_t kMost32 = std::numeric_limits<uint32_t>::max();
        constexpr int64_t kLeast[7] = {0, 0, 0, 0, -32768, -32768, 0};
        constexpr int64_t kMost[7] = {kMost32, 255, 255, kMost32, 32767, 32767, kMost32};
        int64_t fields[7];
        for (size_t field = 0; field < 7; ++field) {
            const auto& value = entry.as_array()[field];
            if (value.type() != data::JsonValue::Type::Number) return false;
            const auto written = value.as_number();
            const auto rest = written - written;   // zero for a number, NaN for an infinity or NaN
            if (!(rest >= 0 && rest <= 0)) return false;
            const Amount number = data::amount_from_data(written);
            if (number < Amount::from_int(kLeast[field]) || number > Amount::from_int(kMost[field])) return false;
            fields[field] = number.raw() / Amount::kOneRaw;   // toward zero
        }
        InputCommand command{};
        command.tick_id = static_cast<uint32_t>(fields[0]);
        command.player_id = static_cast<uint8_t>(fields[1]);
        command.cmd_type = static_cast<uint8_t>(fields[2]);
        command.entity_id = static_cast<EntityId>(fields[3]);
        command.target_x = static_cast<int16_t>(fields[4]);
        command.target_y = static_cast<int16_t>(fields[5]);
        command.extra = static_cast<uint32_t>(fields[6]);
        read.push_back(command);
    }
    commands = std::move(read);
    return true;
}

} // namespace rts
