#include "simulation/presentation_events.hpp"

#include "ecs/components/faction.hpp"

namespace rts::presentation {

void record_combat_event(const CombatEventWorld& w, CombatEventKind kind, EntityId entity, Fixed vx, Fixed vy) {
    const auto* position = w.view.components.get_component<Position>(entity);
    const auto* owner = w.view.components.get_component<Faction>(entity);
    const auto* data = w.view.components.get_component<UnitData>(entity);
    if (!position || !owner) return;
    uint8_t audience = 0;
    std::array<uint64_t, 3> sequences{};
    for (size_t index = 0; index < kSideCount; ++index) {
        const auto viewer = static_cast<FactionId>(index);
        // The owner always receives its own event. Avoid a visibility lookup
        // for that side, especially in unconfigured benchmark matches where
        // the fallback sight test scans live sensors.
        if (owner->faction_id == viewer ||
            (w.view.sight.active ? fog::is_watched(w.view, viewer, entity, position->x, position->y)
                            : fog::is_position_visible_to(w.view, viewer, position->x, position->y))) {
            audience |= uint8_t(1u << index);
            sequences[index] = ++w.events.combat_viewer_sequences[index];
        }
    }
    if (w.events.combat.size() == kMaxCombatEvents) w.events.combat.pop_front();
    w.events.combat.push_back({++w.events.combat_sequence, w.tick, kind, entity,
        data ? data->unit_type : -1, static_cast<int>(owner->faction_id),
        position->x, position->y, vx, vy, fog::is_airborne(w.view.components, entity), audience, sequences});
}

std::vector<CombatPresentationEvent> combat_events_after(const PresentationEvents& events, uint64_t cursor,
                                                         FactionId viewer) {
    std::vector<CombatPresentationEvent> result;
    const auto faction = static_cast<unsigned>(viewer);
    if (faction >= kSideCount) return result;
    for (const auto& event : events.combat) {
        if (event.viewer_sequences[faction] > cursor && (event.audience & (1u << faction))) {
            auto visible = event;
            visible.sequence = event.viewer_sequences[faction];
            result.push_back(visible);
        }
    }
    return result;
}

void record_radio_event(const RadioEventWorld& w, RadioEventKind kind, FactionId listener, Fixed x, Fixed y,
                        int count, EntityId subject) {
    const auto index = static_cast<size_t>(listener);
    if (index >= kSideCount) return;
    RadioEvent event{++w.events.radio_sequences[index], w.tick, kind, listener, x, y};
    for (const EntityId post : {w.match.player_post, w.match.enemy_post}) {
        const auto* owner = w.components.get_component<Faction>(post);
        const auto* position = w.components.get_component<Position>(post);
        if (!owner || !position || owner->faction_id != listener) continue;
        event.has_reference = true;
        event.reference_x = position->x;
        event.reference_y = position->y;
    }
    event.count = count;
    event.subject = subject;
    auto& events = w.events.radio[index];
    if (events.size() == kMaxRadioEvents) events.pop_front();
    events.push_back(event);
}

std::vector<RadioEvent> radio_events_after(const PresentationEvents& events, uint64_t cursor, FactionId listener) {
    std::vector<RadioEvent> result;
    const auto index = static_cast<size_t>(listener);
    if (index >= kSideCount) return result;
    for (const auto& event : events.radio[index]) {
        if (event.sequence > cursor) result.push_back(event);
    }
    return result;
}

}  // namespace rts::presentation
