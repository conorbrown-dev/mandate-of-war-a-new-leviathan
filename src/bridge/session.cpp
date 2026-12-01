#include "bridge/session.hpp"

#include <algorithm>
#include <cmath>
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

std::string Session::begin_lobby(std::unique_ptr<mow::net::Transport> link, mow::net::LobbyConfig config) {
    if (networked()) return "a network match is already attached";
    if (lobby_) return "a lobby is already open";
    if (!link) return "there is no link";
    config.build_version = kNetworkBuildVersion;
    lobby_link_ = std::move(link);
    lobby_ = std::make_unique<mow::net::Lobby>(*lobby_link_, std::move(config));
    lobby_milliseconds_ = 0.0;
    if (lobby_->state() == mow::net::LobbyState::Closed) {
        const std::string why = lobby_->message();
        lobby_.reset();
        lobby_link_.reset();
        return why;
    }
    return {};
}

std::string Session::host_lobby(const std::string& address, std::uint16_t port, const std::string& name,
                                const mow::net::LobbySettings& settings) {
    if (networked() || lobby_) return "a network match or lobby is already open";
    auto link = std::make_unique<TcpLink>();
    if (!link->listen_on(address, port)) return link->problem();
    mow::net::LobbyConfig config;
    config.host = true;
    config.name = name;
    config.settings = settings;
    return begin_lobby(std::move(link), std::move(config));
}

std::string Session::join_lobby(const std::string& host, std::uint16_t port, const std::string& name) {
    if (networked() || lobby_) return "a network match or lobby is already open";
    auto link = std::make_unique<TcpLink>();
    if (!link->connect_to(host, port)) return link->problem();
    mow::net::LobbyConfig config;
    config.name = name;
    return begin_lobby(std::move(link), std::move(config));
}

void Session::update_lobby(double real_seconds) {
    if (!lobby_) return;
    if (std::isfinite(real_seconds) && real_seconds > 0.0) lobby_milliseconds_ += std::min(real_seconds, 1.0) * 1000.0;
    const auto whole = static_cast<std::uint32_t>(lobby_milliseconds_);
    lobby_milliseconds_ -= whole;
    lobby_->update(whole);
}

void Session::close_lobby() {
    if (!lobby_) return;
    lobby_->leave();
    lobby_.reset();
    lobby_link_.reset();
}

std::string Session::begin_network_from_lobby(NetSettings settings) {
    if (!lobby_ || lobby_->state() != mow::net::LobbyState::Started) return "no lobby has started";
    settings.local_player = lobby_->is_host() ? 0 : 1;
    settings.input_delay_ticks = lobby_->settings().input_delay_ticks;
    settings.handshake_timeout_seconds = 180.0;
    auto held = lobby_->take_held();
    lobby_.reset();
    return begin_network(mow::net::after_lobby(std::move(lobby_link_), std::move(held)), settings);
}

void Session::leave_network() {
    if (!networked()) return;
    clock_.set_gate(nullptr);
    net_.leave();
    simulation_.stop();
}

}  // namespace rts::bridge
