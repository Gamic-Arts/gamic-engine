#include "platform/platform.h"
#include "platform/haptics.h"

#include "core/log.h"

#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_filesystem.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace gamic {

void Platform::init(const std::string& game_name, bool headless)
{
    headless_ = headless;
    if (!headless)
    {
        if (char* p = SDL_GetPrefPath("gamic", game_name.c_str()))
        {
            save_dir_ = p;
            SDL_free(p);
        }
    }
}

std::string Platform::path_for(const std::string& name) const
{
    std::string safe;
    for (char c : name)
    {
        safe += (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.') ? c : '_';
    }
    return (std::filesystem::path(save_dir_) / safe).string();
}

void Platform::open_file_dialog(SDL_Window* window, const std::string& filter_name,
                                const std::string& extensions)
{
    if (headless_ || !window)
    {
        GAMIC_INFO("platform",
                   "open_file_dialog ignored (headless): scenarios provide files with \"pick_file\"");
        return;
    }
    filter_name_ = filter_name;
    extensions_ = extensions;
    static SDL_DialogFileFilter filter;
    filter.name = filter_name_.c_str();
    filter.pattern = extensions_.c_str();
    SDL_ShowOpenFileDialog([](void* self, const char* const* files, int)
    {
        if (files && files[0])
        {
            static_cast<Platform*>(self)->push_picked_file(files[0]);
        }
    }, this, window, &filter, extensions_.empty() ? 0 : 1, nullptr, false);
}

void Platform::push_picked_file(const std::string& path)
{
    std::lock_guard<std::mutex> lock(mutex_);
    picked_.push_back(path);
    GAMIC_INFO("platform", "file picked: %s", path.c_str());
}

bool Platform::take_picked_file(std::string& out)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (picked_.empty())
    {
        return false;
    }
    out = picked_.front();
    picked_.pop_front();
    return true;
}

bool Platform::save(const std::string& name, const void* data, uint32_t bytes)
{
    if (headless_ || save_dir_.empty())
    {
        auto& m = memory_[name];
        m.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + bytes);
        return true;
    }
    std::ofstream f(path_for(name), std::ios::binary);
    f.write(static_cast<const char*>(data), static_cast<std::streamsize>(bytes));
    if (!f)
    {
        GAMIC_ERROR("platform", "save_data(\"%s\") failed writing %s", name.c_str(), path_for(name).c_str());
    }
    return static_cast<bool>(f);
}

uint32_t Platform::load(const std::string& name, void* out, uint32_t cap)
{
    std::vector<uint8_t> bytes;
    if (headless_ || save_dir_.empty())
    {
        auto it = memory_.find(name);
        if (it == memory_.end())
        {
            return 0;
        }
        bytes = it->second;
    }
    else
    {
        std::ifstream f(path_for(name), std::ios::binary);
        if (!f)
        {
            return 0;
        }
        bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    if (out)
    {
        std::memcpy(out, bytes.data(), std::min<size_t>(bytes.size(), cap));
    }
    return static_cast<uint32_t>(bytes.size());
}

void Platform::haptic(uint32_t kind)
{
    ++haptics_;
    GAMIC_DEBUG("platform", "haptic %u", kind);
    device_haptic(kind); // iOS / Android devices (platform/haptics_*.cpp)
}

} // namespace gamic
