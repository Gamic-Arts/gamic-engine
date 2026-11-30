// Device haptics (Game::haptic): 0 light, 1 medium, 2 heavy. iOS: UIImpactFeedbackGenerator; Android: the
// activity's VibrationEffect (GamicActivity.haptic); elsewhere nothing.
#pragma once
#include <cstdint>

namespace gamic {
void device_haptic(uint32_t kind);
}
