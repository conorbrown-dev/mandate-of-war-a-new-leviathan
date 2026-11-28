#pragma once

#include "data/balance_rules.hpp"
#include "simulation/number_types.hpp"
#include <cstdint>
#include <map>
#include <vector>

#include "ecs/entity.hpp"
#include "mow/sim/ticks.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

// A port is a map site on the coast. The side that holds it can bring forces
// and supplies in by cargo ship, so holding ports is how a side controls the
// sea lanes. Capture works like the power stations and depots: a ground unit
// that stays at the port, with no enemy ground unit there, takes it.
// The figures are data/balance.json's (ports).
// A port held by a side is a target: it has hit points, can be shot to rubble
// and then serves nobody until it is repaired. Neutral ports have no owner to
// attack and cannot be damaged. A damaged port works again once repair has
// brought it back to its service health. Repair is so many hit points a second
// for each of the owner's engineers at the quay, at a price in Materials for each.
inline Amount port_max_health() { return balance_rules().ports.max_health; }

struct Port {
    uint32_t id = 0;
    // The quay, on land: where it is captured and where cargo is landed.
    Fixed x;
    Fixed y;
    // Where a ship ties up, in the water beside the quay.
    Fixed berth_x;
    Fixed berth_y;
    // Where ships enter the map, in the water, at the start of the sea lane.
    Fixed entry_x;
    Fixed entry_y;
    // -1 is neutral: nobody can ship in through it.
    int owner = -1;
    // The side currently taking it and how long it has held on.
    int claimant = -1;
    uint32_t hold_ticks = 0;
    Amount hp = port_max_health();
    // Rubble: out of service until repaired back to the service health.
    bool destroyed = false;
    // The facility entity that weapons shoot at while the port is held.
    EntityId entity = INVALID_ENTITY;
};

// Marks the hidden entity that stands for a held port so weapons can hit it.
struct PortFacility {
    uint32_t port_id = 0;
};

struct PortPresence {
    int faction = 0;
    Fixed x;
    Fixed y;
};

class PortNetwork {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    static constexpr int kFactions = 3;

    void reset() { ports_.clear(); }
    bool active() const { return !ports_.empty(); }

    bool add(const Port& port);
    const std::map<uint32_t, Port>& ports() const { return ports_; }
    const Port* port(uint32_t id) const;
    bool set_owner(uint32_t id, int owner);
    Port* mutable_port(uint32_t id);
    // Held by this side and not in ruins: the ports it can ship through.
    std::vector<uint32_t> usable_by(int faction) const;
    std::vector<uint32_t> owned_by(int faction) const;

    // Advances captures from the ground units now at the ports. Returns the
    // ports that changed hands this step.
    std::vector<uint32_t> update(const std::vector<PortPresence>& ground_units);   // one tick

private:
    std::map<uint32_t, Port> ports_;
};

} // namespace rts
