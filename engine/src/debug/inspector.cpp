// The ImGui inspector window (see inspector.h).
#include "debug/inspector.h"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_wgpu.h>

#include <SDL3/SDL.h>

#include <cstring>

namespace gamic {

namespace {
// A drop-down of an enum field's value names. Returns true when the value changed.
bool edit_enum(const char* label, const FieldInfo& field, uint32_t* index)
{
    bool changed = false;
    const char* current = *index < field.enum_names.size() ? field.enum_names[*index].c_str() : "?";
    if (ImGui::BeginCombo(label, current))
    {
        for (uint32_t i = 0; i < field.enum_names.size(); ++i)
        {
            if (ImGui::Selectable(field.enum_names[i].c_str(), i == *index))
            {
                *index = i;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}
} // namespace

bool Inspector::init(SDL_Window* window, const wgpu::Device& device, wgpu::TextureFormat swapchain_format)
{
    if (!window || !device)
    {
        return false;
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGui_ImplSDL3_InitForOther(window);
    ImGui_ImplWGPU_InitInfo info;
    info.Device = device.Get();
    info.RenderTargetFormat = static_cast<WGPUTextureFormat>(swapchain_format);
    ImGui_ImplWGPU_Init(&info);
    ready_ = true;
    return true;
}

void Inspector::shutdown()
{
    if (!ready_)
    {
        return;
    }
    ImGui_ImplWGPU_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    ready_ = false;
}

bool Inspector::process_event(const SDL_Event& event)
{
    if (!ready_)
    {
        return false;
    }
    ImGui_ImplSDL3_ProcessEvent(&event);
    const ImGuiIO& io = ImGui::GetIO();
    bool keyboard = event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP ||
                    event.type == SDL_EVENT_TEXT_INPUT;
    bool mouse = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP ||
                 event.type == SDL_EVENT_MOUSE_WHEEL || event.type == SDL_EVENT_MOUSE_MOTION;
    return visible_ && ((keyboard && io.WantCaptureKeyboard) || (mouse && io.WantCaptureMouse));
}

bool Inspector::wants_mouse() const
{
    return ready_ && visible_ && ImGui::GetIO().WantCaptureMouse;
}

bool Inspector::wants_keyboard() const
{
    return ready_ && visible_ && ImGui::GetIO().WantCaptureKeyboard;
}

bool Inspector::edit_field(const FieldInfo& field, uint8_t* base, Serializer& serializer)
{
    uint8_t* value = base + field.offset;
    const char* label = field.name.c_str();
    ImGui::PushID(label);
    bool changed = false;
    if (field.count > 1 && field.type != GAMIC_FIELD_BYTES)
    {
        // arrays (char[M][N] too) are listed, not edited
        ImGui::TextDisabled("%s: %s[%u]", label, field_type_name(field.type), field.count);
        ImGui::PopID();
        return false;
    }
    switch (field.type)
    {
    case GAMIC_FIELD_F32:
        changed = ImGui::DragFloat(label, reinterpret_cast<float*>(value), 0.05f);
        break;
    case GAMIC_FIELD_I32:
        changed = ImGui::DragInt(label, reinterpret_cast<int*>(value));
        break;
    case GAMIC_FIELD_U32:
        if (!field.enum_names.empty())
        {
            changed = edit_enum(label, field, reinterpret_cast<uint32_t*>(value));
        }
        else
        {
            changed = ImGui::DragScalar(label, ImGuiDataType_U32, value);
        }
        break;
    case GAMIC_FIELD_U64:
        changed = ImGui::DragScalar(label, ImGuiDataType_U64, value);
        break;
    case GAMIC_FIELD_BOOL:
        changed = ImGui::Checkbox(label, reinterpret_cast<bool*>(value));
        break;
    case GAMIC_FIELD_VEC2:
        changed = ImGui::DragFloat2(label, reinterpret_cast<float*>(value), 0.05f);
        break;
    case GAMIC_FIELD_VEC3:
        changed = ImGui::DragFloat3(label, reinterpret_cast<float*>(value), 0.05f);
        break;
    case GAMIC_FIELD_QUAT:
        changed = ImGui::DragFloat4(label, reinterpret_cast<float*>(value), 0.01f);
        break;
    case GAMIC_FIELD_COLOR:
        changed = ImGui::ColorEdit4(label, reinterpret_cast<float*>(value));
        break;
    case GAMIC_FIELD_STRING:
        changed = ImGui::InputText(label, reinterpret_cast<char*>(value), field.size);
        break;
    default:
    {
        std::string text = serializer.field_to_json(field, base).dump();
        ImGui::LabelText(label, "%s", text.c_str());
    }
    }
    ImGui::PopID();
    return changed;
}

void Inspector::build(InspectorContext& context)
{
    frame_built_ = false;
    if (!ready_ || !visible_)
    {
        return;
    }
    ImGui_ImplWGPU_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    frame_built_ = true;

    ImGui::SetNextWindowPos(ImVec2(10, 10), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(380, 600), ImGuiCond_FirstUseEver);
    ImGui::Begin("Inspector (F1)");
    build_controls(context);
    if (context.state_type && context.state &&
        ImGui::CollapsingHeader("Game state", ImGuiTreeNodeFlags_DefaultOpen))
    {
        for (const FieldInfo& field : context.state_type->fields)
        {
            edit_field(field, static_cast<uint8_t*>(context.state), *context.serializer);
        }
    }
    build_entity_list(context);
    if (context.world->alive(selected_) &&
        ImGui::CollapsingHeader("Selected", ImGuiTreeNodeFlags_DefaultOpen))
    {
        build_selected(context);
    }
    ImGui::End();
    ImGui::Render();
}

void Inspector::build_controls(InspectorContext& context)
{
    ImGui::Text("tick %llu  %.0f fps  %zu entities", static_cast<unsigned long long>(context.tick),
                static_cast<double>(context.fps), context.world->entity_count());
    ImGui::TextDisabled("%s", context.stats.c_str());
    if (ImGui::Button(*context.paused ? "Resume" : "Pause"))
    {
        *context.paused = !*context.paused;
    }
    ImGui::SameLine();
    if (ImGui::Button("Step"))
    {
        *context.step_once = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset") && context.reset)
    {
        context.reset();
    }
    ImGui::SameLine();
    if (ImGui::Button("Reload") && context.reload)
    {
        context.reload();
    }
    ImGui::Checkbox("Physics debug (F3)", context.physics_debug);
}

void Inspector::build_entity_list(InspectorContext& context)
{
    if (ImGui::CollapsingHeader("Entities", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::InputText("filter", filter_, sizeof(filter_));
        ImGui::BeginChild("entity_list", ImVec2(0, 160), ImGuiChildFlags_Borders);
        for (GamicEntity entity : context.world->entities())
        {
            std::string key = context.serializer->entity_key(entity);
            if (filter_[0] && key.find(filter_) == std::string::npos)
            {
                continue;
            }
            if (ImGui::Selectable(key.c_str(), entity == selected_))
            {
                selected_ = entity;
            }
        }
        ImGui::EndChild();
    }
}

void Inspector::build_selected(InspectorContext& context)
{
    ImGui::Text("%s  (id %llu)", context.serializer->entity_key(selected_).c_str(),
                static_cast<unsigned long long>(selected_));
    for (GamicComponentId id : context.world->components_of(selected_))
    {
        const TypeInfo* type = context.world->type(id);
        ImGui::PushID(static_cast<int>(id));
        bool open = ImGui::TreeNodeEx(type->name.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        ImGui::SameLine(ImGui::GetWindowWidth() - 30);
        bool remove = ImGui::SmallButton("x");
        if (open)
        {
            auto* data = static_cast<uint8_t*>(context.world->get(selected_, id));
            for (const FieldInfo& field : type->fields)
            {
                edit_field(field, data, *context.serializer);
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
        if (remove)
        {
            context.world->remove(selected_, id);
            break;
        }
    }
    if (ImGui::BeginCombo("##add", "Add component"))
    {
        for (const TypeInfo* type : context.world->types_sorted())
        {
            if (!context.world->get(selected_, type->id) && ImGui::Selectable(type->name.c_str()))
            {
                context.world->add(selected_, type->id);
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::Button("Destroy entity"))
    {
        context.world->destroy(selected_);
        selected_ = 0;
    }
}

void Inspector::draw(const wgpu::RenderPassEncoder& pass)
{
    if (!frame_built_)
    {
        return;
    }
    ImDrawData* draw_data = ImGui::GetDrawData();
    if (!draw_data || draw_data->DisplaySize.x <= 0 || draw_data->DisplaySize.y <= 0)
    {
        return;
    }
    ImGui_ImplWGPU_RenderDrawData(draw_data, pass.Get());
}

} // namespace gamic
