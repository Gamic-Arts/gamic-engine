// How the game fills the window: config/display.json (fit mode, virtual resolution, pixel-art options,
// fallback fonts), the virtual resolution and render scale for the window's size, and the safe area.
#include "app/app.h"

#include "core/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
// The page's safe-area insets (CSS env(safe-area-inset-*): a phone's notch, rounded corners and home
// indicator, given viewport-fit=cover), in CSS px: left, top, right, bottom. SDL's window safe rect is the
// whole canvas in a browser.
// clang-format off
EM_JS(void, gamic_web_safe_insets, (float* out), {
    let p = document.getElementById('gamic-safe-probe');
    if (!p) {
        p = document.createElement('div');
        p.id = 'gamic-safe-probe';
        p.style.cssText = 'position:fixed;left:0;top:0;width:0;height:0;visibility:hidden;pointer-events:none;' +
                          'padding:env(safe-area-inset-top) env(safe-area-inset-right) env(safe-area-inset-bottom) env(safe-area-inset-left)';
        document.body.appendChild(p);
    }
    const s = getComputedStyle(p);
    HEAPF32[(out >> 2) + 0] = parseFloat(s.paddingLeft) || 0;
    HEAPF32[(out >> 2) + 1] = parseFloat(s.paddingTop) || 0;
    HEAPF32[(out >> 2) + 2] = parseFloat(s.paddingRight) || 0;
    HEAPF32[(out >> 2) + 3] = parseFloat(s.paddingBottom) || 0;
});
// clang-format on
#endif

