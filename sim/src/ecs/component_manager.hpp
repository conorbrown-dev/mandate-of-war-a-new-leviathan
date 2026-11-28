#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <type_traits>
#include <vector>

#include "ecs/component_types.hpp"
#include "ecs/entity.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/intelligence.hpp"

namespace rts {

namespace detail {

// A sparse array indexed by entity id, with a defined order.
//
// Two levels: a directory per 65,536 ids holding a page per 256 ids, both
// allocated the first time they are written. Reads are O(1) and never allocate,
// addresses stay valid until clear(), and for_each() visits ids in ASCENDING
// order, a function of which ids are present and nothing else (no hashing, no
// insertion history). Unwritten slots read as V{} (zero).
template<typename V>
class PagedArray {
public:
    static constexpr uint32_t kPageBits = 8;
    static constexpr uint32_t kPageSize = 1u << kPageBits;
    static constexpr uint32_t kDirBits = 8;
    static constexpr uint32_t kDirPages = 1u << kDirBits;

    V* find(EntityId id) {
        const auto top = id >> (kPageBits + kDirBits);
        if (top >= dirs_.size() || !dirs_[top]) return nullptr;
        auto& page = dirs_[top]->pages[(id >> kPageBits) & (kDirPages - 1)];
        return page ? &page->values[id & (kPageSize - 1)] : nullptr;
    }
    const V* find(EntityId id) const { return const_cast<PagedArray*>(this)->find(id); }

    V& ensure(EntityId id) {
        const auto top = id >> (kPageBits + kDirBits);
        if (top >= dirs_.size()) dirs_.resize(static_cast<size_t>(top) + 1);
        if (!dirs_[top]) dirs_[top] = std::make_unique<Dir>();
        auto& page = dirs_[top]->pages[(id >> kPageBits) & (kDirPages - 1)];
        if (!page) page = std::make_unique<Page>();
        return page->values[id & (kPageSize - 1)];
    }

    void clear() { dirs_.clear(); }

    // Calls f(id, value) for every slot of every allocated page, ascending by id.
    // Callers skip slots they consider empty (a zero mask, for instance).
    template<typename F>
    void for_each(F&& f) const {
        for (size_t top = 0; top < dirs_.size(); ++top) {
            if (!dirs_[top]) continue;
            for (uint32_t page_index = 0; page_index < kDirPages; ++page_index) {
                const auto& page = dirs_[top]->pages[page_index];
                if (!page) continue;
                const EntityId base = static_cast<EntityId>((top << (kPageBits + kDirBits)) | (page_index << kPageBits));
                for (uint32_t slot = 0; slot < kPageSize; ++slot) f(static_cast<EntityId>(base + slot), page->values[slot]);
            }
        }
    }

private:
    struct Page {
        std::array<V, kPageSize> values{};
    };
    struct Dir {
        std::array<std::unique_ptr<Page>, kDirPages> pages;
    };
    std::vector<std::unique_ptr<Dir>> dirs_;
};

}  // namespace detail

// Component storage. An entity is an id; a component is a plain struct kept in a
// PagedArray per type of the list given (ecs/component_types.hpp); which components an entity has is one bit each in a
// per-entity mask. Iteration order is ascending entity id wherever the order is
// not supplied by the caller, so it never depends on hashing, the standard
// library, or the order things were added and removed.
template<typename List>
class BasicComponentStore {
public:
    BasicComponentStore() = default;

    template<typename T>
    static constexpr bool is_component = List::template contains<T>;

    // A type's number: its place in the list.
    template<typename T>
        requires is_component<T>
    static constexpr ComponentType type_of() { return List::template index<T>(); }

    template<typename... Ts>
        requires (is_component<Ts> && ...)
    static constexpr ComponentMask mask_of() { return ((ComponentMask{1} << type_of<Ts>()) | ...); }

    template<typename T>
        requires is_component<T>
    void add_component(EntityId entity, const T& value) {
        storage_for<T>().values.ensure(entity) = value;
        masks_.ensure(entity) |= mask_of<T>();
    }

    template<typename T>
        requires is_component<T>
    void remove_component(EntityId entity) {
        auto* mask = masks_.find(entity);
        if (!mask || (*mask & mask_of<T>()) == 0) return;
        if (auto* storage = find_storage<T>()) {
            if (auto* slot = storage->values.find(entity)) *slot = T{};
        }
        *mask &= ~mask_of<T>();
    }

