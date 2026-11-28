#pragma once

#include <cstdint>
#include <vector>

#include "mow/sim/bytes.hpp"

namespace rts {

using EntityId = uint32_t;
constexpr EntityId NULL_ENTITY = 0xFFFFFFFF;
constexpr EntityId INVALID_ENTITY = 0xFFFFFFFF;
// No saved game names an id this high. Tables are indexed by id, so a reader that took any id would
// make one as large as a hand-made file liked. Ids are not reused in a match, and a match creates a
// few thousand things; this is a million, and the table of places for a million is 50 MB.
constexpr EntityId kMostEntityIds = 1u << 20;

class Entity {
public:
    EntityId id;
    
    explicit Entity(EntityId entity_id) : id(entity_id) {}
    Entity() : id(NULL_ENTITY) {}
    
    bool valid() const { return id != NULL_ENTITY; }
    explicit operator bool() const { return valid(); }
    
    bool operator==(const Entity& other) const { return id == other.id; }
    bool operator!=(const Entity& other) const { return id != other.id; }
};

class EntityManager {
public:
    explicit EntityManager(bool recycle_ids = true) : recycle_ids_(recycle_ids) {}
    
    Entity create_entity();
    bool destroy_entity(Entity entity);
    void clear();
    bool is_alive(EntityId entity) const;
    
    // The whole allocator: live ids in their current order (swap-and-pop makes
    // that order part of the state), the free list in reuse order, and the next
    // fresh id. read() returns false on a short or malformed buffer.
    void write(mow::sim::ByteWriter& out) const;
    bool read(mow::sim::ByteReader& in);

    size_t entity_count() const { return entities_.size(); }
    // The next id that will be handed out; with recycling off it only ever grows.
    EntityId next_id() const { return next_id_; }
    const std::vector<EntityId>& get_entities() const { return entities_; }
    
private:
    bool recycle_ids_;
    std::vector<EntityId> entities_;
    std::vector<EntityId> free_list_;
    EntityId next_id_{1};
};

} // namespace rts
