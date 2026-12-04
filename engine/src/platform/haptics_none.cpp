// Platforms without device haptics (desktop, the browser): Game::haptic only counts.
#include "platform/haptics.h"

namespace gamic {
void device_haptic(uint32_t)
{}
} // namespace gamic
