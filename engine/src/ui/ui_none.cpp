// Builds without RmlUi (GAMIC_WITH_RMLUI off): no documents. Loading one fails and says how to turn them on;
// everything else does nothing. Immediate-mode UI (gamic/ui.h) and text don't need RmlUi.
#include "ui/ui_system.h"

#include <nlohmann/json.hpp>

namespace gamic {

struct UiSystem::Impl
{};

DragScroll::~DragScroll() = default;
UiTransitions::UiTransitions() : tracks_(nullptr)
{}
UiTransitions::~UiTransitions() = default;
UiSystem::UiSystem() = default;
UiSystem::~UiSystem() = default;

bool UiSystem::init(Renderer*, Assets*, int, int, const std::string&, std::string*)
{
    return true; // nothing to start; ready() stays false
}

uint32_t UiSystem::load(const std::string&, std::string* error)
{
    *error =
        "this build has no UI documents; add set(GAMIC_WITH_RMLUI ON) to the game's CMakeLists.txt before "
        "add_subdirectory(gamic)";
    return 0;
}

bool UiSystem::element_center(const std::string&, Vec2&, std::string* error)
{
    *error = "this build has no UI documents (GAMIC_WITH_RMLUI is off)";
    return false;
}

bool UiSystem::element_rect(const std::string&, float*)
{
    return false;
}

nlohmann::json UiSystem::dump()
{
    return {{"documents", nlohmann::json::object()}};
}

nlohmann::json UiSystem::visible_elements()
{
    return nlohmann::json::array();
}

std::vector<std::string> UiSystem::take_messages()
{
    return {};
}

bool UiSystem::text_focused() const
{
    return false;
}

void UiSystem::shutdown()
{}
void UiSystem::set_i18n(const I18n*)
{}
void UiSystem::reload_documents()
{}
void UiSystem::resize(int, int)
{}
void UiSystem::set_scale(float)
{}
void UiSystem::set_text_scale(float)
{}
void UiSystem::set_safe_area(const float*)
{}
void UiSystem::bind_state(const TypeInfo*, std::vector<uint8_t>*)
{}
void UiSystem::show(uint32_t, bool)
{}
void UiSystem::clear()
{}
void UiSystem::set_back_swipe(float, float, Vec2)
{}
void UiSystem::begin_tick(double, Vec2, bool)
{
    // nothing takes the queued input: drop it
    text_in_.clear();
    keys_in_.clear();
    nav_in_.clear();
}
void UiSystem::end_tick()
{}
void UiSystem::render(double)
{}
void UiSystem::poll_reload()
{}

} // namespace gamic
