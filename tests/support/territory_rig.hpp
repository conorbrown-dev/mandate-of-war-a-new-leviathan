#pragma once
// A TEST FIXTURE: territory's functions with the state they take kept beside them. It decides
// nothing. One made by itself holds its own state; one made for a match works on the match's.

#include <memory>
#include <vector>

#include "mow/sim/bytes.hpp"
#include "territory/forward_base_system.hpp"
#include "territory/installations.hpp"
#include "territory/zones.hpp"

namespace rts {

class TerritoryRig {
public:
    TerritoryRig() : own_(std::make_unique<TerritoryState>()), state_(own_.get()) {}
    explicit TerritoryRig(TerritoryState& state) : state_(&state) {}

    TerritoryState& state() const { return *state_; }
    void add_installation(Fixed x, Fixed y, InstallationType type, FactionId faction) {
        territory::add_installation(*state_, x, y, type, faction);
    }
    void remove_installation(Fixed x, Fixed y, InstallationType type) {
        territory::remove_installation(*state_, x, y, type);
    }
    InstallationState get_installation_at(Fixed x, Fixed y) const {
        return territory::installation_at(*state_, x, y);
    }
    bool has_active_installation(FactionId faction, InstallationType type) const {
        return territory::has_active_installation(*state_, faction, type);
    }
    bool get_active_installation_position(FactionId faction, InstallationType type, Fixed& x, Fixed& y) const {
        return territory::active_installation_position(*state_, faction, type, x, y);
    }
    std::size_t active_installation_count(FactionId faction, InstallationType type) const {
        return territory::active_installation_count(*state_, faction, type);
    }
    bool get_active_installation_position_near(FactionId faction, InstallationType type, Fixed query_x, Fixed query_y,
                                               std::optional<Fixed> max_distance, Fixed& x, Fixed& y) const {
        return territory::active_installation_position_near(*state_, faction, type, query_x, query_y, max_distance, x, y);
    }
    std::vector<ActiveInstallation> active_installations() const { return territory::active_installations(*state_); }
    void assign_zone(Fixed x, Fixed y, Fixed radius, ZoneType type, FactionId faction) {
        territory::assign_zone(*state_, x, y, radius, type, faction);
    }
    bool can_progress_to(ZoneType from, ZoneType to) const { return territory::can_progress_to(from, to); }
    Amount calculate_progress_rate(ZoneType zone, FactionId faction) const {
        return territory::zone_progress_rate(zone, faction);
    }
    std::size_t zone_count() const { return state_->zones.size(); }
    const std::vector<ZoneData>& get_zones() const { return state_->zones; }
    void reset() { *state_ = TerritoryState{}; }
    void update() { territory::forward_base_system(state_->installations); }
    void write(mow::sim::ByteWriter& out, const CapabilityTable& capabilities) const {
        write_territory(out, *state_, capabilities);
    }
    bool read(mow::sim::ByteReader& in, CapabilityTable& capabilities) {
        return read_territory(in, *state_, capabilities);
    }

private:
    std::unique_ptr<TerritoryState> own_;
    TerritoryState* state_;
};

}  // namespace rts
