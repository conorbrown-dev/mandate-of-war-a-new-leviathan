#include "simulation/order_state.hpp"

#include <cstring>

namespace rts {

namespace {

using mow::sim::ByteReader;
using mow::sim::ByteWriter;

void put_f32(ByteWriter& out, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    out.u32(bits);
}

float get_f32(ByteReader& in) {
    const uint32_t bits = in.u32();
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

// A count read from a file may not claim more elements than bytes remain.
bool plausible(const ByteReader& in, uint64_t count, size_t min_bytes_each) {
    return in.ok() && count * min_bytes_each <= in.remaining();
}

void put_position(ByteWriter& out, const Position& p) {
    put_f32(out, p.x); put_f32(out, p.y); put_f32(out, p.z);
}

Position get_position(ByteReader& in) {
    Position p{};
    p.x = get_f32(in); p.y = get_f32(in); p.z = get_f32(in);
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

constexpr size_t kMoveBytes = 24;

} // namespace

void write_order_state(ByteWriter& out, const OrderState& s) {
    out.u32(static_cast<uint32_t>(s.move_targets.size()));
    for (const auto& [id, move] : s.move_targets) {
        out.u32(id);
        put_move(out, move);
    }
    out.u32(static_cast<uint32_t>(s.queued_moves.size()));
    for (const auto& [id, queue] : s.queued_moves) {
        out.u32(id);
        out.u32(static_cast<uint32_t>(queue.size()));
        for (const MoveTarget& move : queue) put_move(out, move);  // driving order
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
        put_f32(out, flight.x); put_f32(out, flight.y);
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
        put_f32(out, flight.airfield_x); put_f32(out, flight.airfield_y);
        out.boolean(flight.approach.has_value());
        if (flight.approach) flight.approach->write(out);
    }
    out.u32(static_cast<uint32_t>(s.air_orbits.size()));
    for (const auto& [id, orbit] : s.air_orbits) {
        out.u32(id);
        put_f32(out, orbit.cx); put_f32(out, orbit.cy);
        put_f32(out, orbit.angle); put_f32(out, orbit.radius);
    }
    out.u32(static_cast<uint32_t>(s.pending_builds.size()));
    for (const auto& [id, builds] : s.pending_builds) {
        out.u32(id);
        out.u32(static_cast<uint32_t>(builds.size()));
        for (const PendingBuild& build : builds) {  // the order they will be done in
            out.u16(build.build_type);
            put_position(out, build.target);
            put_position(out, build.approach);
            out.boolean(build.started);
        }
    }
    out.u32(static_cast<uint32_t>(s.placed_builds.size()));
    for (const PlacedBuild& placed : s.placed_builds) {
        out.u32(placed.engineer);
        out.u16(placed.build_type);
        put_position(out, placed.target);
    }
}

bool read_order_state(ByteReader& in, OrderState& s) {
    s = OrderState{};
    uint32_t count = in.u32();
    if (!plausible(in, count, 4 + kMoveBytes)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        s.move_targets[id] = get_move(in);
    }
    count = in.u32();
    if (!plausible(in, count, 8)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        const uint32_t waypoints = in.u32();
        if (!plausible(in, waypoints, kMoveBytes)) return false;
        auto& queue = s.queued_moves[id];
        for (uint32_t w = 0; w < waypoints; ++w) queue.push_back(get_move(in));
    }
    count = in.u32();
    if (!plausible(in, count, 29)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        PatrolOrder patrol;
        patrol.origin = get_position(in);
        patrol.destination = get_position(in);
        patrol.returning = in.boolean();
        s.patrol_orders[id] = patrol;
    }
    count = in.u32();
    if (!plausible(in, count, 26)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        ReconFlight flight;
        flight.x = get_f32(in); flight.y = get_f32(in);
        flight.loiter_ticks_left = in.u32();
        flight.on_station = in.boolean();
        flight.leaving = in.boolean();
        flight.next_leg_tick = in.u32();
        flight.leg = in.i32();
        s.recon_flights[id] = flight;
    }
    count = in.u32();
    if (!plausible(in, count, 29)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        FerryFlight flight;
        flight.leaving = in.boolean();
        flight.sortie = in.boolean();
        flight.landed = in.boolean();
        flight.taxiing = in.boolean();
        flight.parking_slot = in.i32();
        flight.taxi_leg = static_cast<size_t>(in.u64());
        flight.airfield_x = get_f32(in); flight.airfield_y = get_f32(in);
        if (in.boolean()) {
            AirfieldApproach approach;
            if (!approach.read(in)) return false;
            flight.approach = approach;
        }
        if (!in.ok()) return false;
        s.ferry_flights[id] = std::move(flight);
    }
    count = in.u32();
    if (!plausible(in, count, 20)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        AirOrbit orbit;
        orbit.cx = get_f32(in); orbit.cy = get_f32(in);
        orbit.angle = get_f32(in); orbit.radius = get_f32(in);
        s.air_orbits[id] = orbit;
    }
    count = in.u32();
    if (!plausible(in, count, 8)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        const uint32_t builds = in.u32();
        if (!plausible(in, builds, 27)) return false;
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
    if (!plausible(in, count, 18)) return false;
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
