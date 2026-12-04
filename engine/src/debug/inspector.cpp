#include "debug/inspector.h"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_wgpu.h>

#include <SDL3/SDL.h>

#include <cstring>

namespace gamic {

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

bool Inspector::process_event(const SDL_Event& e)
{
    if (!ready_)
    {
        return false;
    }
    ImGui_ImplSDL3_ProcessEvent(&e);
    const ImGuiIO& io = ImGui::GetIO();
    bool keyboard =
        e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP || e.type == SDL_EVENT_TEXT_INPUT;
    bool mouse = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP ||
                 e.type == SDL_EVENT_MOUSE_WHEEL || e.type == SDL_EVENT_MOUSE_MOTION;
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

bool Inspector::edit_field(const FieldInfo& f, uint8_t* base, Serializer& s)
{
    uint8_t* p = base + f.offset;
    const char* label = f.name.c_str();
    ImGui::PushID(label);
    bool changed = false;
    if (f.count > 1 && f.type != GAMIC_FIELD_BYTES)
    { // arrays (char[M][N] too) are listed, not edited
        ImGui::TextDisabled("%s: %s[%u]", label, field_type_name(f.type), f.count);
        ImGui::PopID();
        return false;
    }
    switch (f.type)
    {
    case GAMIC_FIELD_F32:
        changed = ImGui::DragFloat(label, reinterpret_cast<float*>(p), 0.05f);
        break;
    case GAMIC_FIELD_I32:
        changed = ImGui::DragInt(label, reinterpret_cast<int*>(p));
        break;
    case GAMIC_FIELD_U32:
        if (!f.enum_names.empty())
        {
            auto* v = reinterpret_cast<uint32_t*>(p);
            const char* cur = *v < f.enum_names.size() ? f.enum_names[*v].c_str() : "?";
            if (ImGui::BeginCombo(label, cur))
            {
                for (uint32_t i = 0; i < f.enum_names.size(); ++i)
                {
                    if (ImGui::Selectable(f.enum_names[i].c_str(), i == *v))
                    {
                        *v = i, changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
        else
        {
            changed = ImGui::DragScalar(label, ImGuiDataType_U32, p);
        }
        break;
    case GAMIC_FIELD_U64:
        changed = ImGui::DragScalar(label, ImGuiDataType_U64, p);
        break;
    case GAMIC_FIELD_BOOL:
        changed = ImGui::Checkbox(label, reinterpret_cast<bool*>(p));
        break;
    case GAMIC_FIELD_VEC2:
        changed = ImGui::DragFloat2(label, reinterpret_cast<float*>(p), 0.05f);
        break;
    case GAMIC_FIELD_VEC3:
        changed = ImGui::DragFloat3(label, reinterpret_cast<float*>(p), 0.05f);
        break;
    case GAMIC_FIELD_QUAT:
        changed = ImGui::DragFloat4(label, reinterpret_cast<float*>(p), 0.01f);
        break;
    case GAMIC_FIELD_COLOR:
        changed = ImGui::ColorEdit4(label, reinterpret_cast<float*>(p));
        break;
    case GAMIC_FIELD_STRING:
        changed = ImGui::InputText(label, reinterpret_cast<char*>(p), f.size);
        break;
    default:
    {
        std::string v = s.field_to_json(f, base).dump();
        ImGui::LabelText(label, "%s", v.c_str());
    }
    }
    ImGui::PopID();
    return changed;
}

void Inspector::build(InspectorContext& ctx)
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
    ImGui::Text("tick %llu  %.0f fps  %zu entities", static_cast<unsigned long long>(ctx.tick),
                static_cast<double>(ctx.fps), ctx.world->entity_count());
    ImGui::TextDisabled("%s", ctx.stats.c_str());
    if (ImGui::Button(*ctx.paused ? "Resume" : "Pause"))
    {
        *ctx.paused = !*ctx.paused;
    }
    ImGui::SameLine();
    if (ImGui::Button("Step"))
    {
        *ctx.step_once = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset") && ctx.reset)
    {
        ctx.reset();
    }
    ImGui::SameLine();
    if (ImGui::Button("Reload") && ctx.reload)
    {
        ctx.reload();
    }
    ImGui::Checkbox("Physics debug (F3)", ctx.physics_debug);

    if (ctx.state_type && ctx.state && ImGui::CollapsingHeader("Game state", ImGuiTreeNodeFlags_DefaultOpen))
    {
        for (const FieldInfo& f : ctx.state_type->fields)
        {
            edit_field(f, static_cast<uint8_t*>(ctx.state), *ctx.serializer);
        }
    }

    if (ImGui::CollapsingHeader("Entities", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::InputText("filter", filter_, sizeof(filter_));
        ImGui::BeginChild("entity_list", ImVec2(0, 160), ImGuiChildFlags_Borders);
        for (GamicEntity e : ctx.world->entities())
        {
            std::string key = ctx.serializer->entity_key(e);
            if (filter_[0] && key.find(filter_) == std::string::npos)
            {
                continue;
            }
            if (ImGui::Selectable(key.c_str(), e == selected_))
            {
                selected_ = e;
            }
        }
        ImGui::EndChild();
    }

    if (ctx.world->alive(selected_) && ImGui::CollapsingHeader("Selected", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Text("%s  (id %llu)", ctx.serializer->entity_key(selected_).c_str(),
                    static_cast<unsigned long long>(selected_));
        for (GamicComponentId id : ctx.world->components_of(selected_))
        {
            const TypeInfo* t = ctx.world->type(id);
            ImGui::PushID(static_cast<int>(id));
            bool open = ImGui::TreeNodeEx(t->name.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
            ImGui::SameLine(ImGui::GetWindowWidth() - 30);
            bool remove = ImGui::SmallButton("x");
            if (open)
            {
                auto* data = static_cast<uint8_t*>(ctx.world->get(selected_, id));
                for (const FieldInfo& f : t->fields)
                {
                    edit_field(f, data, *ctx.serializer);
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
            if (remove)
            {
                ctx.world->remove(selected_, id);
                break;
            }
        }
        if (ImGui::BeginCombo("##add", "Add component"))
        {
            for (const TypeInfo* t : ctx.world->types_sorted())
            {
                if (!ctx.world->get(selected_, t->id) && ImGui::Selectable(t->name.c_str()))
                {
                    ctx.world->add(selected_, t->id);
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::Button("Destroy entity"))
        {
            ctx.world->destroy(selected_);
            selected_ = 0;
        }
    }
    ImGui::End();
    ImGui::Render();
}

void Inspector::draw(const wgpu::RenderPassEncoder& pass)
{
    if (!frame_built_)
    {
        return;
    }
    ImDrawData* dd = ImGui::GetDrawData();
    if (!dd || dd->DisplaySize.x <= 0 || dd->DisplaySize.y <= 0)
    {
        return;
    }
    ImGui_ImplWGPU_RenderDrawData(dd, pass.Get());
}

} // namespace gamic
