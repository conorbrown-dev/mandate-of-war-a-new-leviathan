#include "content/match_record_reader.hpp"

#include <cstdint>
#include <limits>

#include "content/json/json_parser.hpp"
#include "simulation/match_record.hpp"

namespace rts::content {

bool commands_from_match_record(const std::string& json, std::vector<InputCommand>& commands) {
    commands.clear();
    const auto parsed = data::JsonParser::parse(json);
    if (!parsed || parsed->type() != data::JsonValue::Type::Object) return false;
    const auto version = parsed->get("format_version");
    const auto list = parsed->get("commands");
    if (!version || version->type() != data::JsonValue::Type::Number ||
        version->as_number().amount() != Amount::from_int(MatchRecord::kFormatVersion) ||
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
            const Amount number = value.as_number().amount();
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

}  // namespace rts::content
