#include "economy/resource_sites.hpp"

#include "data/balance_rules.hpp"
#include "simulation/fuel_supply.hpp"
#include "simulation/motion_math.hpp"

namespace rts::economy {

void add_resource_node(ProductionState& state, EntityId node_id, const ResourceNode& node) {
    state.resource_nodes[node_id] = node;
}

bool find_or_create_extractor(ProductionState& state, Fixed x, Fixed y, EntityId& extractor_id, EntityId& node_id) {
    for (const auto& [eid, ext] : state.extractors) {
        if (motion::within(ext.x - x, ext.y - y, balance_rules().economy.extractor_tolerance)) {
            extractor_id = eid;
            node_id = ext.resource_node_id;
            return true;
        }
    }

    // Create new extractor
    if (state.resource_nodes.empty()) {
        return false;
    }

    // Find nearest node; of two equally near, the lower id.
    Fixed best_dx, best_dy;
    EntityId nearest_node = INVALID_ENTITY;
    for (const auto& [nid, node] : state.resource_nodes) {
        const Fixed dx = node.x - x, dy = node.y - y;
        if (nearest_node == INVALID_ENTITY || motion::squared_less(dx, dy, best_dx, best_dy)) {
            best_dx = dx;
            best_dy = dy;
            nearest_node = nid;
        }
    }
    // A harvest order must target a real field site; do not let a click
    // anywhere on the map silently bind to the nearest resource node.
    if (nearest_node == INVALID_ENTITY || !motion::within(best_dx, best_dy, balance_rules().economy.site_claim_radius)) return false;

    const auto new_id = state.next_extractor_id++;
    const auto& node = state.resource_nodes.at(nearest_node);
    state.extractors[new_id] = {node.x, node.y, nearest_node, balance_rules().economy.extraction_per_tick, 0u, true,
                                 INVALID_ENTITY};
    extractor_id = new_id;
    node_id = nearest_node;
    return true;
}

EntityId fuel_depot_at(const ProductionState& state, Fixed x, Fixed y) {
    // The nearest depot within the claim radius; of two equally near, the lower id.
    EntityId nearest = INVALID_ENTITY;
    Fixed best_dx, best_dy;
    for (const auto& [node_id, node] : state.resource_nodes) {
        if (node.type != ResourceNode::Type::ENERGY) continue;
        const Fixed dx = node.x - x, dy = node.y - y;
        if (!motion::within(dx, dy, balance_rules().economy.site_claim_radius)) continue;
        if (nearest == INVALID_ENTITY || motion::squared_less(dx, dy, best_dx, best_dy)) {
            best_dx = dx;
            best_dy = dy;
            nearest = node_id;
        }
    }
    return nearest;
}

EntityId fuel_depot_holder(const ProductionState& state, EntityId depot_id) {
    for (const auto& [id, extractor] : state.extractors) {
        if (extractor.resource_node_id == depot_id) return extractor.storage_id;
    }
    return INVALID_ENTITY;
}

void connect_depot(ProductionState& state, EntityId depot_id, EntityId storage_id, bool drawing) {
    const auto depot = state.resource_nodes.find(depot_id);
    if (depot == state.resource_nodes.end()) return;
    for (auto& [id, extractor] : state.extractors) {
        if (extractor.resource_node_id != depot_id) continue;
        extractor.storage_id = storage_id;
        extractor.active = drawing;
        return;
    }
    const auto new_id = state.next_extractor_id++;
    state.extractors[new_id] = {depot->second.x, depot->second.y, depot_id, balance_rules().fuel.depot_draw_per_tick, 0u, drawing, storage_id};
}

EntityId resource_site_at(const ProductionState& state, Fixed x, Fixed y) {
    // The nearest site within the claim radius; of two equally near, the higher id.
    EntityId nearest_node = INVALID_ENTITY;
    Fixed best_dx, best_dy;
    for (const auto& [node_id, node] : state.resource_nodes) {
        const Fixed dx = node.x - x, dy = node.y - y;
        if (!motion::within(dx, dy, balance_rules().economy.site_claim_radius)) continue;
        if (nearest_node == INVALID_ENTITY || !motion::squared_less(best_dx, best_dy, dx, dy)) {
            best_dx = dx;
            best_dy = dy;
            nearest_node = node_id;
        }
    }
    return nearest_node;
}

bool remove_resource_site(ProductionState& state, Fixed x, Fixed y) {
    const EntityId nearest_node = resource_site_at(state, x, y);
    if (nearest_node == INVALID_ENTITY) return false;
    for (auto it = state.extractors.begin(); it != state.extractors.end();) {
        if (it->second.resource_node_id == nearest_node) it = state.extractors.erase(it);
        else ++it;
    }
    state.resource_nodes.erase(nearest_node);
    return true;
}

}  // namespace rts::economy
