// Device haptics (Game::haptic): 0 light, 1 medium, 2 heavy. iOS: UIImpactFeedbackGenerator; Android: the
// activity's VibrationEffect (GamicActivity.haptic); elsewhere nothing.
#pragma once
#include <cstdint>

namespace gamic {
// Plays a haptic of strength kind (0 light, 1 medium, 2 heavy; higher counts as heavy) where the device has
// them; does nothing elsewhere.
void device_haptic(uint32_t kind);
} // namespace gamic
