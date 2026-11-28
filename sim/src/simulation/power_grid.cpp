#include "simulation/number_types.hpp"
#include "simulation/power_grid.hpp"
#include "simulation/motion_math.hpp"

#include <algorithm>
#include <set>

namespace rts {

namespace {
bool valid_faction(int faction) { return faction >= 0 && faction < PowerGrid::kFactions; }
bool valid_owner(int owner) { return owner == -1 || valid_faction(owner); }
}

void PowerGrid::reset() {
    nodes_.clear();
    lines_.clear();
    structure_demand_.fill(Amount::zero());
}

bool PowerGrid::add_node(const PowerNode& node) {
    if (node.id == 0 || nodes_.contains(node.id) || !valid_owner(node.owner) ||
        node.output_mw < Amount::zero() || node.demand_mw < Amount::zero()) return false;
    // A load belongs to the side it serves, for good.
    if (node.kind == PowerNodeKind::LOAD && !valid_faction(node.owner)) return false;
    nodes_[node.id] = node;
    return true;
}

bool PowerGrid::add_line(uint32_t id, uint32_t from, uint32_t to, PowerLineKind kind, int owner,
                         const std::vector<std::array<Fixed, 2>>& via) {
    const auto first = nodes_.find(from);
    const auto last = nodes_.find(to);
    if (id == 0 || lines_.contains(id) || from == to || first == nodes_.end() || last == nodes_.end() ||
        !valid_owner(owner)) return false;
    PowerLine line;
    line.id = id;
    line.from = from;
    line.to = to;
    line.kind = kind;
    line.owner = owner;
    line.path.push_back({first->second.x, first->second.y});
    for (const auto& point : via) line.path.push_back(point);
    line.path.push_back({last->second.x, last->second.y});
    legacy::Single length;
    for (size_t index = 1; index < line.path.size(); ++index) {
        length = length + legacy::Single::from_fixed(motion::length(line.path[index][0] - line.path[index - 1][0],
                                                                    line.path[index][1] - line.path[index - 1][1]));
    }
    line.length = length.to_fixed();
    if (line.length <= Fixed::zero()) return false;
    lines_[id] = std::move(line);
    return true;
}

const PowerNode* PowerGrid::node(uint32_t id) const {
    const auto found = nodes_.find(id);
    return found == nodes_.end() ? nullptr : &found->second;
}

const PowerLine* PowerGrid::line(uint32_t id) const {
    const auto found = lines_.find(id);
    return found == lines_.end() ? nullptr : &found->second;
}

bool PowerGrid::capture_station(uint32_t id, int faction) {
    const auto found = nodes_.find(id);
    if (found == nodes_.end() || found->second.kind != PowerNodeKind::STATION || !valid_faction(faction) ||
        found->second.owner == faction) return false;
    found->second.owner = faction;
    return true;
}

bool PowerGrid::capture_line(uint32_t id, int faction) {
    const auto found = lines_.find(id);
    if (found == lines_.end() || !valid_faction(faction) || !found->second.intact ||
        found->second.owner == faction) return false;
    found->second.owner = faction;
    return true;
}

bool PowerGrid::sever_line(uint32_t id, Fixed x, Fixed y) {
    const auto found = lines_.find(id);
    if (found == lines_.end() || !found->second.intact) return false;
    PowerLine& line = found->second;
    distance_to_line(id, x, y, &line.cut_x, &line.cut_y);
    line.intact = false;
    line.repair_ticks_left = 0;
    line.repair_faction = -1;
    return true;
}

bool PowerGrid::begin_repair(uint32_t id, int faction) {
    const auto found = lines_.find(id);
    if (found == lines_.end() || !valid_faction(faction) || found->second.intact ||
        found->second.repair_ticks_left > 0) return false;
    found->second.repair_ticks_left = repair_ticks(id);
    found->second.repair_faction = faction;
    return true;
}

std::vector<uint32_t> PowerGrid::update() {
    std::vector<uint32_t> repaired;
    for (auto& [id, line] : lines_) {
        if (line.intact || line.repair_ticks_left == 0) continue;
        if (--line.repair_ticks_left > 0) continue;
        line.intact = true;
        // Whoever rebuilt it runs it.
        line.owner = line.repair_faction;
        line.repair_faction = -1;
        repaired.push_back(id);
    }
    return repaired;
}

Amount PowerGrid::repair_cost(uint32_t id) const {
    const PowerLine* found = line(id);
    if (!found) return Amount::zero();
    const PowerLineRules rules = power_line_rules(found->kind);
    const Amount cost = rules.material_base + mow::sim::times(rules.material_per_meter, found->length);
    return Amount::from_int(cost.round_int());
}

legacy::Single PowerGrid::repair_time(const PowerLine& line) const {
    const PowerLineRules rules = power_line_rules(line.kind);
    return legacy::Single::from_int(rules.repair_base_seconds) +
           legacy::Single::from_ratio(1, rules.repair_meters_per_second) * legacy::Single::from_fixed(line.length);
}

uint32_t PowerGrid::repair_ticks(uint32_t id) const {
    const PowerLine* found = line(id);
    return found ? (repair_time(*found) * legacy::Single::from_int(1000)).ticks_covering_ms() : 0;
}

Fixed PowerGrid::repair_seconds(uint32_t id) const {
    const PowerLine* found = line(id);
    return found ? repair_time(*found).to_fixed() : Fixed::zero();
}

void PowerGrid::add_structure_demand(int faction, Amount demand_mw) {
    if (valid_faction(faction) && demand_mw > Amount::zero()) {
        structure_demand_[static_cast<size_t>(faction)] += demand_mw;
    }
}

std::vector<uint32_t> PowerGrid::stations_reached_from(uint32_t load_id, int faction) const {
    std::vector<uint32_t> stations;
    std::set<uint32_t> visited{load_id};
    std::vector<uint32_t> frontier{load_id};
    while (!frontier.empty()) {
        const uint32_t current = frontier.back();
        frontier.pop_back();
        for (const auto& [id, line] : lines_) {
            (void)id;
            if (!line.intact || (line.owner != -1 && line.owner != faction)) continue;
            if (line.from != current && line.to != current) continue;
            const uint32_t next = line.from == current ? line.to : line.from;
            if (!visited.insert(next).second) continue;
            const PowerNode& reached = nodes_.at(next);
            if (reached.kind == PowerNodeKind::STATION) {
                // Power does not pass through a station the other side holds.
                if (reached.owner != -1 && reached.owner != faction) continue;
                stations.push_back(next);
            }
            frontier.push_back(next);
        }
    }
    return stations;
}

PowerSupply PowerGrid::supply(int faction) const {
    PowerSupply supply;
    if (!valid_faction(faction)) return supply;
    supply.demand_mw = structure_demand_[static_cast<size_t>(faction)];
    std::set<uint32_t> stations;
    for (const auto& [id, node] : nodes_) {
        if (node.kind != PowerNodeKind::LOAD || node.owner != faction) continue;
        supply.demand_mw += node.demand_mw;
        for (const uint32_t station : stations_reached_from(id, faction)) stations.insert(station);
    }
    for (const uint32_t station : stations) supply.generation_mw += nodes_.at(station).output_mw;
    return supply;
}

bool PowerGrid::load_powered(uint32_t load_id) const {
    const PowerNode* load = node(load_id);
    return load && load->kind == PowerNodeKind::LOAD && !stations_reached_from(load_id, load->owner).empty();
}

std::optional<Fixed> PowerGrid::distance_to_line(uint32_t id, Fixed x, Fixed y, Fixed* nearest_x, Fixed* nearest_y) const {
    const PowerLine* found = line(id);
    if (!found) return std::nullopt;
    std::optional<Fixed> best;
    Fixed best_dx, best_dy;
    for (size_t index = 1; index < found->path.size(); ++index) {
        const auto& a = found->path[index - 1];
        const auto& b = found->path[index];
        const motion::PlanarPoint nearest = motion::nearest_on_segment(x, y, a[0], a[1], b[0], b[1]);
        const Fixed dx = x - nearest.x, dy = y - nearest.y;
        if (best && !motion::squared_less(dx, dy, best_dx, best_dy)) continue;   // the first of two as near
        best = motion::length(dx, dy);
        best_dx = dx;
        best_dy = dy;
        if (nearest_x) *nearest_x = nearest.x;
        if (nearest_y) *nearest_y = nearest.y;
    }
    return best;
}

std::vector<std::array<Fixed, 2>> PowerGrid::sample_line(uint32_t id, Fixed spacing) const {
    std::vector<std::array<Fixed, 2>> points;
    const PowerLine* found = line(id);
    if (!found || spacing <= Fixed::zero()) return points;
    points.push_back(found->path.front());
    for (size_t index = 1; index < found->path.size(); ++index) {
        const auto& a = found->path[index - 1];
        const auto& b = found->path[index];
        const Fixed span = motion::length(b[0] - a[0], b[1] - a[1]);
        // The fewest equal steps no longer than the spacing, and at least one.
        const std::int64_t steps = std::max<std::int64_t>(1, (span.raw() + spacing.raw() - 1) / spacing.raw());
        for (std::int64_t step = 1; step <= steps; ++step) {
            points.push_back({motion::along(a[0], b[0], step, steps), motion::along(a[1], b[1], step, steps)});
        }
    }
    return points;
}

} // namespace rts
