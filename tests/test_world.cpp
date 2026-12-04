// ECS, reflection/migration, serialization and builtin-mesh tests.
#include <doctest/doctest.h>

#include "assets/assets.h"
#include "assets/skeleton.h"
#include "world/serialize.h"
#include "world/types.h"
#include "world/world.h"

#include <gamic/game.h>

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

using nlohmann::json;
using namespace gamic;

namespace {

struct Health
{
    float current = 100;
    float max = 100;
};
GAMIC_REFLECT(Health, GAMIC_F(Health, current), GAMIC_F(Health, max))

struct Tag
{
    char label[16] = "none";
    uint32_t kind = 0;
    GamicEntity target = 0;
    Vec3 offsets[2];
};
GAMIC_REFLECT(Tag, GAMIC_F(Tag, label), GAMIC_F_ENUM(Tag, kind, "alpha|beta|gamma"),
              GAMIC_F_ENTITY(Tag, target), GAMIC_F(Tag, offsets))

// "Version 2" of Health: field added, field removed, field type changed.
struct HealthV2
{
    float shield = 5;
    float current = 0;
    int32_t max = 0; // was float
};
GAMIC_REFLECT_EX(HealthV2, "Health", HealthV2{}, GAMIC_F(HealthV2, shield), GAMIC_F(HealthV2, current),
                 GAMIC_F(HealthV2, max))

struct FakeAssets : AssetResolver
{
    uint32_t resolve(GamicFieldType, const std::string& path, std::string* error) override
    {
        if (path == "missing.png")
        {
            if (error)
            {
                *error = "not found: " + path;
            }
            return 0;
        }
        return 7;
    }
    std::string path_of(GamicFieldType, uint32_t id) const override { return id == 7 ? "x.png" : "?"; }
};

struct Fixture
{
    World world;
    FakeAssets assets;
    Serializer ser{world, assets, std::filesystem::temp_directory_path().string()};
    Fixture()
    {
        for (const GamicTypeDesc* d :
             {&type_desc<GamicTransform>(), &type_desc<GamicRigidBody>(), &type_desc<GamicMeshRenderer>()})
        {
            world.register_type(type_from_desc(*d, true), nullptr, nullptr);
        }
        world.register_type(type_from_desc(type_desc<Health>(), false), nullptr, nullptr);
        world.register_type(type_from_desc(type_desc<Tag>(), false), nullptr, nullptr);
    }
};

} // namespace

TEST_CASE("entities: create, destroy, generation reuse")
{
    World w;
    GamicEntity a = w.create("a");
    GamicEntity b = w.create("b");
    CHECK(w.alive(a));
    CHECK(w.find("b") == b);
    w.destroy(a);
    CHECK_FALSE(w.alive(a));
    GamicEntity c = w.create("c");
    CHECK(entity_index(c) == entity_index(a)); // slot reused
    CHECK(entity_generation(c) == entity_generation(a) + 1);
    CHECK_FALSE(w.alive(a)); // stale handle stays dead
    CHECK(w.entity_count() == 2);
}

TEST_CASE("components: add/get/remove/query")
{
    Fixture f;
    World& w = f.world;
    const GamicComponentId kH = component_id<Health>();
    const GamicComponentId kT = component_id<GamicTransform>();
    GamicEntity e1 = w.create("e1");
    GamicEntity e2 = w.create("e2");
    GamicEntity e3 = w.create("e3");
    auto* h = static_cast<Health*>(w.add(e1, kH));
    REQUIRE(h);
    CHECK(h->current == 100); // defaults from member initializers
    w.add(e2, kH);
    w.add(e2, kT);
    w.add(e3, kT);
    auto* t = static_cast<GamicTransform*>(w.get(e3, kT));
    CHECK(t->rotation.w == 1.0f);
    CHECK(t->scale.x == 1.0f);

    GamicComponentId both[] = {kH, kT};
    CHECK(w.query(both, 2) == std::vector<GamicEntity>{e2});
    GamicComponentId just_h[] = {kH};
    CHECK(w.query(just_h, 1).size() == 2);

    CHECK(w.remove(e1, kH));
    CHECK_FALSE(w.get(e1, kH));
    CHECK(w.get(e2, kH)); // swap-remove kept e2 intact
    w.destroy(e2);
    CHECK(w.query(just_h, 1).empty());
}

