#pragma once

#include "simulation/number_types.hpp"
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "ai/ai_doctrine.hpp"
#include "ai/ai_state.hpp"
#include "ecs/entity.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/production.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts {

class AiPlayer;

class AIManager {
public:
    AIManager() : own_(std::make_unique<AiState>()), state_(*own_) {}
    explicit AIManager(AiState& state) : state_(state) {}
    ~AIManager() = default;

    const AiState& state() const { return state_; }
    AiState& state() { return state_; }

    // Binds the manager to the match it plays in, as its player (ai_player.hpp): what it may ask
    // and the orders it may give. It forgets what it remembered.
    void set_player(AiPlayer* player);
    void set_faction_id(FactionId faction_id);
    // The same from a plain number. A number that names no side is refused, never wrapped into one.
    bool set_faction_index(int faction_index);
    
    void update();   // one tick; decides when its interval comes round
    void reset();

    std::vector<EntityId> get_visible_units() const;
    std::vector<EntityId> get_enemy_units() const;
    const std::vector<std::vector<EntityId>>& army_groups() const { return state_.army_groups; }
    EntityId focus_target() const { return state_.focus_target; }
    EntityId expansion_target() const { return state_.expansion_target; }
    Fixed front_x() const { return state_.front_x; }
    Fixed front_y() const { return state_.front_y; }
    Fixed staging_x() const { return state_.staging_x; }
    Fixed staging_y() const { return state_.staging_y; }
    
    void gather_resources();
    void produce_units();
    void attack_enemy();
    void defend_base();
    void set_objective(Fixed x, Fixed y);
    // Holds units at home until a wave is ready, then commits them together.
    // Each wave grows by wave_growth up to max_wave.
    // The rectangle is the sector the briefing names, which is all the player is
    // told too. The AI learns where the enemy is the same way: by seeing it.
    void configure_assault(Fixed min_x, Fixed min_y, Fixed max_x, Fixed max_y, int first_wave, int wave_growth, int max_wave);
    int waves_launched() const { return state_.waves_launched; }
    bool is_committed(EntityId unit) const { return state_.committed.contains(unit); }
    int scout_count() const;
    int recon_flights_ordered() const { return state_.recon_flights_ordered; }
    // Forces arrive by transport, so the AI needs its own airfield to receive
    // them, built by its Field Engineer at the ordinary price, as the player does.
    int airfield_orders() const { return state_.airfield_orders; }
    int fuel_shipments_ordered() const { return state_.fuel_shipments_ordered; }
    int paradrops_ordered() const { return state_.paradrops_ordered; }
    // Which of two scout types a side buys or drops when it has more than one: the one with the
    // lowest id. `held` is the choice so far, `candidate` another it could order.
    static UnitType preferred_scout(std::optional<UnitType> held, UnitType candidate);

    // Style and difficulty. Both stay in force across reset() until changed.
    void set_doctrine(const AIDoctrine& doctrine);
    void set_difficulty(const AIDifficulty& difficulty);
    void restore_default_doctrine();
    // The ones in force: the data's defaults until a manager is given others.
    const AIDoctrine& doctrine() const;
    const AIDifficulty& difficulty() const;
    int next_wave_size() const { return state_.next_wave_size; }
    bool is_home_guard(EntityId unit) const { return state_.home_guard.contains(unit); }
    int port_squad_size() const { return static_cast<int>(state_.port_squad.size()); }
    uint32_t port_target() const { return state_.port_target; }
    int sea_orders() const { return state_.sea_orders; }
    uint32_t port_repair_target() const { return state_.port_repair_target; }
    int port_repair_orders() const { return state_.port_repair_orders; }

private:
    AiPlayer* player_ = nullptr;   // wiring, not state
    // The manager is a system: everything it remembers is in the state. It is bound to the
    // world's; one made by itself (as tests do) holds one for itself.
    std::unique_ptr<AiState> own_;
    AiState& state_;

    void apply_wave_plan();
    void take_default_style_if_none();
    
    void update_visibility();
    void apply_reaction_delay();
    void update_sectors();
    void update_scouts();
    void update_sweep();
    void produce_for_assault(EntityId base);
    void build_airfield(EntityId base);
    void order_fuel(EntityId base);
    void order_paradrop(EntityId base);
    Amount own_fuel() const;
    bool holding_for_fuel(Amount price) const;
    bool find_airfield_site(EntityId base, Fixed& site_x, Fixed& site_y) const;
    // False when the transport rule would refuse this unit now.
    bool can_receive(UnitType type) const;
    bool holding_for_repair(Amount price) const;
    bool airfield_expected() const;
    size_t stalest_sector(Fixed x, Fixed y, EntityId scout = INVALID_ENTITY, EntityId group = INVALID_ENTITY) const;
    // Which of a wave's search groups a unit is in.
    static EntityId sweep_group(EntityId unit);
    bool sweep_target(EntityId unit, Fixed& x, Fixed& y) const;
    size_t plot_recon_flight(Fixed view_range, Fixed base_x, Fixed base_y);
    bool is_recon_asset(EntityId unit) const;
    bool nearest_contact(Fixed x, Fixed y, Fixed& contact_x, Fixed& contact_y) const;
    void update_waves();
    void update_port_squad();
    void update_port_repair();
    bool home_threatened(EntityId base) const;
    void update_operational_plan();
    void plan_expansion();
    EntityId select_focus_target(EntityId base) const;
};

} // namespace rts
