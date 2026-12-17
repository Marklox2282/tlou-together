#pragma once
// The loaded levels' spawners. For now only used to name the player's own look.
#include <string>

namespace world {

// The player's look ("t1x-joel-costume-02-no-backpack"): the player's art group matched against the
// spawners' arts; unknown -> the art of the nearest player start. Script context; walks every spawner,
// so call it only when the art group changed.
std::string PlayerLook(const float around[3]);

}  // namespace world
