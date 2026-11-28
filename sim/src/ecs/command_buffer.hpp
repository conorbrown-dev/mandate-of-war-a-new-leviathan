#pragma once
// Structural changes put off until a walk is over.
//
// A system walking a view that wants to make or end an entity, or to give or take a component,
// queues the change here and applies the queue when its walk is done (or wherever it says it
// does). The changes happen in the order they were queued, and nothing happens before apply().
// The buffer belongs to one run of one system: it is not state, and it must be empty again (or
// gone) before the system returns.

#include <functional>
#include <utility>
#include <vector>

#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"

namespace rts {

template<typename Store>
class BasicCommandBuffer {
public:
    template<typename T>
        requires Store::template is_component<T>
    void add(EntityId entity, T value) {
        steps_.push_back({nullptr, entity, [entity, value = std::move(value)](Store& store, EntityManager*) {
            store.add_component(entity, value);
        }});
    }

    template<typename T>
        requires Store::template is_component<T>
    void remove(EntityId entity) {
        steps_.push_back({[](Store& store, EntityManager*, EntityId id) { store.template remove_component<T>(id); },
                          entity, {}});
    }

    // Takes every component off the entity and frees its id. A unit or structure of the match is
    // not ended this way: units::destroy_unit also takes it out of the orders and the indexes.
    void destroy(EntityId entity) {
        steps_.push_back({[](Store& store, EntityManager* entities, EntityId id) {
            store.remove_entity(id);
            if (entities) entities->destroy_entity(Entity(id));
        }, entity, {}});
    }

    // Makes an entity when the queue reaches this step: its id is the allocator's at that point,
    // so it depends only on what was queued before it. `build` gives it its components.
    void create(std::function<void(Store&, EntityId)> build) {
        steps_.push_back({nullptr, INVALID_ENTITY, [build = std::move(build)](Store& store, EntityManager* entities) {
            if (entities) build(store, entities->create_entity().id);
        }});
    }

    bool empty() const { return steps_.empty(); }
    std::size_t size() const { return steps_.size(); }

    // Carries the queue out, first queued first, and empties it. A queue that makes or ends
    // entities needs the allocator. Nothing may be queued while it is being applied.
    void apply(Store& store, EntityManager& entities) { run(store, &entities); }
    // For a queue of components only.
    void apply(Store& store) { run(store, nullptr); }

private:
    struct Step {
        // A change that needs only an id is a plain function, so queueing it allocates nothing
        // beyond the list; one that carries a value keeps it in `with_value`.
        void (*plain)(Store&, EntityManager*, EntityId);
        EntityId entity;
        std::function<void(Store&, EntityManager*)> with_value;
    };

    void run(Store& store, EntityManager* entities) {
        for (Step& step : steps_) {
            if (step.plain) step.plain(store, entities, step.entity);
            else step.with_value(store, entities);
        }
        steps_.clear();
    }

    std::vector<Step> steps_;
};

using CommandBuffer = BasicCommandBuffer<ComponentManager>;

}  // namespace rts