    void remove_entity(EntityId entity) {
        auto* mask = masks_.find(entity);
        if (!mask || *mask == 0) return;
        for (size_t type = 0; type < storages_.size(); ++type) {
            if ((*mask >> type) & 1u && storages_[type]) storages_[type]->erase(entity);
        }
        *mask = 0;
    }

    void cleanup_dead_entities(const std::vector<EntityId>& active_entities) {
        std::vector<EntityId> active(active_entities);
        std::sort(active.begin(), active.end());  // total-order: ids are unique values
        std::vector<EntityId> to_remove;
        masks_.for_each([&](EntityId id, ComponentMask mask) {
            if (mask != 0 && !std::binary_search(active.begin(), active.end(), id)) to_remove.push_back(id);
        });
        for (const auto entity : to_remove) remove_entity(entity);
    }

    void cleanup_all() {
        masks_.clear();
        storages_.clear();
    }

    template<typename T>
        requires is_component<T>
    T* get_component(EntityId entity) {
        if (!has<T>(entity)) return nullptr;
        auto* storage = find_storage<T>();
        return storage ? storage->values.find(entity) : nullptr;
    }

    template<typename T>
        requires is_component<T>
    const T* get_component(EntityId entity) const {
        if (!has<T>(entity)) return nullptr;
        const auto* storage = find_storage<T>();
        return storage ? storage->values.find(entity) : nullptr;
    }

    ComponentMask get_mask(EntityId entity) const {
        const auto* mask = masks_.find(entity);
        return mask ? *mask : 0;
    }

    // In the order of `active_entities`, which the caller owns.
    template<typename... Components>
        requires (is_component<Components> && ...)
    std::vector<EntityId> entities_with(const std::vector<EntityId>& active_entities) const {
        std::vector<EntityId> result;
        result.reserve(active_entities.size());
        const ComponentMask required = mask_of<Components...>();
        for (auto entity : active_entities) {
            if ((get_mask(entity) & required) == required) result.push_back(entity);
        }
        return result;
    }

    // Every entity that has any component at all, in ascending id order.
    std::vector<EntityId> all_entities() const {
        std::vector<EntityId> result;
        masks_.for_each([&](EntityId id, ComponentMask mask) { if (mask != 0) result.push_back(id); });
        return result;
    }

    // Every entity that has all the components, in ascending id order.
    template<typename... Components>
        requires (is_component<Components> && ...)
    std::vector<EntityId> entities_with() const {
        std::vector<EntityId> result;
        const ComponentMask required = mask_of<Components...>();
        masks_.for_each([&](EntityId id, ComponentMask mask) {
            if (mask != 0 && (mask & required) == required) result.push_back(id);
        });
        return result;
    }

private:
    struct StorageBase {
        virtual ~StorageBase() = default;
        virtual void erase(EntityId entity) = 0;
    };

    template<typename T>
    struct TypedStorage final : StorageBase {
        detail::PagedArray<T> values;
        void erase(EntityId entity) override {
            if (auto* slot = values.find(entity)) *slot = T{};
        }
    };

    template<typename T>
    bool has(EntityId entity) const {
        const auto* mask = masks_.find(entity);
        return mask && (*mask & mask_of<T>()) != 0;
    }

    template<typename T>
    TypedStorage<T>& storage_for() {
        constexpr ComponentType type = type_of<T>();
        if (type >= storages_.size()) storages_.resize(static_cast<size_t>(type) + 1);
        if (!storages_[type]) storages_[type] = std::make_unique<TypedStorage<T>>();
        return *static_cast<TypedStorage<T>*>(storages_[type].get());
    }

    template<typename T>
    TypedStorage<T>* find_storage() {
        constexpr ComponentType type = type_of<T>();
        return type < storages_.size() ? static_cast<TypedStorage<T>*>(storages_[type].get()) : nullptr;
    }

    template<typename T>
    const TypedStorage<T>* find_storage() const {
        constexpr ComponentType type = type_of<T>();
        return type < storages_.size() ? static_cast<const TypedStorage<T>*>(storages_[type].get()) : nullptr;
    }

    detail::PagedArray<ComponentMask> masks_;
    std::vector<std::unique_ptr<StorageBase>> storages_;  // indexed by ComponentType
};

// The match's components: the store over the game's list.
class ComponentManager final : public BasicComponentStore<GameComponents> {};

// The number and the mask bit of one of the game's components.
template<typename T>
    requires GameComponents::contains<T>
constexpr ComponentType component_type() { return GameComponents::index<T>(); }

template<typename T>
    requires GameComponents::contains<T>
constexpr ComponentMask component_mask() { return ComponentMask{1} << component_type<T>(); }

} // namespace rts
