#include <algorithm>
#include <stdexcept>
#include <vector>

#include "ecs/component_manager.hpp"
#include "spatial/spatial_grid.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

std::vector<EntityId> scrambled_ids() { return {900, 5, 70000, 300, 1, 65536, 255, 256, 4000000, 2}; }
}  // namespace

TEST(entities_with_without_a_list_is_ascending_whatever_the_insertion_order) {
    auto ids = scrambled_ids();
    ComponentManager forward, backward;
    for (const auto id : ids) forward.add_component<Position>(id, Position{fx(static_cast<float>(id)), fx(0.0f), fx(0.0f)});
    for (auto it = ids.rbegin(); it != ids.rend(); ++it) backward.add_component<Position>(*it, Position{fx(static_cast<float>(*it)), fx(0.0f), fx(0.0f)});
    const auto a = forward.entities_with<Position>();
    const auto b = backward.entities_with<Position>();
    check(std::is_sorted(a.begin(), a.end()), "the result is in ascending entity order");
    check(a == b, "two insertion orders give the same iteration order");
    check(a.size() == ids.size(), "every entity is visited exactly once");
}

TEST(iteration_order_survives_removals_and_re_adds) {
    ComponentManager manager;
    for (const auto id : scrambled_ids()) manager.add_component<Position>(id, Position{});
    manager.remove_component<Position>(300);
    manager.remove_entity(70000);
    manager.add_component<Position>(300, Position{});
    manager.add_component<Position>(3, Position{});
    const auto result = manager.entities_with<Position>();
    check(std::is_sorted(result.begin(), result.end()), "still ascending after removals and re-adds");
    check(std::count(result.begin(), result.end(), 70000u) == 0, "a removed entity is gone");
    check(std::count(result.begin(), result.end(), 300u) == 1 && std::count(result.begin(), result.end(), 3u) == 1,
          "re-added and new entities appear once");
}

TEST(entities_with_requires_every_component_and_honours_a_supplied_order) {
    ComponentManager manager;
    for (EntityId id = 1; id <= 6; ++id) manager.add_component<Position>(id, Position{});
    for (EntityId id = 2; id <= 6; id += 2) manager.add_component<Health>(id, Health{rts::to_amount(10.0f), rts::to_amount(10.0f), false});
    const auto both = manager.entities_with<Position, Health>();
    check((both == std::vector<EntityId>{2, 4, 6}), "only entities holding both components are returned");
    const std::vector<EntityId> supplied{6, 4, 2, 99};
    const auto in_given_order = manager.entities_with<Position, Health>(supplied);
    check((in_given_order == std::vector<EntityId>{6, 4, 2}), "a caller-supplied list keeps the caller's order and drops non-members");
}

TEST(components_read_back_and_removal_does_not_leak_into_a_later_add) {
    ComponentManager manager;
    check(manager.get_component<Health>(7) == nullptr, "an absent component reads as null");
    manager.add_component<Health>(7, Health{rts::to_amount(55.0f), rts::to_amount(100.0f), false});
    check(manager.get_component<Health>(7) && to_coord(manager.get_component<Health>(7)->current) == 55.0f, "a stored component reads back");
    manager.remove_component<Health>(7);
    check(manager.get_component<Health>(7) == nullptr, "a removed component reads as null");
    check(manager.get_mask(7) == 0, "its mask bit is cleared");
    manager.add_component<Health>(7, Health{rts::to_amount(1.0f), rts::to_amount(2.0f), true});
    check(to_coord(manager.get_component<Health>(7)->current) == 1.0f && manager.get_component<Health>(7)->is_dead, "a re-add stores the new value");
    manager.add_component<Health>(7, Health{rts::to_amount(9.0f), rts::to_amount(9.0f), false});
    check(to_coord(manager.get_component<Health>(7)->current) == 9.0f, "adding twice overwrites");
}

TEST(component_addresses_stay_valid_while_other_entities_come_and_go) {
    ComponentManager manager;
    manager.add_component<Position>(1, Position{fx(3.0f), fx(4.0f), fx(0.0f)});
    Position* first = manager.get_component<Position>(1);
    for (EntityId id = 2; id < 6000; ++id) manager.add_component<Position>(id, Position{});
    for (EntityId id = 2; id < 6000; id += 2) manager.remove_entity(id);
    check(manager.get_component<Position>(1) == first && first->x == fx(3.0f) && first->y == fx(4.0f),
          "a held pointer survives thousands of unrelated adds and removals");
}

TEST(remove_entity_clears_every_component_and_cleanup_keeps_only_active_entities) {
    ComponentManager manager;
    for (EntityId id = 1; id <= 5; ++id) {
        manager.add_component<Position>(id, Position{});
        manager.add_component<Health>(id, Health{rts::to_amount(1.0f), rts::to_amount(1.0f), false});
    }
    manager.remove_entity(3);
    check(manager.get_component<Position>(3) == nullptr && manager.get_component<Health>(3) == nullptr && manager.get_mask(3) == 0,
          "remove_entity strips all components");
    manager.cleanup_dead_entities({1, 2, 4});
    check((manager.entities_with<Position>() == std::vector<EntityId>{1, 2, 4}), "cleanup drops entities that are not active");
    manager.remove_entity(12345);  // never existed: must be harmless
    manager.cleanup_all();
    check(manager.entities_with<Position>().empty() && manager.get_component<Position>(1) == nullptr, "cleanup_all empties the world");
}

TEST(extreme_entity_ids_are_safe) {
    ComponentManager manager;
    check(manager.get_component<Position>(0xFFFFFFFFu) == nullptr && manager.get_mask(0xFFFFFFFFu) == 0, "reading an unseen huge id allocates nothing and reads empty");
    manager.add_component<Position>(0xFFFFFFFEu, Position{fx(1.0f), fx(2.0f), fx(3.0f)});
    check(manager.get_component<Position>(0xFFFFFFFEu) && manager.get_component<Position>(0xFFFFFFFEu)->y == fx(2.0f), "a very large id works");
    check((manager.entities_with<Position>() == std::vector<EntityId>{0xFFFFFFFEu}), "and iterates");
    manager.add_component<Position>(0, Position{});
    check((manager.entities_with<Position>() == std::vector<EntityId>{0u, 0xFFFFFFFEu}), "id zero sorts first");
}
