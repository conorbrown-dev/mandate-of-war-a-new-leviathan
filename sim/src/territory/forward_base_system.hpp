#pragma once
// Territory: system "territory". A forward base being assembled gains a tick of work each tick and
// becomes usable when it has them all (forward_base_ready_ticks()). Until then it is there to be
// asked about, and gives nothing an active installation gives.

#include <vector>

#include "ecs/components/territorial_control.hpp"

namespace rts::territory {

void forward_base_system(std::vector<TerritorialControlManager::InstallationData>& installations);

}  // namespace rts::territory
