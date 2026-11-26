#include "bridge/session.hpp"

#include <cmath>

namespace rts::bridge {

namespace {

constexpr size_t kMaxUnitsPerCommand = 100000;
constexpr uint8_t kPlayerCount = 3;

}  // namespace

Session::Session(Simulation& simulation)
    : simulation_(simulation), clock_(simulation), snapshots_(simulation) {}

size_t Session::submit_command(uint8_t player_id, uint8_t command_type, std::span<const int32_t> entity_ids,
                               double x, double y, uint32_t extra) {
    if (player_id >= kPlayerCount) return 0;
    if (entity_ids.empty() || entity_ids.size() > kMaxUnitsPerCommand) return 0;
    if (!std::isfinite(x) || !std::isfinite(y)) return 0;
    std::vector<EntityId> entities;
    entities.reserve(entity_ids.size());
    for (const int32_t id : entity_ids) {
        if (id <= 0) return 0;
        entities.push_back(static_cast<EntityId>(id));
    }
    return simulation_.issue_commands(entities, static_cast<FactionId>(player_id),
                                      static_cast<CommandType>(command_type),
                                      static_cast<float>(x), static_cast<float>(y), extra);
}

FrameResult Session::advance(double real_seconds) {
    FrameResult result;
    result.ticks = clock_.advance(real_seconds);
    if (result.ticks > 0) snapshots_.capture();
    result.tick = simulation_.simulation_tick();
    result.fraction = clock_.fraction();
    return result;
}

void Session::poses(std::span<const int32_t> ids, PresentedPoses& out) {
    snapshots_.poses(ids, clock_.fraction(), out);
}

void Session::new_match() {
    clock_.reset();
    snapshots_.reset();
}

}  // namespace rts::bridge
