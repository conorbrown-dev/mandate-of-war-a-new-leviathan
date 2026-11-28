#pragma once
// Environment: system "port_facilities". A held, standing port has a facility entity with the
// port's hit points and its owner's faction, so enemy weapons see it and shoot it. Neutral and
// ruined ports have none. When the facility is shot to nothing the port becomes rubble.
#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "simulation/ports.hpp"
#include "simulation/terrain.hpp"
#include "spatial/spatial_grid.hpp"
#include "units/unit_removal.hpp"

namespace rts::environment {

struct PortFacilityWorld {
    PortNetwork& ports;
    EntityManager& entities;
    ComponentManager& components;
    SpatialGrid& spatial;
    const Terrain& terrain;
    units::UnitRemovalWorld removal;
};

void port_facility_system(const PortFacilityWorld& w);

}  // namespace rts::environment