namespace gamic {
namespace fs = std::filesystem;

// Optional config/display.json (a scenario's "display" overrides its keys):
//   "fit": "letterbox" (default: fixed virtual resolution, scaled to fit), "short_side" (the virtual
//     resolution follows the window's aspect; its short side stays at min(width, height), so a 16:9 window
//     is still 1280x720 and a portrait phone gets 720 x ~1560) or "integer" (pixel art: rendered at exactly
//     the virtual resolution and shown at the largest whole-number zoom, nearest-filtered, letterboxed) or
//     "pixel_fill" (pixel art that fills the screen: the virtual height stays, the width grows with a wider
//     window, never below the resolution's, and the image is zoomed nearest to the window's height, a whole
//     number of times where it fits exactly, else a fraction, so some pixels are one screen pixel wider);
//   "resolution": [w, h] the virtual resolution (default 1280x720; --size and scenarios override it);
//   "pixel_text": true  TrueType text is rasterized with hard edges (pixel fonts stay crisp);
//   "pixel_ui": true    UI documents sample their images nearest, so scaled pixel-art icons stay hard-edged;
//   "fallback_fonts": ["fonts/x.ttf", ...]  fonts for glyphs the text's own font lacks (Japanese, Korean), in
//   order.
bool App::load_display_config(std::string* error)
{
    const fs::path file = fs::path(assets_dir_) / "config" / "display.json";
    std::error_code ignored;
    const bool exists = fs::exists(file, ignored);
    if (exists || !scenario_.display.empty())
    {
        try
        {
            nlohmann::json config = nlohmann::json::object();
            if (exists)
            {
                std::ifstream file_stream(file);
                config = nlohmann::json::parse(file_stream);
            }
            for (const auto& [key, value] : scenario_.display.items())
            {
                config[key] = value; // a scenario's "display" wins
            }
            if (!apply_display_config(config, file.string(), error))
            {
                return false;
            }
        }
        catch (const std::exception& exception)
        {
            *error = file.string() + ": " + exception.what();
            return false;
        }
    }
    short_side_ = std::min(args_.width, args_.height);
    base_width_ = args_.width;
    base_height_ = args_.height;
    return true;
}

bool App::apply_display_config(const nlohmann::json& config, const std::string& file, std::string* error)
{
    auto fail = [&](const std::string& message)
    {
        *error = file + ": " + message;
        return false;
    };
    static const char* const kKeys[] = {"fit", "resolution", "pixel_text", "pixel_ui", "fallback_fonts"};
    for (const auto& [key, value] : config.items())
    {
        if (std::none_of(std::begin(kKeys), std::end(kKeys), [&](const char* known) { return key == known; }))
        {
            return fail("unknown key \"" + key +
                        "\" (valid: fit, resolution, pixel_text, pixel_ui, fallback_fonts)");
        }
    }
    const std::string fit = config.value("fit", "letterbox");
    if (fit == "letterbox")
    {
        fit_ = Fit::Letterbox;
    }
    else if (fit == "short_side")
    {
        fit_ = Fit::ShortSide;
    }
    else if (fit == "integer")
    {
        fit_ = Fit::Integer;
    }
    else if (fit == "pixel_fill")
    {
        fit_ = Fit::PixelFill;
    }
    else
    {
        return fail("\"fit\" must be \"letterbox\", \"short_side\", \"integer\" or \"pixel_fill\", got \"" +
                    fit + "\"");
    }
    if (config.contains("resolution"))
    {
        const auto& size = config["resolution"];
        if (!size.is_array() || size.size() != 2 || !size[0].is_number_integer() ||
            !size[1].is_number_integer() || size[0].get<int>() <= 0 || size[1].get<int>() <= 0)
        {
            return fail("\"resolution\" must be [width, height] in whole virtual pixels, e.g. [384, 216]");
        }
        if (!args_.size_given)
        {
            args_.width = size[0].get<int>();
            args_.height = size[1].get<int>();
        }
    }
    pixel_text_ = config.value("pixel_text", false);
    pixel_ui_ = config.value("pixel_ui", false);
    fallback_fonts_.clear();
    if (config.contains("fallback_fonts"))
    {
        if (!config["fallback_fonts"].is_array())
        {
            return fail("\"fallback_fonts\" must be a list of font paths under assets/, e.g. "
                        "[\"fonts/ArkPixel12-ja.otf\"]");
        }
        for (const auto& font : config["fallback_fonts"])
        {
            fallback_fonts_.push_back(font.get<std::string>());
        }
    }
    return true;
}

void App::fit_to_window()
{
    if (!window_)
    {
        return;
    }
    int pixel_width = 0;
    int pixel_height = 0;
    SDL_GetWindowSizeInPixels(window_, &pixel_width, &pixel_height);
    if (pixel_width <= 0 || pixel_height <= 0)
    {
        update_safe_area();
        return;
    }
    if (fit_ == Fit::ShortSide)
    {
        const double aspect = static_cast<double>(pixel_width) / pixel_height;
        const int width = aspect >= 1 ? static_cast<int>(std::lround(short_side_ * aspect)) : short_side_;
        const int height = aspect >= 1 ? short_side_ : static_cast<int>(std::lround(short_side_ / aspect));
        if (width != renderer_.width() || height != renderer_.height())
        {
            renderer_.set_resolution(width, height);
            ui_.resize(renderer_.width(), renderer_.height());
            GAMIC_INFO("render", "virtual resolution %dx%d (window %dx%d px)", renderer_.width(),
                       renderer_.height(), pixel_width, pixel_height);
        }
    }
    if (fit_ == Fit::PixelFill)
    {
        // the height stays; a window wider than the resolution's aspect widens the view
        const double aspect = static_cast<double>(pixel_width) / pixel_height;
        const int width = std::max(base_width_, static_cast<int>(std::lround(base_height_ * aspect)));
        if (width != renderer_.width() || base_height_ != renderer_.height())
        {
            renderer_.set_resolution(width, base_height_);
            ui_.resize(renderer_.width(), renderer_.height());
            GAMIC_INFO("render", "virtual resolution %dx%d (window %dx%d px)", renderer_.width(),
                       renderer_.height(), pixel_width, pixel_height);
        }
    }
    if (fit_ == Fit::Integer || fit_ == Fit::PixelFill)
    {
        update_safe_area(); // render scale stays 1: the zoom happens in present
        return;
    }
    // render at the window's pixel density (a Retina window: 2x), the virtual resolution unchanged; the
    // graphics resolution only shrinks the 3D scene (set_scene_fraction), the UI stays at the window's
    // density (clamped here as the renderer clamps it: compared unclamped, a 3.28x phone re-applied it every
    // frame)
    const float scale =
        std::clamp(std::min(static_cast<float>(pixel_width) / static_cast<float>(renderer_.width()),
                            static_cast<float>(pixel_height) / static_cast<float>(renderer_.height())),
                   Renderer::kMinRenderScale, Renderer::kMaxRenderScale);
    if (std::fabs(scale - renderer_.render_scale()) > 1e-3f)
    {
        renderer_.set_render_scale(scale);
        ui_.set_scale(renderer_.render_scale());
        GAMIC_INFO("render", "render scale %.2f (%dx%d px for %dx%d virtual)", renderer_.render_scale(),
                   renderer_.pixel_width(), renderer_.pixel_height(), renderer_.width(), renderer_.height());
    }
    update_safe_area();
}

// Safe area (notch, home indicator) in virtual px, from SDL's window safe rect.
void App::update_safe_area()
{
    if (!window_)
    {
        return;
    }
    SDL_Rect rect{};
    int window_width = 0;
    int window_height = 0;
    if (!SDL_GetWindowSafeArea(window_, &rect) ||
        !SDL_GetWindowSize(window_, &window_width, &window_height) || window_width <= 0 || window_height <= 0)
    {
        return;
    }
#ifdef __EMSCRIPTEN__
    {
        // the browser's insets (window size is in CSS px there)
        float insets[4] = {};
        gamic_web_safe_insets(insets);
        const int left = std::max(rect.x, static_cast<int>(insets[0]));
        const int top = std::max(rect.y, static_cast<int>(insets[1]));
        const int right = std::min(rect.x + rect.w, window_width - static_cast<int>(insets[2]));
        const int bottom = std::min(rect.y + rect.h, window_height - static_cast<int>(insets[3]));
        rect = SDL_Rect{left, top, std::max(0, right - left), std::max(0, bottom - top)};
    }
#endif
    const Vec2 top_left = window_to_virtual(static_cast<float>(rect.x), static_cast<float>(rect.y));
    const Vec2 bottom_right =
        window_to_virtual(static_cast<float>(rect.x + rect.w), static_cast<float>(rect.y + rect.h));
    const auto width = static_cast<float>(renderer_.width());
    const auto height = static_cast<float>(renderer_.height());
    const float insets[4] = {std::max(0.0f, top_left.x), std::max(0.0f, top_left.y),
                             std::max(0.0f, width - bottom_right.x), std::max(0.0f, height - bottom_right.y)};
    if (std::equal(insets, insets + 4, safe_))
    {
        return;
    }
    std::copy(insets, insets + 4, safe_);
    ui_.set_safe_area(safe_);
}

} // namespace gamic
