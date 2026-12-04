// iOS haptics: a prepared impact generator per strength (UIKit, main thread: the SDL main loop runs there).
#include "platform/haptics.h"
#import <UIKit/UIKit.h>

namespace gamic {

void device_haptic(uint32_t kind)
{
    static UIImpactFeedbackGenerator* gens[3];
    if (kind > 2)
    {
        kind = 2;
    }
    if (!gens[kind])
    {
        const UIImpactFeedbackStyle styles[3] = {UIImpactFeedbackStyleLight, UIImpactFeedbackStyleMedium,
                                                 UIImpactFeedbackStyleHeavy};
        gens[kind] = [[UIImpactFeedbackGenerator alloc] initWithStyle:styles[kind]];
        [gens[kind] prepare];
    }
    [gens[kind] impactOccurred];
}

} // namespace gamic
