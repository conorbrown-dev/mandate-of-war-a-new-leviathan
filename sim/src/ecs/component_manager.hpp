#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include "ecs/entity.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/intelligence.hpp"

namespace rts {

using ComponentType = uint16_t;
using ComponentMask = uint64_t;

constexpr size_t MAX_COMPONENTS = 64;

inline ComponentType& get_component_type_counter() {
    static ComponentType next = 0;
    return next;
}

template<typename T>
ComponentType component_type() {
    static ComponentType id = [] {
        auto& next = get_component_type_counter();
        if (next >= MAX_COMPONENTS) {
            throw std::runtime_error("Maximum ECS component type count exceeded");
        }
        return next++;
    }();
    return id;
}

template<typename T>
ComponentMask component_mask() {
    return ComponentMask{1} << component_type<T>();
}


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
// PagedArray per type; which components an entity has is one bit each in a
// per-entity mask. Iteration order is ascending entity id wherever the order is
// not supplied by the caller, so it never depends on hashing, the standard
// library, or the order things were added and removed.
class ComponentManager {
public:
    ComponentManager() = default;

    template<typename T>
    void add_component(EntityId entity, const T& value) {
        storage_for<T>().values.ensure(entity) = value;
        masks_.ensure(entity) |= component_mask<T>();
    }

    template<typename T>
    void remove_component(EntityId entity) {
        auto* mask = masks_.find(entity);
        if (!mask || (*mask & component_mask<T>()) == 0) return;
        if (auto* storage = find_storage<T>()) {
            if (auto* slot = storage->values.find(entity)) *slot = T{};
        }
        *mask &= ~component_mask<T>();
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
    T* get_component(EntityId entity) {
        if (!has<T>(entity)) return nullptr;
        auto* storage = find_storage<T>();
        return storage ? storage->values.find(entity) : nullptr;
    }

    template<typename T>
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
    std::vector<EntityId> entities_with(const std::vector<EntityId>& active_entities) const {
        std::vector<EntityId> result;
        result.reserve(active_entities.size());
        const ComponentMask required = (component_mask<Components>() | ...);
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
    std::vector<EntityId> entities_with() const {
        std::vector<EntityId> result;
        const ComponentMask required = (component_mask<Components>() | ...);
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
        return mask && (*mask & component_mask<T>()) != 0;
    }

    template<typename T>
    TypedStorage<T>& storage_for() {
        const ComponentType type = component_type<T>();
        if (type >= storages_.size()) storages_.resize(static_cast<size_t>(type) + 1);
        if (!storages_[type]) storages_[type] = std::make_unique<TypedStorage<T>>();
        return *static_cast<TypedStorage<T>*>(storages_[type].get());
    }

    template<typename T>
    TypedStorage<T>* find_storage() {
        const ComponentType type = component_type<T>();
        return type < storages_.size() ? static_cast<TypedStorage<T>*>(storages_[type].get()) : nullptr;
    }

    template<typename T>
    const TypedStorage<T>* find_storage() const {
        const ComponentType type = component_type<T>();
        return type < storages_.size() ? static_cast<const TypedStorage<T>*>(storages_[type].get()) : nullptr;
    }

    detail::PagedArray<ComponentMask> masks_;
    std::vector<std::unique_ptr<StorageBase>> storages_;  // indexed by ComponentType
};

} // namespace rts