TEST_CASE("layout migration keeps matching fields")
{
    World w;
    REQUIRE(w.register_type(type_from_desc(type_desc<Health>(), false), nullptr, nullptr));
    GamicEntity e = w.create();
    auto* h = static_cast<Health*>(w.add(e, component_id<Health>()));
    h->current = 42;
    h->max = 77;

    std::vector<std::string> notes;
    REQUIRE(w.register_type(type_from_desc(type_desc<HealthV2>(), false), &notes, nullptr));
    auto* h2 = static_cast<HealthV2*>(w.get(e, component_id<Health>()));
    CHECK(h2->current == 42); // kept
    CHECK(h2->shield == 5);   // new field -> default
    CHECK(h2->max == 0);      // type changed -> default
    std::string all;
    for (auto& n : notes)
    {
        all += n + ";";
    }
    CHECK(all.find("+shield") != std::string::npos);
    CHECK(all.find("~max") != std::string::npos);
}

TEST_CASE("serializer: field formats round-trip and errors are actionable")
{
    Fixture f;
    GamicEntity target = f.world.create("target");
    GamicEntity e = f.world.create("thing");
    std::string err;
    REQUIRE(f.ser.apply_components(e, json::parse(R"({
        "Transform": {"position": [1, 2, 3], "rotation": {"euler": [0, 90, 0]}, "scale": 2},
        "RigidBody": {"motion": "dynamic", "shape": "sphere", "radius": 0.25},
        "MeshRenderer": {"texture": "a.png", "color": "#ff8000"},
        "Tag": {"label": "hello", "kind": "gamma", "target": "target", "offsets": [[1,0,0],[0,1,0]]}
    })"),
                                   &err));
    auto* t = static_cast<GamicTransform*>(f.world.get(e, component_id<GamicTransform>()));
    CHECK(t->scale.y == 2.0f);
    CHECK(t->rotation.y == doctest::Approx(0.7071).epsilon(1e-3));
    auto* tag = static_cast<Tag*>(f.world.get(e, component_id<Tag>()));
    CHECK(std::string(tag->label) == "hello");
    CHECK(tag->kind == 2);
    CHECK(tag->target == target);
    CHECK(tag->offsets[1].y == 1.0f);

    json j = f.ser.entity_to_json(e);
    CHECK(j["RigidBody"]["motion"] == "dynamic");
    CHECK(j["Tag"]["target"] == "target");
    CHECK(j["MeshRenderer"]["texture"] == "x.png");
    CHECK(j["MeshRenderer"]["color"][1].get<float>() == doctest::Approx(128.0 / 255));

    CHECK_FALSE(f.ser.apply_components(e, json::parse(R"({"Transform": {"positon": [0,0,0]}})"), &err));
    CHECK(err.find("positon") != std::string::npos);
    CHECK(err.find("position") != std::string::npos); // lists valid fields
    CHECK_FALSE(f.ser.apply_components(e, json::parse(R"({"Transfrom": {}})"), &err));
    CHECK(err.find("known:") != std::string::npos);
    CHECK_FALSE(f.ser.apply_components(e, json::parse(R"({"RigidBody": {"motion": "flying"}})"), &err));
    CHECK(err.find("static|dynamic|kinematic") != std::string::npos);
    CHECK_FALSE(
        f.ser.apply_components(e, json::parse(R"({"MeshRenderer": {"texture": "missing.png"}})"), &err));
    CHECK_FALSE(
        f.ser.apply_components(e, json::parse(R"({"Tag": {"label": "this label is far too long"}})"), &err));
    // A failed apply must not have half-modified the component.
    CHECK(t->position.x == 1.0f);
}

