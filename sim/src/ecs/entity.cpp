#include <algorithm>
#include <vector>

#include "ecs/entity.hpp"

namespace rts {

Entity EntityManager::create_entity() {
    EntityId id;
    if (!free_list_.empty()) {
        id = free_list_.back();
        free_list_.pop_back();
    } else {
        id = next_id_++;
    }
    entities_.push_back(id);
    return Entity{id};
}

bool EntityManager::destroy_entity(Entity entity) {
    if (!entity.valid()) return false;
    
    auto it = std::find(entities_.begin(), entities_.end(), entity.id);
    if (it != entities_.end()) {
        std::swap(*it, entities_.back());
        entities_.pop_back();
        if (recycle_ids_) free_list_.push_back(entity.id);
        return true;
    }
    return false;
}

bool EntityManager::is_alive(EntityId entity) const {
    return std::find(entities_.begin(), entities_.end(), entity) != entities_.end();
}

void EntityManager::clear() {
    entities_.clear();
    free_list_.clear();
    next_id_ = 1;
}


void EntityManager::write(mow::sim::ByteWriter& out) const {
    out.boolean(recycle_ids_);
    out.u32(next_id_);
    out.u32(static_cast<uint32_t>(entities_.size()));
    for (const EntityId id : entities_) out.u32(id);
    out.u32(static_cast<uint32_t>(free_list_.size()));
    for (const EntityId id : free_list_) out.u32(id);
}

bool EntityManager::read(mow::sim::ByteReader& in) {
    const bool recycle = in.boolean();
    const EntityId next = in.u32();
    std::vector<EntityId> entities, free_list;
    const uint32_t live = in.u32();
    if (!in.ok() || static_cast<uint64_t>(live) * 4 > in.remaining()) return false;
    for (uint32_t i = 0; i < live; ++i) entities.push_back(in.u32());
    const uint32_t freed = in.u32();
    if (!in.ok() || static_cast<uint64_t>(freed) * 4 > in.remaining()) return false;
    for (uint32_t i = 0; i < freed; ++i) free_list.push_back(in.u32());
    if (!in.ok()) return false;
    // Every id the allocator holds was handed out by it, and is either alive once or free once.
    if (next > kMostEntityIds) return false;
    std::vector<EntityId> held = entities;
    held.insert(held.end(), free_list.begin(), free_list.end());
    std::sort(held.begin(), held.end());   // total-order: plain ids, equal ones cannot be told apart
    if (std::adjacent_find(held.begin(), held.end()) != held.end() || (!held.empty() && held.back() >= next)) return false;
    recycle_ids_ = recycle;
    next_id_ = next;
    entities_ = std::move(entities);
    free_list_ = std::move(free_list);
    return true;
}

} // namespace rts
