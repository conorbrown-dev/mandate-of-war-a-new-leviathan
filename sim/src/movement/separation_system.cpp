#include "movement/separation_system.hpp"

#include <algorithm>
#include <map>
#include <utility>
#include <vector>

#include "ecs/components/faction.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/movement_tuning.hpp"
#include "simulation/number_types.hpp"

namespace rts::movement {

void separation_system(const SeparationWorld& w) {
    // The movement figures, read once: they are the same for the whole pass.
    const MovementRules& t = tuning();
    const size_t max_neighbors = static_cast<size_t>(t.separation_max_neighbors);
    // Ground vehicles only: aircraft and vessels have no GroundSteering.
    // Overlap is looked for in a per-tick hash grid sized to the largest hull.
    // A stopped unit that is overlapped drives to a free spot, and back once
    // its old spot is clear; hulls are only pushed apart when no spot is
    // clear, or for two moving units deeply overlapped. Pushes are computed
    // from the same positions and then applied in entity order, so the result
    // does not depend on the order pairs are visited and stays deterministic.
    // All the geometry is Fixed (S17); positions go back to the components at the end.
    struct Body {
        EntityId id;
        Position* pos;
        Fixed x, y;        // where it is at the start of this pass
        Fixed radius;
        const MoveTarget* target;
        GroundSteering* steering;
    };
    std::vector<Body> bodies;
    Fixed max_radius;
    for (const auto id : w.moves.components.view<Position, GroundSteering>(w.entities.get_entities())) {
        const auto* health = w.moves.components.get_component<Health>(id);
        if (health && (health->is_dead || health->current <= Amount::zero())) continue;
        auto* pos = w.moves.components.get_component<Position>(id);
        auto* steering = w.moves.components.get_component<GroundSteering>(id);
        if (!pos || !steering) continue;
        const MoveTarget* target = w.moves.components.get_component<MoveTarget>(id);
        // A yield ends when its move does: it arrived, was stopped, or timed out.
        if (steering->yield_cooldown > 0) --steering->yield_cooldown;
        if (steering->yield_retry > 0) --steering->yield_retry;
        if (steering->yielding) {
            if (!target) {
                steering->yielding = false;
                steering->yield_ticks_left = 0;
                steering->yield_cooldown = static_cast<uint16_t>(t.yield_cooldown_ticks);
            } else if (steering->yield_ticks_left == 0 || --steering->yield_ticks_left == 0) {
                complete_move(w.moves, id);
                continue;
            }
        }
        bodies.push_back({id, pos, pos->x, pos->y, steering->footprint_radius,
                          target, steering});
        max_radius = mow::sim::max(max_radius, bodies.back().radius);
    }
    if (bodies.size() < 2 || max_radius <= Fixed::zero()) return;

    const Fixed contact_slack = t.separation_contact_slack;
    const Fixed cell = Fixed::from_int(2) * max_radius * contact_slack;
    const auto cell_of = [cell](Fixed v) {
        std::int64_t quotient = v.raw() / cell.raw();
        if (v.raw() % cell.raw() != 0 && v.raw() < 0) --quotient;
        return static_cast<int32_t>(quotient);
    };
    const auto key_of = [](int32_t cx, int32_t cy) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy);
    };
    // (cell, body) pairs sorted by both, so each cell's bodies are one run in ascending order.
    using Entry = std::pair<uint64_t, uint32_t>;
    std::vector<Entry> buckets;
    buckets.reserve(bodies.size());
    for (uint32_t index = 0; index < bodies.size(); ++index) {
        buckets.emplace_back(key_of(cell_of(bodies[index].x), cell_of(bodies[index].y)), index);
    }
    std::sort(buckets.begin(), buckets.end());   // total-order: every (cell, body) pair is unique
    // Each cell's run of bodies, in an open-addressing table by cell key: every
    // unit looks up nine cells, and searching the sorted list for each cost more
    // than the rest of the pass. A slot with end == 0 is empty.
    struct Run { uint64_t key; uint32_t begin, end; };
    size_t slots = 16;
    while (slots < buckets.size() * 2) slots *= 2;
    std::vector<Run> runs(slots, Run{0, 0, 0});
    const auto slot_of = [mask = slots - 1](uint64_t key) {
        return static_cast<size_t>((key * 0x9e3779b97f4a7c15ULL) >> 32) & mask;
    };
    for (uint32_t at = 0; at < buckets.size();) {
        const uint64_t key = buckets[at].first;
        uint32_t end = at + 1;
        while (end < buckets.size() && buckets[end].first == key) ++end;
        size_t slot = slot_of(key);
        while (runs[slot].end != 0) slot = (slot + 1) & (slots - 1);
        runs[slot] = {key, at, end};
        at = end;
    }
    const auto bucket_of = [&buckets, &runs, &slot_of, mask = slots - 1](uint64_t key) {
        for (size_t slot = slot_of(key); runs[slot].end != 0; slot = (slot + 1) & mask) {
            if (runs[slot].key == key) return std::pair{buckets.begin() + runs[slot].begin, buckets.begin() + runs[slot].end};
        }
        return std::pair{buckets.end(), buckets.end()};
    };

    // Spots units are driving to, whether sent there or stepping aside, so a
    // unit making room does not park where another is about to stop. Kept in
    // the same kind of grid as the bodies and built only when a unit needs to
    // find a spot, which most ticks none does.
    struct Spot { Fixed x, y, radius; };
    std::map<uint64_t, std::vector<Spot>> reserved;
    bool reserved_built = false;
    const auto reserve = [&](Fixed x, Fixed y, Fixed radius) {
        reserved[key_of(cell_of(x), cell_of(y))].push_back({x, y, radius});
    };
    const auto ensure_reserved = [&]() {
        if (reserved_built) return;
        reserved_built = true;
        for (const auto& body : bodies) {
            if (body.target) reserve(body.target->arrival.x, body.target->arrival.y, body.radius);
        }
    };
    const auto walkable = [&w](Fixed fx, Fixed fy) {
        return w.moves.grids.ground.is_walkable(w.moves.grids.ground.to_grid_x(fx), w.moves.grids.ground.to_grid_y(fy)) && construction::is_land_position(w.map, fx, fy);
    };
    // Whether a hull of this radius fits at a point: no other hull, nor spot
    // someone is driving to, within `slack` times contact. Returning home asks
    // only for contact, so a spot where the unit stood touching a neighbour is
    // still its own.
    const auto clear_of_others = [&](uint32_t self, Fixed x, Fixed y, Fixed radius, Fixed slack) {
        ensure_reserved();
        const int32_t px = cell_of(x), py = cell_of(y);
        // More units around than will be looked at answers "not clear" whatever
        // they are, so count them before looking at any: in a packed crowd that
        // is most searches.
        size_t around = 0;
        for (int32_t ox = -1; ox <= 1; ++ox) {
            for (int32_t oy = -1; oy <= 1; ++oy) {
                const auto [first, last] = bucket_of(key_of(px + ox, py + oy));
                around += static_cast<size_t>(last - first);
            }
        }
        if (around > max_neighbors) return false;
        // Any order gives the same answer; the spot's own cell is where
        // something in the way is most likely to be.
        constexpr int32_t kNearestFirst[3] = {0, -1, 1};
        for (const int32_t ox : kNearestFirst) {
            for (const int32_t oy : kNearestFirst) {
                const auto held = reserved.find(key_of(px + ox, py + oy));
                if (held != reserved.end()) {
                    for (const auto& spot : held->second) {
                        if (motion::closer_than(x - spot.x, y - spot.y, (radius + spot.radius) * slack)) return false;
                    }
                }
                const auto [first, last] = bucket_of(key_of(px + ox, py + oy));
                for (auto entry = first; entry != last; ++entry) {
                    const uint32_t k = entry->second;
                    if (k == self) continue;
                    const Body& other = bodies[k];
                    if (motion::closer_than(x - other.x, y - other.y, (radius + other.radius) * slack)) return false;
                }
            }
        }
        return true;
    };

    // Units that stepped aside drive back once their old spot is clear.
    for (uint32_t i = 0; i < bodies.size(); ++i) {
        Body& body = bodies[i];
        GroundSteering& gs = *body.steering;
        if (!gs.yield_home_valid) continue;
        if (body.target && !gs.yielding) {
            gs.yield_home_valid = false; // given another order meanwhile
            continue;
        }
        if (body.target || gs.yield_cooldown > 0) continue; // still driving, or just finished
        const Fixed hx = gs.yield_home_x, hy = gs.yield_home_y;
        if (motion::within(body.x - hx, body.y - hy, t.yield_home_arrival)) {
            gs.yield_home_valid = false;
            continue;
        }
        if (gs.yield_home_wait == 0 || --gs.yield_home_wait == 0) {
            gs.yield_home_valid = false;
            continue;
        }
        const Fixed two = Fixed::from_int(2);
        if (!walkable(hx, hy) || !walkable((hx + body.x) / two, (hy + body.y) / two) ||
            !clear_of_others(i, hx, hy, body.radius, Fixed::one())) continue;
        if (assign_move_target(w.moves, body.id, gs.yield_home_x, gs.yield_home_y, gs.yield_home_x, gs.yield_home_y)) {
            gs.yielding = true;
            gs.yield_ticks_left = static_cast<uint16_t>(t.yield_max_ticks);
            body.target = w.moves.components.get_component<MoveTarget>(body.id);
            reserve(hx, hy, body.radius);
        }
    }

    std::vector<Fixed> push_x(bodies.size()), push_y(bodies.size());
    std::vector<uint8_t> arrived(bodies.size(), 0);
    // A neighbour that overlaps a stopped unit enough to ask it to make room.
    struct YieldRequest {
        uint32_t yielder;
        uint32_t other;
        Fixed away_x, away_y; // unit vector from the other unit towards the yielder
        Fixed overlap;        // contact - distance
        bool other_moving;    // a passer-by, so the yielder's own spot is worth returning to
    };
    // The strongest overlap each stopped unit has been asked to make room for.
    // One per unit: a crowd has thousands of overlapping pairs and a unit only
    // needs one reason to move.
    std::vector<YieldRequest> request_of(bodies.size());
    std::vector<uint8_t> has_request(bodies.size(), 0);
    std::vector<uint32_t> requested;
    // Whether this overlap would become the one the unit is asked to make room for.
    const auto replaces_request = [&](uint32_t yielder, uint32_t other, Fixed overlap) {
        if (!has_request[yielder]) return true;
        const auto& held = request_of[yielder];
        return overlap > held.overlap || (overlap == held.overlap && other < held.other);
    };
    const auto record_request = [&](const YieldRequest& request) {
        if (!has_request[request.yielder]) {
            has_request[request.yielder] = 1;
            requested.push_back(request.yielder);
        }
        request_of[request.yielder] = request;
    };
    const auto occupies_destination = [&t](const Body& mover, const Body& other, Fixed contact) {
        if (!mover.target || mover.steering->yielding) return false;
        const Fixed tx = mover.target->arrival.x, ty = mover.target->arrival.y;
        // A unit sitting on the destination that is stopped, or is bound for
        // the same spot. A unit only driving through it does not count.
        const Fixed on_spot = contact * t.separation_on_spot_fraction;
        if (motion::closer_than(other.x - tx, other.y - ty, on_spot) &&
            (!other.target ||
             motion::closer_than(other.target->arrival.x - tx, other.target->arrival.y - ty, on_spot))) return true;
        // A stopped unit that was sent to the same spot: the crowd around
        // that spot has reached it, so join the crowd's edge.
        if (other.target || !other.steering->has_settled_goal) return false;
        if (!motion::closer_than(other.steering->settled_goal_x - tx,
                                 other.steering->settled_goal_y - ty, on_spot)) return false;
        return motion::within(mover.x - tx, mover.y - ty, t.crowded_arrival_distance);
    };
    const auto can_yield = [](const Body& body) {
        return !body.target && !body.steering->yielding && body.steering->yield_cooldown == 0 &&
               body.steering->yield_retry == 0;
    };
    const Fixed yield_overlap = t.yield_overlap_fraction;
    const Fixed deep = t.separation_deep_fraction;
    const Fixed mover_share = t.separation_mover_share;
    const Fixed resolve = t.separation_resolve_fraction;
    const Fixed half = Fixed::from_ratio(1, 2);
    for (uint32_t i = 0; i < bodies.size(); ++i) {
        const Body& a = bodies[i];
        const int32_t cx = cell_of(a.x), cy = cell_of(a.y);
        size_t examined = 0;
        for (int32_t ox = -1; ox <= 1 && examined < max_neighbors; ++ox) {
            for (int32_t oy = -1; oy <= 1 && examined < max_neighbors; ++oy) {
                const auto [begin, last] = bucket_of(key_of(cx + ox, cy + oy));
                // Bodies in a cell are in ascending order. Skip earlier pairs
                // without repeatedly scanning a crowded cell.
                const auto first = std::upper_bound(begin, last, Entry{key_of(cx + ox, cy + oy), i});
                for (auto entry = first; entry != last && examined < max_neighbors; ++entry) {
                    ++examined;
                    const uint32_t j = entry->second;
                    const Body& b = bodies[j];
                    const Fixed dx = b.x - a.x;
                    const Fixed dy = b.y - a.y;
                    // Nothing reaches further than a cell is wide: most pairs
                    // in the nine cells stop here.
                    if (dx >= cell || dx <= -cell || dy >= cell || dy <= -cell) continue;
                    const Fixed contact = a.radius + b.radius;
                    if (!motion::closer_than(dx, dy, contact * contact_slack)) continue;
                    if (occupies_destination(a, b, contact)) arrived[i] = 1;
                    if (occupies_destination(b, a, contact)) arrived[j] = 1;
                    if (!motion::closer_than(dx, dy, contact)) continue;
                    // A unit already driving clear of the overlap needs
                    // nothing more from its neighbour.
                    if (a.steering->yielding || b.steering->yielding) continue;
                    const Fixed d = motion::length(dx, dy);
                    // The unit vector from a towards b. Two divisions, and most
                    // overlapping pairs end up not needing it.
                    const auto direction = [&]() {
                        if (d < Fixed::from_ratio(1, 1000)) {
                            // Exactly stacked: split along a direction fixed by the pair's ids.
                            const uint32_t h = (a.id * 2654435761u) ^ (b.id * 40503u + 0x9e3779b9u);
                            const motion::Angle angle = motion::Angle::from_turn_fraction(h % 3600u, 3600u);
                            return std::pair{mow::sim::cos(angle), mow::sim::sin(angle)};
                        }
                        return std::pair{dx / d, dy / d};
                    };
                    if (d < contact * yield_overlap) {
                        // The stopped one gives way to a mover; of two stopped
                        // units, the higher id.
                        int yielder = -1;
                        if (can_yield(a) && can_yield(b)) yielder = a.id > b.id ? 0 : 1;
                        else if (can_yield(a) && b.target) yielder = 0;
                        else if (can_yield(b) && a.target) yielder = 1;
                        else if (can_yield(a) && !b.target) yielder = 0;
                        else if (can_yield(b) && !a.target) yielder = 1;
                        if (yielder >= 0) {
                            const uint32_t who = yielder == 0 ? i : j;
                            const uint32_t from = yielder == 0 ? j : i;
                            const Fixed overlap = contact - d;
                            if (!replaces_request(who, from, overlap)) continue;
                            const auto [nx, ny] = direction();
                            record_request(yielder == 0
                                ? YieldRequest{i, j, -nx, -ny, overlap, b.target != nullptr}
                                : YieldRequest{j, i, nx, ny, overlap, a.target != nullptr});
                            continue;
                        }
                        // Nobody can drive clear. A unit whose search just found
                        // no free spot is forced apart for now; one that is
                        // only waiting out a cooldown is left alone.
                        if (a.steering->yield_retry == 0 && b.steering->yield_retry == 0) continue;
                    } else if (a.steering->yield_retry == 0 && b.steering->yield_retry == 0 &&
                               d >= contact * deep) {
                        continue;
                    }
                    // Hulls are only forced apart for two units that cannot
                    // drive clear of each other and are deeply overlapped.
                    const Fixed share_a = (a.target && !b.target) ? mover_share
                        : (!a.target && b.target) ? Fixed::one() - mover_share : half;
                    const Fixed push = (contact - d) * resolve;
                    const auto [nx, ny] = direction();
                    push_x[i] -= nx * push * share_a;
                    push_y[i] -= ny * push * share_a;
                    push_x[j] += nx * push * (Fixed::one() - share_a);
                    push_y[j] += ny * push * (Fixed::one() - share_a);
                }
            }
        }
    }

    // Stopped units that were overlapped drive to a free spot, lowest unit
    // first, up to yield_max_per_tick of them a tick.
    if (!requested.empty()) {
        std::sort(requested.begin(), requested.end());   // total-order: one request per body
        size_t started = 0;
        for (const uint32_t yielder : requested) {
            if (started >= static_cast<size_t>(t.yield_max_per_tick)) break;
            const YieldRequest& request = request_of[yielder];
            Body& mover = bodies[yielder];
            const Body& other = bodies[request.other];
            if (!can_yield(mover)) continue;
            const motion::Angle facing = mover.steering->heading;
            const Fixed forward_x = mow::sim::sin(facing), forward_y = mow::sim::cos(facing);
            const bool can_reverse = !mover.steering->can_pivot_turn && mover.steering->max_reverse_speed > Fixed::zero();
            const Fixed reverse_cosine = mow::sim::cos(mover.steering->reverse_preference_angle);
            bool found = false;
            Fixed best_cost = Fixed::max(), best_x, best_y;
            const Fixed touch = (mover.radius + other.radius) * contact_slack + t.yield_margin;
            for (int ring = 0; ring < t.yield_rings && !found; ++ring) {
                const Fixed reach = touch + Fixed::from_int(ring) * mover.radius;
                // The directions candidate spots are tried in, rotated from the way
                // the neighbour pushes the unit.
                for (int step = 0; step < t.yield_directions; ++step) {
                    const motion::Angle turn = motion::Angle::from_turn_fraction(
                        static_cast<uint32_t>(step), static_cast<uint32_t>(t.yield_directions));
                    const Fixed turn_cos = mow::sim::cos(turn), turn_sin = mow::sim::sin(turn);
                    const Fixed ux = request.away_x * turn_cos - request.away_y * turn_sin;
                    const Fixed uy = request.away_x * turn_sin + request.away_y * turn_cos;
                    const Fixed x = other.x + ux * reach;
                    const Fixed y = other.y + uy * reach;
                    const Fixed dx = x - mover.x, dy = y - mover.y;
                    const Fixed travel = motion::length(dx, dy);
                    if (travel < half) continue;
                    const Fixed aligned = (dx * forward_x + dy * forward_y) / travel; // 1 ahead, -1 behind
                    Fixed cost = travel + (Fixed::one() - aligned) * t.yield_turn_penalty;
                    if (can_reverse && aligned <= reverse_cosine) cost += t.yield_reverse_penalty;
                    if (cost >= best_cost) continue;
                    if (!walkable(x, y) || !walkable((x + mover.x) / Fixed::from_int(2), (y + mover.y) / Fixed::from_int(2))) continue;
                    if (!clear_of_others(yielder, x, y, mover.radius, contact_slack)) continue;
                    best_cost = cost;
                    best_x = x;
                    best_y = y;
                    found = true;
                }
            }
            if (found) {
                if (assign_move_target(w.moves, mover.id, best_x, best_y, best_x, best_y)) {
                    GroundSteering& gs = *mover.steering;
                    // Home is the spot the unit was sent to when it is standing
                    // on it, so a unit shouldered aside several times does not
                    // drift by its stopping tolerance each time.
                    const bool on_goal = gs.has_settled_goal &&
                        motion::within(gs.settled_goal_x - mover.x, gs.settled_goal_y - mover.y,
                                       t.yield_goal_snap);
                    const Fixed home_x = on_goal ? gs.settled_goal_x : mover.pos->x;
                    const Fixed home_y = on_goal ? gs.settled_goal_y : mover.pos->y;
                    gs.yielding = true;
                    gs.yield_ticks_left = static_cast<uint16_t>(t.yield_max_ticks);
                    // Only worth returning to if what overlapped it was passing
                    // by: a unit that was stopped on top of another has no
                    // spot of its own to go back to.
                    if (!gs.yield_home_valid && request.other_moving) {
                        gs.yield_home_valid = true;
                        gs.yield_home_x = home_x;
                        gs.yield_home_y = home_y;
                        gs.yield_home_wait = static_cast<uint16_t>(t.yield_return_wait_ticks);
                    }
                    mover.target = w.moves.components.get_component<MoveTarget>(mover.id);
                    reserve(best_x, best_y, mover.radius);
                    ++started;
                }
            } else {
                // Nowhere clear to drive (a packed crowd): force this pair of
                // hulls apart now, and for the next few ticks, as a last resort.
                mover.steering->yield_retry = static_cast<uint8_t>(t.yield_retry_ticks);
                const Fixed push = request.overlap * resolve * half;
                push_x[yielder] += request.away_x * push;
                push_y[yielder] += request.away_y * push;
                push_x[request.other] -= request.away_x * push;
                push_y[request.other] -= request.away_y * push;
            }
        }
    }

    const Fixed max_push = t.separation_max_push;
    for (uint32_t i = 0; i < bodies.size(); ++i) {
        const Body& body = bodies[i];
        if (arrived[i] && body.target) complete_move(w.moves, body.id);
        Fixed px = push_x[i], py = push_y[i];
        const Fixed size = motion::length(px, py);
        if (size == Fixed::zero()) continue;
        if (size > max_push) {
            px = px * max_push / size;
            py = py * max_push / size;
        }
        // Never push a unit from open ground into a blocked or water cell;
        // slide along the obstacle when one axis is still open.
        const auto open = [&w](Fixed x, Fixed y) {
            return w.moves.grids.ground.is_walkable(w.moves.grids.ground.to_grid_x(x), w.moves.grids.ground.to_grid_y(y));
        };
        const Fixed x = body.pos->x, y = body.pos->y;
        const Fixed pushed_x = x + px, pushed_y = y + py;
        Fixed nx = pushed_x, ny = pushed_y;
        if (open(x, y) && !open(nx, ny)) {
            if (open(pushed_x, y)) ny = y;
            else if (open(x, pushed_y)) nx = x;
            else continue;
        }
        body.pos->x = nx;
        body.pos->y = ny;
        body.pos->z = w.terrain.height_at(nx, ny);
        w.spatial.update(body.id, nx, ny);
    }
}

}  // namespace rts::movement
