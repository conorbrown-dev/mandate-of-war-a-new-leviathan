#pragma once
// Transport: system "deliveries". Forces on their way come closer, and those that have arrived
// are put on the ground or the water, in the order they were ordered.
#include "transport/carrier_launch.hpp"
#include "transport/transport_rules.hpp"
#include "units/unit_removal.hpp"

namespace rts::transport {

struct DeliverySystemWorld {
    TransportState& transport;
    LaunchWorld launch;
    units::UnitRemovalWorld removal;
    TransportView view;
    uint32_t tick;
};

void delivery_system(const DeliverySystemWorld& w);

}  // namespace rts::transport
