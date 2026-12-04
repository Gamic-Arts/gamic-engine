// Animators, stepped each tick after the game's update: sprite flipbooks (SpriteAnimator -> the Sprite's UV
// rect) and skeletal clips (Animator: clip time, looping, crossfades). The pose itself is evaluated when
// drawing (app_render.cpp).
#include "app/app.h"

#include "core/log.h"

#include <gamic/game.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gamic {
namespace {

constexpr int kMaxFlipbookFrames = 16; // GamicSpriteAnimator.frames

// Advances a flipbook's clock and picks its frame (a non-looping clip stops on its last frame).
void step_flipbook(GamicSpriteAnimator& animator, float dt)
{
    const int count = std::clamp(animator.count, 1, kMaxFlipbookFrames);
    if (animator.playing && animator.fps > 0)
    {
        animator.time += dt;
    }
    auto index = static_cast<int>(std::floor(std::max(0.0f, animator.time) * animator.fps));
    if (animator.loop)
    {
        index %= count;
    }
    else if (index >= count)
    {
        index = count - 1;
        animator.playing = false;
    }
    animator.frame = std::max(0, animator.frames[index]);
}

// Points the sprite at the animator's frame: cells laid out in rows of `columns` from `origin` (texture px).
void select_cell(const GamicSpriteAnimator& animator, GamicSprite& sprite, Vec2 texture_size)
{
    const int columns = std::max(1, animator.columns);
    const Vec2 stride{animator.stride.x > 0 ? animator.stride.x : animator.cell.x,
                      animator.stride.y > 0 ? animator.stride.y : animator.cell.y};
    const float x = animator.origin.x + static_cast<float>(animator.frame % columns) * stride.x;
    const float y = animator.origin.y + static_cast<float>(animator.frame / columns) * stride.y;
    sprite.uv_min = {x / texture_size.x, y / texture_size.y};
    sprite.uv_max = {(x + animator.cell.x) / texture_size.x, (y + animator.cell.y) / texture_size.y};
}

// A new clip: the old one fades out over `fade` seconds (when it exists and fading is on).
void start_clip(GamicAnimator& animator, const Skeleton& clips)
{
    if (animator.fade > 0 && animator.last[0] && clips.clip(animator.last))
    {
        std::memcpy(animator.fading, animator.last, sizeof animator.fading);
        animator.blend = 0;
    }
    else
    {
        animator.fading[0] = 0;
        animator.blend = 1;
    }
    std::memcpy(animator.last, animator.clip, sizeof animator.last);
}

// The clip fading out keeps playing while the blend rises to 1.
void step_crossfade(GamicAnimator& animator, const Skeleton& clips, float dt)
{
    if (animator.fading[0])
    {
        const AnimClip* from = clips.clip(animator.fading);
        animator.fading_time += dt * animator.speed;
        if (from && from->duration > 0)
        {
            animator.fading_time = std::fmod(animator.fading_time, from->duration);
        }
        animator.blend = animator.fade > 0 ? std::min(1.0f, animator.blend + dt / animator.fade) : 1.0f;
        if (animator.blend >= 1)
        {
            animator.fading[0] = 0;
        }
    }
    if (!animator.fading[0])
    {
        animator.fading_time = animator.time; // the next fade starts from where this clip is
    }
}

// Advances the clip's time: wrapping when it loops, else stopping at either end.
void step_clip_time(GamicAnimator& animator, const AnimClip& clip, float dt)
{
    animator.time += dt * animator.speed;
    if (animator.loop)
    {
        animator.time = std::fmod(animator.time, clip.duration);
        if (animator.time < 0)
        {
            animator.time += clip.duration;
        }
    }
    else if (animator.time >= clip.duration || animator.time <= 0)
    {
        animator.time = std::clamp(animator.time, 0.0f, clip.duration);
        animator.playing = false;
    }
}

} // namespace

void App::update_animators(float dt)
{
    update_sprite_animators(dt);
    update_skeletal_animators(dt);
}

void App::update_sprite_animators(float dt)
{
    const GamicComponentId ids[] = {component_id<GamicSpriteAnimator>(), component_id<GamicSprite>()};
    for (GamicEntity entity : world_.query(ids, 2))
    {
        auto& animator = *static_cast<GamicSpriteAnimator*>(world_.get(entity, ids[0]));
        auto& sprite = *static_cast<GamicSprite*>(world_.get(entity, ids[1]));
        step_flipbook(animator, dt);
        const Vec2 size = assets_->texture_size(sprite.texture.id);
        if (size.x > 0 && size.y > 0 && animator.cell.x > 0 && animator.cell.y > 0)
        {
            select_cell(animator, sprite, size);
        }
    }
}

void App::update_skeletal_animators(float dt)
{
    const GamicComponentId ids[] = {component_id<GamicAnimator>(), component_id<GamicMeshRenderer>()};
    for (GamicEntity entity : world_.query(ids, 2))
    {
        auto& animator = *static_cast<GamicAnimator*>(world_.get(entity, ids[0]));
        const auto& mesh = *static_cast<GamicMeshRenderer*>(world_.get(entity, ids[1]));
        if (!assets_->skeleton(mesh.mesh.id))
        {
            continue;
        }
        // its own clips or a library's
        const Skeleton& clips = *assets_->clip_source(mesh.mesh.id, animator.library.id);
        if (std::strncmp(animator.clip, animator.last, sizeof animator.clip) != 0)
        {
            start_clip(animator, clips);
        }
        step_crossfade(animator, clips, dt);
        if (!animator.clip[0] || !animator.playing)
        {
            continue;
        }
        const AnimClip* clip = clips.clip(animator.clip);
        if (!clip)
        {
            static std::vector<std::string> warned;
            const std::string key = world_.name(entity) + "/" + animator.clip;
            if (std::find(warned.begin(), warned.end(), key) == warned.end())
            {
                warned.push_back(key);
                GAMIC_WARN("anim", "entity %s: no clip \"%s\" in %s (clips: %s)", world_.name(entity).c_str(),
                           animator.clip, assets_->path_of(GAMIC_FIELD_MESH, mesh.mesh.id).c_str(),
                           clips.clip_names().c_str());
            }
            continue;
        }
        if (clip->duration > 0)
        {
            step_clip_time(animator, *clip, dt);
        }
    }
}

} // namespace gamic