TEST_CASE("scenes: prefab merge, forward references, dump keys")
{
    Fixture f;
    auto dir = std::filesystem::temp_directory_path();
    std::ofstream(dir / "gamic_test_prefab.json") << R"({"name": "box", "components": {
        "Transform": {"scale": 3}, "Health": {"max": 50}}})";
    std::string err;
    REQUIRE(f.ser.load_scene(json::parse(R"({"entities": [
        {"name": "a", "components": {"Tag": {"target": "b"}}},
        {"name": "b", "prefab": "gamic_test_prefab.json", "components": {"Transform": {"position": [5,0,0]}}},
        {"prefab": "gamic_test_prefab.json"},
        {"prefab": "gamic_test_prefab.json"}
    ]})"),
                             &err));
    GamicEntity b = f.world.find("b");
    auto* t = static_cast<GamicTransform*>(f.world.get(b, component_id<GamicTransform>()));
    CHECK(t->position.x == 5.0f); // scene override
    CHECK(t->scale.x == 3.0f);    // prefab value kept
    auto* tag = static_cast<Tag*>(f.world.get(f.world.find("a"), component_id<Tag>()));
    CHECK(tag->target == b); // forward reference resolved
    json dump = f.ser.world_to_json();
    CHECK(dump.contains("b"));
    CHECK(dump.contains("box#2")); // duplicate names get unique keys
    CHECK(dump.contains("box#3"));
    CHECK(dump["b"]["Health"]["max"] == 50.0);

    CHECK_FALSE(
        f.ser.load_scene(json::parse(R"({"entities": [{"name": "x", "prefab": "nope.json"}]})"), &err));
    CHECK(err.find("nope.json") != std::string::npos);
}

TEST_CASE("builtin meshes are well formed")
{
    for (const char* name : {"cube", "plane", "sphere", "capsule"})
    {
        MeshData m;
        REQUIRE(Assets::builtin_mesh(name, m));
        CHECK(m.indices.size() % 3 == 0);
        for (uint32_t i : m.indices)
        {
            CHECK(i < m.vertices.size());
        }
    }
    MeshData m;
    CHECK_FALSE(Assets::builtin_mesh("teapot", m));
}

// ---- skeletal animation ----------------------------------------------------------------------
TEST_CASE("skinned glTF: skeleton, clips, pose evaluation")
{
    SkinnedMeshData mesh;
    Skeleton sk;
    bool skinned = false;
    std::string err;
    REQUIRE(
        load_gltf_skinned(std::string(GAMIC_TEST_ASSETS) + "/models/plant.gltf", mesh, sk, &skinned, &err));
    REQUIRE(skinned);
    CHECK(sk.joints.size() == 4);
    CHECK(sk.joints[2].parent == 1);
    REQUIRE(sk.clip("sway"));
    CHECK(sk.clip("sway")->duration == doctest::Approx(1.6f));
    CHECK(sk.clip("nope") == nullptr);
    for (const auto& v : mesh.vertices)
    {
        CHECK(v.weights[0] + v.weights[1] + v.weights[2] + v.weights[3] == doctest::Approx(1.0f));
    }

    std::vector<Mat4> rest;
    std::vector<Mat4> posed;
    evaluate_pose(sk, nullptr, 0, rest);
    for (const Mat4& m : rest) // rest pose: global * inverse_bind == identity
    {
        for (int i = 0; i < 16; ++i)
        {
            CHECK(m.m[i] == doctest::Approx(Mat4{}.m[i]).epsilon(1e-4));
        }
    }
    evaluate_pose(sk, sk.clip("sway"), 0.4f, posed);
    Vec3 tip_rest = transform_point(rest[3], {0, 2, 0}), tip_posed = transform_point(posed[3], {0, 2, 0});
    CHECK(std::fabs(tip_posed.x - tip_rest.x) > 0.1f); // the stalk tip swings sideways
    bool not_skinned = true;
    MeshData dummy;
    CHECK(
        load_gltf_skinned(std::string(GAMIC_TEST_ASSETS) + "/models/gem.gltf", mesh, sk, &not_skinned, &err));
    CHECK_FALSE(not_skinned);
}
