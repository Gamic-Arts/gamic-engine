// game_types.h — the C API's basic types (vectors, colors, entity and asset handles) and reflection
// descriptors. Part of game_api.h (include that); split out to keep each header readable.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // ---- Basic types ------------------------------------------------------------------------------
    typedef struct GamicVec2
    {
        float x;
        float y;
    } GamicVec2;
    typedef struct GamicVec3
    {
        float x;
        float y;
        float z;
    } GamicVec3;
    typedef struct GamicQuat
    {
        float x;
        float y;
        float z;
        float w;
    } GamicQuat;
    typedef struct GamicColor
    {
        float r;
        float g;
        float b;
        float a;
    } GamicColor;

    // Entity handle: (generation << 32) | (index + 1). 0 is the null entity.
    typedef uint64_t GamicEntity;
    // Asset handles. id 0 = "none" (mesh), white (texture), silence (sound). Stable for the engine
    // process lifetime, so safe to store in state/components. Scenes refer to assets by path.
    typedef struct GamicMesh
    {
        uint32_t id;
    } GamicMesh;
    typedef struct GamicTexture
    {
        uint32_t id;
    } GamicTexture;
    typedef struct GamicSound
    {
        uint32_t id;
    } GamicSound;
    // Material asset (materials/*.json: a WGSL shader + render state; see docs/MATERIALS.md). 0 = built-in
    // lit.
    typedef struct GamicMaterial
    {
        uint32_t id;
    } GamicMaterial;
    // TrueType/OpenType font (load_font). 0 = the built-in debug font.
    typedef struct GamicFont
    {
        uint32_t id;
    } GamicFont;

    typedef uint32_t GamicActionId;    // FNV-1a of the action name in assets/config/input.json
    typedef uint32_t GamicComponentId; // FNV-1a of the component type name, e.g. "Transform"

    typedef enum GamicLogLevel
    {
        GAMIC_LOG_DEBUG = 0,
        GAMIC_LOG_INFO = 1,
        GAMIC_LOG_WARN = 2,
        GAMIC_LOG_ERROR = 3
    } GamicLogLevel;

    // ---- Reflection -------------------------------------------------------------------------------
    typedef enum GamicFieldType
    {
        GAMIC_FIELD_F32 = 1,
        GAMIC_FIELD_I32,
        GAMIC_FIELD_U32,
        GAMIC_FIELD_U64,
        GAMIC_FIELD_BOOL,
        GAMIC_FIELD_VEC2,
        GAMIC_FIELD_VEC3,
        GAMIC_FIELD_QUAT,
        GAMIC_FIELD_COLOR,
        GAMIC_FIELD_ENTITY,
        GAMIC_FIELD_MESH,
        GAMIC_FIELD_TEXTURE,
        GAMIC_FIELD_SOUND,
        GAMIC_FIELD_STRING, // char[N], NUL-terminated
        GAMIC_FIELD_BYTES,  // opaque POD (e.g. an RNG); migrated only if the size matches
        GAMIC_FIELD_MATERIAL,
    } GamicFieldType;

    typedef struct GamicFieldDesc
    {
        const char* name;
        GamicFieldType type;
        uint32_t offset;
        uint32_t size;          // total bytes (element size * count)
        uint32_t count;         // array length; 1 for scalars
        const char* enum_names; // U32 enums: "static|dynamic|kinematic" (scenes may use the names); else NULL
    } GamicFieldDesc;

    typedef struct GamicTypeDesc
    {
        const char* name;
        uint32_t size;
        uint32_t align;
        const GamicFieldDesc* fields;
        uint32_t field_count;
        const void* defaults; // pointer to a default-constructed instance (size bytes)
    } GamicTypeDesc;

#ifdef __cplusplus
}
#endif
