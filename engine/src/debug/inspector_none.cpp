// Shipping builds: no inspector (and no Dear ImGui). The app's calls do nothing.
#include "debug/inspector.h"

namespace gamic {

bool Inspector::init(SDL_Window*, const wgpu::Device&, wgpu::TextureFormat)
{
    return false;
}

void Inspector::shutdown()
{}

bool Inspector::process_event(const SDL_Event&)
{
    return false;
}

bool Inspector::wants_keyboard() const
{
    return false;
}

bool Inspector::wants_mouse() const
{
    return false;
}

void Inspector::build(InspectorContext&)
{}

void Inspector::draw(const wgpu::RenderPassEncoder&)
{}

} // namespace gamic
