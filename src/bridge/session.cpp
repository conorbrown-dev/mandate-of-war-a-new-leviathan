#include "bridge/session.hpp"

#include <exception>
#include <utility>

#include "bridge/orders.hpp"
#include "network/tcp_link.hpp"

namespace rts::bridge {

namespace {

constexpr size_t kMaxUnitsPerCommand = 100000;
constexpr uint8_t kPlayerCount = 3;

}  // namespace

Session::Session(Simulation& simulation)
    : simulation_(simulation), net_(simulation), clock_(simulation), snapshots_(simulation) {}

size_t Session::submit_command(uint8_t player_id, uint8_t command_type, std::span<const int32_t> entity_ids,
                               double x, double y, uint32_t extra) {
    if (player_id >= kPlayerCount) return 0;
    if (entity_ids.empty() || entity_ids.size() > kMaxUnitsPerCommand) return 0;
    const auto at = order_place(x, y);
    if (!at) return 0;
    std::vector<EntityId> entities;
    entities.reserve(entity_ids.size());
    for (const int32_t id : entity_ids) {
        if (id <= 0) return 0;
        entities.push_back(static_cast<EntityId>(id));
    }
    return simulation_.issue_commands(entities, static_cast<FactionId>(player_id),
                                      static_cast<CommandType>(command_type), at->x, at->y, extra);
}

FrameResult Session::advance(double real_seconds) {
    FrameResult result;
    result.ticks = clock_.advance(real_seconds);
    net_.elapse(real_seconds, result.ticks);
    if (result.ticks > 0) snapshots_.capture();
    result.tick = simulation_.simulation_tick();
    result.fraction = clock_.fraction();
    return result;
}

void Session::poses(std::span<const int32_t> ids, PresentedPoses& out) {
    snapshots_.poses(ids, clock_.fraction(), out);
}

void Session::new_match() {
    clock_.set_gate(nullptr);
    net_.leave();
    match_content_.reset();
    clock_.reset();
    snapshots_.reset();
}

std::string Session::begin_network(std::unique_ptr<mow::net::Transport> link, NetSettings settings) {
    if (!match_content_) return "a network match needs a world built from a scenario";
    try {
        settings.identity = make_match_identity(*match_content_, visual_pack_);
    } catch (const std::exception& error) {
        return std::string("the content cannot be hashed: ") + error.what();
    }
    std::string problem = net_.begin(std::move(link), settings);
    if (problem.empty()) clock_.set_gate(&net_);
    return problem;
}

std::string Session::host_network(const std::string& address, std::uint16_t port, NetSettings settings) {
    if (networked()) return "a network match is already attached";
    auto link = std::make_unique<TcpLink>();
    if (!link->listen_on(address, port)) return link->problem();
    settings.local_player = 0;
    return begin_network(std::move(link), settings);
}

std::string Session::join_network(const std::string& host, std::uint16_t port, NetSettings settings) {
    if (networked()) return "a network match is already attached";
    auto link = std::make_unique<TcpLink>();
    if (!link->connect_to(host, port)) return link->problem();
    settings.local_player = 1;
    return begin_network(std::move(link), settings);
}

void Session::leave_network() {
    if (!networked()) return;
    clock_.set_gate(nullptr);
    net_.leave();
    simulation_.stop();
}

}  // namespace rts::bridge
