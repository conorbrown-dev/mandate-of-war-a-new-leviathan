#pragma once

#include <algorithm>
#include <array>
#include <bit>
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

    // Which slots hold a component, one bit each. Only the component storages keep these.
    static constexpr uint32_t kWords = kPageSize / 64;
    void mark(EntityId id, bool present) {
        if (auto* page = find_page(id)) {
            const uint64_t bit = uint64_t{1} << (id & 63u);
            uint64_t& word = page->present[(id & (kPageSize - 1)) >> 6];
            word = present ? (word | bit) : (word & ~bit);
        }
    }
    // The 64 presence bits of the ids from `id` (a multiple of 64).
    uint64_t word_at(EntityId id) const {
        const auto* page = const_cast<PagedArray*>(this)->find_page(id);
        return page ? page->present[(id & (kPageSize - 1)) >> 6] : 0;
    }
    // The first id from `from` up that lies in an allocated page; kNoId if there is none.
    static constexpr uint64_t kNoId = uint64_t{1} << 32;
    uint64_t next_paged(uint64_t from) const {
        while (from < kNoId) {
            const auto top = static_cast<size_t>(from >> (kPageBits + kDirBits));
            if (top >= dirs_.size()) return kNoId;
            if (!dirs_[top]) {
                from = static_cast<uint64_t>(top + 1) << (kPageBits + kDirBits);
                continue;
            }
            if (!dirs_[top]->pages[(from >> kPageBits) & (kDirPages - 1)]) {
                from = ((from >> kPageBits) + 1) << kPageBits;
                continue;
            }
            return from;
        }
        return kNoId;
    }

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
        std::array<uint64_t, kPageSize / 64> present{};
    };
    struct Dir {
        std::array<std::unique_ptr<Page>, kDirPages> pages;
    };
    std::vector<std::unique_ptr<Dir>> dirs_;

    Page* find_page(EntityId id) {
        const auto top = id >> (kPageBits + kDirBits);
        if (top >= dirs_.size() || !dirs_[top]) return nullptr;
        return dirs_[top]->pages[(id >> kPageBits) & (kDirPages - 1)].get();
    }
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
        storage_for<T>().put(entity, value);
        masks_.ensure(entity) |= mask_of<T>();
    }

    template<typename T>
        requires is_component<T>
    void remove_component(EntityId entity) {
        auto* mask = masks_.find(entity);
        if (!mask || (*mask & mask_of<T>()) == 0) return;
        if (auto* storage = find_storage<T>()) storage->erase(entity);
        *mask &= ~mask_of<T>();
    }

    // Takes away everything the entity has, except what outlives its entity (component_types.hpp).
    void remove_entity(EntityId entity) {
        auto* mask = masks_.find(entity);
        if (!mask || *mask == 0) return;
        const ComponentMask going = *mask & ~outliving_mask(static_cast<List*>(nullptr));
        for (size_t type = 0; type < storages_.size(); ++type) {
            if ((going >> type) & 1u && storages_[type]) storages_[type]->erase(entity);
        }
        *mask &= ~going;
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
        return storage ? storage->find(entity) : nullptr;
    }

    template<typename T>
        requires is_component<T>
    const T* get_component(EntityId entity) const {
        if (!has<T>(entity)) return nullptr;
        const auto* storage = find_storage<T>();
        return storage ? storage->find(entity) : nullptr;
    }

    ComponentMask get_mask(EntityId entity) const {
        const auto* mask = masks_.find(entity);
        return mask ? *mask : 0;
    }

    // The entities that have all of A and Rest, in ascending id order, found as the walk goes: it
    // allocates nothing. Each step looks for the next higher id that has them NOW. So a loop may
    // change component values, and what it adds or takes away counts only for ids it has not
    // reached. A system that must not see its own changes queues them (ecs/command_buffer.hpp).
    template<typename A, typename... Rest>
        requires (is_component<A> && (is_component<Rest> && ...))
    auto view() const { return AscendingView<A, Rest...>{this}; }

    // Those of `order` that have all of A and Rest, in that order, without a list being made.
    // `order` must not change while it is walked: a loop that makes or ends entities takes
    // entities_with() instead. Whether an entity has them is asked when the walk reaches it.
    template<typename A, typename... Rest>
        requires (is_component<A> && (is_component<Rest> && ...))
    auto view(const std::vector<EntityId>& order) const {
        return OrderedView{this, &order, mask_of<A, Rest...>()};
    }
    template<typename A, typename... Rest>
    auto view(const std::vector<EntityId>&& order) const = delete;   // the list must outlive the walk

    // The first entity with id `from` or higher that has all of A and Rest; kNoEntity if none.
    static constexpr uint64_t kNoEntity = detail::PagedArray<ComponentMask>::kNoId;
    template<typename A, typename... Rest>
        requires (is_component<A> && (is_component<Rest> && ...))
    uint64_t first_with(uint64_t from) const {
        const auto* first = find_storage<A>();
        if (!first || (!find_storage<Rest>() || ...)) return kNoEntity;
        while (from < kNoEntity) {
            from = first->values.next_paged(from);
            if (from >= kNoEntity) break;
            const auto base = static_cast<EntityId>(from & ~uint64_t{63});
            uint64_t word = first->values.word_at(base);
            ((word &= find_storage<Rest>()->values.word_at(base)), ...);
            word &= ~uint64_t{0} << (from & 63u);
            if (word != 0) return uint64_t{base} + static_cast<uint64_t>(std::countr_zero(word));
            from = uint64_t{base} + 64;
        }
        return kNoEntity;
    }

    template<typename... Ts>
    struct AscendingView {
        const BasicComponentStore* store;
        struct End {};
        struct Iterator {
            const BasicComponentStore* store;
            uint64_t at;
            EntityId operator*() const { return static_cast<EntityId>(at); }
            Iterator& operator++() {
                at = store->template first_with<Ts...>(at + 1);
                return *this;
            }
            bool operator!=(End) const { return at < kNoEntity; }
        };
        Iterator begin() const { return {store, store->template first_with<Ts...>(0)}; }
        End end() const { return {}; }
        bool empty() const { return begin().at >= kNoEntity; }
    };

    struct OrderedView {
        const BasicComponentStore* store;
        const std::vector<EntityId>* order;
        ComponentMask required;
        struct End {};
        struct Iterator {
            const OrderedView* view;
            std::size_t at;
            EntityId operator*() const { return (*view->order)[at]; }
            Iterator& operator++() {
                ++at;
                skip();
                return *this;
            }
            bool operator!=(End) const { return at < view->order->size(); }
            void skip() {
                while (at < view->order->size() &&
                       (view->store->get_mask((*view->order)[at]) & view->required) != view->required) ++at;
            }
        };
        Iterator begin() const {
            Iterator first{this, 0};
            first.skip();
            return first;
        }
        End end() const { return {}; }
    };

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

    // A page holds 256 slots. A large component (a flight's approach table is 2 KB) is kept in a
    // block of its own instead, so that a page costs 256 pointers and not half a megabyte.
    static constexpr size_t kLargestInPlace = 512;

    template<typename T>
    struct TypedStorage final : StorageBase {
        static constexpr bool boxed = sizeof(T) > kLargestInPlace;
        detail::PagedArray<std::conditional_t<boxed, std::unique_ptr<T>, T>> values;
        void put(EntityId entity, const T& value) {
            auto& slot = values.ensure(entity);
            if constexpr (boxed) {
                if (slot) *slot = value;
                else slot = std::make_unique<T>(value);
            } else {
                slot = value;
            }
            values.mark(entity, true);
        }
        T* find(EntityId entity) {
            auto* slot = values.find(entity);
            if constexpr (boxed) return slot ? slot->get() : nullptr;
            else return slot;
        }
        const T* find(EntityId entity) const { return const_cast<TypedStorage*>(this)->find(entity); }
        void erase(EntityId entity) override {
            if (auto* slot = values.find(entity)) {
                if constexpr (boxed) slot->reset();
                else *slot = T{};
            }
            values.mark(entity, false);
        }
    };

    template<typename... Ts>
    static constexpr ComponentMask outliving_mask(ComponentList<Ts...>*) {
        ComponentMask mask = 0;
        ((mask |= outlives_entity<Ts> ? ComponentMask{1} << List::template index<Ts>() : ComponentMask{0}), ...);
        return mask;
    }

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
