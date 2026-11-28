// Views over the component store, and structural changes put off until a walk is over.
#include <stdexcept>
#include <vector>

#include "ecs/command_buffer.hpp"
#include "ecs/component_manager.hpp"
#include "spatial/spatial_grid.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

using Numbers = BasicComponentStore<ComponentList<int, short>>;

template<typename View>
std::vector<EntityId> walk(const View& view) {
    std::vector<EntityId> seen;
    for (const EntityId id : view) seen.push_back(id);
    return seen;
}
}  // namespace

TEST(view_is_ascending_across_words_pages_and_directories_and_matches_the_list_query) {
    // Ids at the edges of a 64-bit word, a page of 256 and a directory of 65,536, and far apart.
    const std::vector<EntityId> ids = {4000000, 63, 64, 0, 65535, 65536, 255, 256, 127, 128, 70000, 0xFFFFFFFEu, 1};
    Numbers store;
    for (const EntityId id : ids) store.add_component<int>(id, 1);
    for (const EntityId id : ids) if (id % 2 == 0) store.add_component<short>(id, short{1});
    check(walk(store.view<int>()) == store.entities_with<int>(), "one type: the same ids, ascending");
    check(walk(store.view<int>()) ==
              std::vector<EntityId>({0, 1, 63, 64, 127, 128, 255, 256, 65535, 65536, 70000, 4000000, 0xFFFFFFFEu}),
          "and these are they");
    check(walk(store.view<int, short>()) == store.entities_with<int, short>(), "two types: only those with both");
    check(walk(store.view<short, int>()) == walk(store.view<int, short>()), "whichever type is named first");
    store.remove_component<int>(64);
    store.remove_entity(4000000);
    check(walk(store.view<int, short>()) == store.entities_with<int, short>() &&
              walk(store.view<int>()) == store.entities_with<int>(),
          "what is taken away is gone from the view");
    Numbers empty;
    check(walk(empty.view<int>()).empty() && empty.view<int, short>().empty(), "a view of nothing is empty");
}

TEST(view_finds_each_next_entity_when_the_walk_reaches_it) {
    Numbers store;
    for (const EntityId id : {10u, 20u, 30u, 40u}) store.add_component<int>(id, 0);
    std::vector<EntityId> seen;
    for (const EntityId id : store.view<int>()) {
        seen.push_back(id);
        if (id == 10) {
            store.remove_component<int>(10);   // the one in hand
            store.remove_component<int>(20);   // one not reached yet: skipped
            store.add_component<int>(5, 0);    // behind the walk: not visited
            store.add_component<int>(25, 0);   // ahead of it: visited
            store.add_component<int>(700, 0);  // ahead, in a page that did not exist
        }
    }
    check(seen == std::vector<EntityId>({10, 25, 30, 40, 700}),
          "the walk goes on from the id in hand to the next one that has the component now");
}

TEST(view_over_a_supplied_order_keeps_it_and_matches_the_list_query) {
    Numbers store;
    for (const EntityId id : {1u, 2u, 3u, 4u, 5u}) store.add_component<int>(id, 0);
    for (const EntityId id : {5u, 3u, 1u}) store.add_component<short>(id, short{0});
    const std::vector<EntityId> order = {4, 5, 99, 1, 2, 3};
    check(walk(store.view<int, short>(order)) == std::vector<EntityId>({5, 1, 3}), "in the order given");
    check(walk(store.view<int, short>(order)) == store.entities_with<int, short>(order), "as the list query has it");
    const std::vector<EntityId> nobody = {99, 100};
    check(walk(store.view<int>(nobody)).empty(), "none of the list has it");
}

TEST(queued_changes_wait_for_apply_and_happen_in_queue_order) {
    ComponentManager store;
    EntityManager entities{false};
    const EntityId first = entities.create_entity().id;
    const EntityId second = entities.create_entity().id;
    store.add_component(first, Position{fx(1), fx(0), fx(0)});
    store.add_component(second, Position{fx(2), fx(0), fx(0)});

    CommandBuffer changes;
    std::vector<EntityId> made;
    std::size_t walked = 0;
    for (const EntityId id : store.view<Position>()) {
        ++walked;
        if (id == first) {
            changes.remove<Position>(id);
            changes.add(id, Position{fx(7), fx(0), fx(0)});   // after the removal, so it stays
            changes.add(second, Velocity{fx(3), fx(0), fx(0)});
            changes.remove<Velocity>(second);                 // after the addition, so it goes
            changes.create([&made](ComponentManager& to, EntityId id_made) {
                made.push_back(id_made);
                to.add_component(id_made, Position{fx(9), fx(0), fx(0)});
            });
        }
    }
    check(walked == 2, "the walk does not see what it queued");
    check(store.get_component<Position>(first)->x == fx(1) && made.empty() && entities.entity_count() == 2,
          "nothing happens before apply");
    check(changes.size() == 5, "five steps are queued");
    changes.apply(store, entities);
    check(changes.empty(), "apply empties the queue");
    check(store.get_component<Position>(first) && store.get_component<Position>(first)->x == fx(7),
          "removed and then added");
    check(store.get_component<Velocity>(second) == nullptr, "added and then removed");
    check(made.size() == 1 && made[0] == second + 1 && entities.is_alive(made[0]) &&
              store.get_component<Position>(made[0])->x == fx(9),
          "an entity is made when the queue reaches its step, with the allocator's next id");
    check(walk(store.view<Position>()) == std::vector<EntityId>({first, second, made[0]}), "and the view has them");

    changes.destroy(first);
    check(entities.is_alive(first), "an ending waits too");
    changes.apply(store, entities);
    check(!entities.is_alive(first) && store.get_mask(first) == 0 &&
              walk(store.view<Position>()) == std::vector<EntityId>({second, made[0]}),
          "and takes the components and the id");
}
