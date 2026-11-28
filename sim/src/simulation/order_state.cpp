#include "simulation/order_state.hpp"

#include "util/state_io.hpp"

namespace rts {

namespace {

using mow::sim::ByteReader;
using mow::sim::ByteWriter;

using state_io::get_fixed;
using state_io::put_fixed;

// A count read from a file may not claim more elements than bytes remain.
bool plausible(const ByteReader& in, uint64_t count, size_t min_bytes_each) {
    return in.ok() && count * min_bytes_each <= in.remaining();
}

void put_position(ByteWriter& out, const Position& p) {
    put_fixed(out, p.x); put_fixed(out, p.y); put_fixed(out, p.z);
}

Position get_position(ByteReader& in) {
    Position p{};
    p.x = get_fixed(in); p.y = get_fixed(in); p.z = get_fixed(in);
    return p;
}

void put_move(ByteWriter& out, const MoveTarget& m) {
    put_position(out, m.arrival);
    put_position(out, m.strategic_route);
}

MoveTarget get_move(ByteReader& in) {
    MoveTarget m{};
    m.arrival = get_position(in);
    m.strategic_route = get_position(in);
    return m;
}

constexpr size_t kPositionBytes = 24;
constexpr size_t kMoveBytes = 2 * kPositionBytes;

} // namespace

namespace {

const std::deque<MoveTarget>& legs_of(const std::deque<MoveTarget>& queue) { return queue; }
const std::vector<MoveTarget>& legs_of(const MoveQueue& queue) { return queue.legs; }
const std::deque<PendingBuild>& builds_of(const std::deque<PendingBuild>& builds) { return builds; }
const std::vector<PendingBuild>& builds_of(const EngineerBuilds& builds) { return builds.list; }

// The order section: seven tables in ascending entity id, then the log. `Tables` is either the
// maps of an OrderState or the components, so there is one layout.
template<typename Tables>
void write_tables(ByteWriter& out, const Tables& s, const std::vector<PlacedBuild>& placed_builds) {
    out.u32(static_cast<uint32_t>(s.move_targets.size()));
    for (const auto& [id, move] : s.move_targets) {
        out.u32(id);
        put_move(out, move);
    }
    out.u32(static_cast<uint32_t>(s.queued_moves.size()));
    for (const auto& [id, queue] : s.queued_moves) {
        out.u32(id);
        out.u32(static_cast<uint32_t>(legs_of(queue).size()));
        for (const MoveTarget& move : legs_of(queue)) put_move(out, move);  // driving order
    }
    out.u32(static_cast<uint32_t>(s.patrol_orders.size()));
    for (const auto& [id, patrol] : s.patrol_orders) {
        out.u32(id);
        put_position(out, patrol.origin);
        put_position(out, patrol.destination);
        out.boolean(patrol.returning);
    }
    out.u32(static_cast<uint32_t>(s.recon_flights.size()));
    for (const auto& [id, flight] : s.recon_flights) {
        out.u32(id);
        put_fixed(out, flight.x); put_fixed(out, flight.y);
        out.u32(flight.loiter_ticks_left);
        out.boolean(flight.on_station);
        out.boolean(flight.leaving);
        out.u32(flight.next_leg_tick);
        out.i32(flight.leg);
    }
    out.u32(static_cast<uint32_t>(s.ferry_flights.size()));
    for (const auto& [id, flight] : s.ferry_flights) {
        out.u32(id);
        out.boolean(flight.leaving);
        out.boolean(flight.sortie);
        out.boolean(flight.landed);
        out.boolean(flight.taxiing);
        out.i32(flight.parking_slot);
        out.u64(flight.taxi_leg);
        put_fixed(out, flight.airfield_x); put_fixed(out, flight.airfield_y);
        out.boolean(flight.approach.has_value());
        if (flight.approach) flight.approach->write(out);
    }
    out.u32(static_cast<uint32_t>(s.air_orbits.size()));
    for (const auto& [id, orbit] : s.air_orbits) {
        out.u32(id);
        put_fixed(out, orbit.cx); put_fixed(out, orbit.cy);
        out.u32(orbit.angle.turn32); put_fixed(out, orbit.radius);
    }
    out.u32(static_cast<uint32_t>(s.pending_builds.size()));
    for (const auto& [id, builds] : s.pending_builds) {
        out.u32(id);
        out.u32(static_cast<uint32_t>(builds_of(builds).size()));
        for (const PendingBuild& build : builds_of(builds)) {  // the order they will be done in
            out.u16(build.build_type);
            put_position(out, build.target);
            put_position(out, build.approach);
            out.boolean(build.started);
        }
    }
    out.u32(static_cast<uint32_t>(placed_builds.size()));
    for (const PlacedBuild& placed : placed_builds) {
        out.u32(placed.engineer);
        out.u16(placed.build_type);
        put_position(out, placed.target);
    }
}

// One component type seen as a table: (id, component), ascending.
template<typename T>
struct ComponentTable {
    const ComponentManager& components;
    struct Entry {
        EntityId first;
        const T& second;
    };
    struct Iterator {
        const ComponentManager* components;
        uint64_t at;
        Entry operator*() const {
            const auto id = static_cast<EntityId>(at);
            return {id, *components->get_component<T>(id)};
        }
        Iterator& operator++() {
            at = components->first_with<T>(at + 1);
            return *this;
        }
        bool operator!=(const Iterator& other) const { return at != other.at; }
    };
    Iterator begin() const { return {&components, components.first_with<T>(0)}; }
    Iterator end() const { return {&components, ComponentManager::kNoEntity}; }
    size_t size() const {
        size_t count = 0;
        for (Iterator it = begin(); it != end(); ++it) ++count;
        return count;
    }
};

struct ComponentTables {
    ComponentTable<MoveTarget> move_targets;
    ComponentTable<MoveQueue> queued_moves;
    ComponentTable<PatrolOrder> patrol_orders;
    ComponentTable<ReconFlight> recon_flights;
    ComponentTable<FerryFlight> ferry_flights;
    ComponentTable<AirOrbit> air_orbits;
    ComponentTable<EngineerBuilds> pending_builds;
};
// One table for every order component: a new one must be written, read, collected and placed.
static_assert(OrderComponents::size == 7);

ComponentTables tables_of(const ComponentManager& c) { return {{c}, {c}, {c}, {c}, {c}, {c}, {c}}; }

}  // namespace

void write_order_state(ByteWriter& out, const OrderState& state) { write_tables(out, state, state.placed_builds); }

void write_orders(ByteWriter& out, const ComponentManager& components, const std::vector<PlacedBuild>& placed) {
    write_tables(out, tables_of(components), placed);
}

OrderState collect_orders(const ComponentManager& components, const std::vector<PlacedBuild>& placed) {
    const ComponentTables tables = tables_of(components);
    OrderState s;
    for (const auto& [id, move] : tables.move_targets) s.move_targets.emplace(id, move);
    for (const auto& [id, queue] : tables.queued_moves)
        s.queued_moves.emplace(id, std::deque<MoveTarget>(queue.legs.begin(), queue.legs.end()));
    for (const auto& [id, patrol] : tables.patrol_orders) s.patrol_orders.emplace(id, patrol);
    for (const auto& [id, flight] : tables.recon_flights) s.recon_flights.emplace(id, flight);
    for (const auto& [id, flight] : tables.ferry_flights) s.ferry_flights.emplace(id, flight);
    for (const auto& [id, orbit] : tables.air_orbits) s.air_orbits.emplace(id, orbit);
    for (const auto& [id, builds] : tables.pending_builds)
        s.pending_builds.emplace(id, std::deque<PendingBuild>(builds.list.begin(), builds.list.end()));
    s.placed_builds = placed;
    return s;
}

void place_orders(OrderState&& s, ComponentManager& components, std::vector<PlacedBuild>& placed) {
    for (const auto& [id, move] : s.move_targets) components.add_component(id, move);
    for (const auto& [id, queue] : s.queued_moves)
        components.add_component(id, MoveQueue{{queue.begin(), queue.end()}});
    for (const auto& [id, patrol] : s.patrol_orders) components.add_component(id, patrol);
    for (const auto& [id, flight] : s.recon_flights) components.add_component(id, flight);
    for (const auto& [id, flight] : s.ferry_flights) components.add_component(id, flight);
    for (const auto& [id, orbit] : s.air_orbits) components.add_component(id, orbit);
    for (const auto& [id, builds] : s.pending_builds)
        components.add_component(id, EngineerBuilds{{builds.begin(), builds.end()}});
    placed = std::move(s.placed_builds);
}

bool read_order_state(ByteReader& in, OrderState& s) {
    s = OrderState{};
    uint32_t count = in.u32();
    if (!plausible(in, count, 4 + kMoveBytes)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        if (id >= kMostEntityIds) return false;
        s.move_targets[id] = get_move(in);
    }
    count = in.u32();
    if (!plausible(in, count, 8)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        if (id >= kMostEntityIds) return false;
        const uint32_t waypoints = in.u32();
        if (!plausible(in, waypoints, kMoveBytes)) return false;
        auto& queue = s.queued_moves[id];
        for (uint32_t w = 0; w < waypoints; ++w) queue.push_back(get_move(in));
    }
    count = in.u32();
    if (!plausible(in, count, 4 + 2 * kPositionBytes + 1)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        if (id >= kMostEntityIds) return false;
        PatrolOrder patrol;
        patrol.origin = get_position(in);
        patrol.destination = get_position(in);
        patrol.returning = in.boolean();
        s.patrol_orders[id] = patrol;
    }
    count = in.u32();
    if (!plausible(in, count, 34)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        if (id >= kMostEntityIds) return false;
        ReconFlight flight;
        flight.x = get_fixed(in); flight.y = get_fixed(in);
        flight.loiter_ticks_left = in.u32();
        flight.on_station = in.boolean();
        flight.leaving = in.boolean();
        flight.next_leg_tick = in.u32();
        flight.leg = in.i32();
        s.recon_flights[id] = flight;
    }
    count = in.u32();
    if (!plausible(in, count, 37)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        if (id >= kMostEntityIds) return false;
        FerryFlight flight;
        flight.leaving = in.boolean();
        flight.sortie = in.boolean();
        flight.landed = in.boolean();
        flight.taxiing = in.boolean();
        flight.parking_slot = in.i32();
        flight.taxi_leg = static_cast<size_t>(in.u64());
        flight.airfield_x = get_fixed(in); flight.airfield_y = get_fixed(in);
        if (in.boolean()) {
            AirfieldApproach approach;
            if (!approach.read(in)) return false;
            flight.approach = approach;
        }
        if (!in.ok()) return false;
        s.ferry_flights[id] = std::move(flight);
    }
    count = in.u32();
    if (!plausible(in, count, 32)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        if (id >= kMostEntityIds) return false;
        AirOrbit orbit;
        orbit.cx = get_fixed(in); orbit.cy = get_fixed(in);
        orbit.angle = mow::sim::Angle::from_raw(in.u32()); orbit.radius = get_fixed(in);
        s.air_orbits[id] = orbit;
    }
    count = in.u32();
    if (!plausible(in, count, 8)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        if (id >= kMostEntityIds) return false;
        const uint32_t builds = in.u32();
        if (!plausible(in, builds, 2 + 2 * kPositionBytes + 1)) return false;
        auto& queue = s.pending_builds[id];
        for (uint32_t b = 0; b < builds; ++b) {
            PendingBuild build;
            build.build_type = in.u16();
            build.target = get_position(in);
            build.approach = get_position(in);
            build.started = in.boolean();
            queue.push_back(build);
        }
    }
    count = in.u32();
    if (!plausible(in, count, 4 + 2 + kPositionBytes)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        PlacedBuild placed;
        placed.engineer = in.u32();
        placed.build_type = in.u16();
        placed.target = get_position(in);
        s.placed_builds.push_back(placed);
    }
    return in.ok();
}

} // namespace rts
