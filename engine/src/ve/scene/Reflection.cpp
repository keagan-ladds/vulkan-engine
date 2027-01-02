#include "ve/scene/Reflection.hpp"
#include "ve/core/Engine.hpp"

#include "ve/scene/Components.hpp"
#include "ve/scene/Decal.hpp"
#include "ve/scene/MeshComponents.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/scene/Spline.hpp"

#include <algorithm>
#include <set>
#include <functional>

namespace ve {

std::vector<FieldChoice> detail::namesOf(const std::vector<const GameObject*>& objects)
{
    std::set<std::string> names;
    for (const GameObject* o : objects)
        if (!o->isDestroyed() && !o->hideInHierarchy && !o->name().empty()) names.insert(o->name());
    std::vector<FieldChoice> out;
    for (const std::string& n : names) out.push_back({n, {}});
    return out;
}

Json detail::toJson(const Curve& curve)
{
    if (curve.keys().size() == 1) return curve.keys().front().value;
    Json a = Json::array();
    for (const Curve::Key& k : curve.keys()) a.push_back({k.t, k.value});
    return a;
}

Json detail::toJson(const Gradient& gradient)
{
    Json a = Json::array();
    for (const Gradient::Key& k : gradient.keys()) a.push_back({k.t, k.color.r, k.color.g, k.color.b, k.color.a});
    return a;
}

namespace {
/// Reads `count` numbers; false if they aren't that.
bool numbers(const Json& j, size_t count, float* out)
{
    if (!j.is_array() || j.size() < count) return false;
    for (size_t i = 0; i < count; ++i) {
        if (!j[i].is_number()) return false;
        out[i] = j[i].get<float>();
    }
    return true;
}
} // namespace

void detail::fromJson(const Json& j, Curve& curve)
{
    if (j.is_number()) curve = Curve(j.get<float>());
    if (!j.is_array()) return;
    std::vector<Curve::Key> keys;
    for (const Json& k : j)
        if (float v[2]; numbers(k, 2, v)) keys.push_back({v[0], v[1]});
    if (!keys.empty()) curve = Curve(std::move(keys));
}

void detail::fromJson(const Json& j, Gradient& gradient)
{
    float v[5];
    if (numbers(j, 3, v)) { // (one colour, perhaps without an opacity)
        gradient = Gradient(glm::vec4(v[0], v[1], v[2], j.size() > 3 && j[3].is_number() ? j[3].get<float>() : 1.0f));
        return;
    }
    if (!j.is_array()) return;
    std::vector<Gradient::Key> keys;
    for (const Json& k : j)
        if (numbers(k, 5, v)) keys.push_back({v[0], {v[1], v[2], v[3], v[4]}});
    if (!keys.empty()) gradient = Gradient(std::move(keys));
}

Scene& detail::openScene() { return Engine::get().scene(); }

std::vector<FieldChoice> childChoices(const GameObject& root)
{
    std::vector<const GameObject*> found;
    std::function<void(const Transform&)> walk = [&](const Transform& t) {
        for (const Transform* c : t.children()) {
            found.push_back(&c->gameObject());
            walk(*c);
        }
    };
    walk(root.transform());
    return detail::namesOf(found);
}

TypeRegistry& TypeRegistry::get()
{
    static TypeRegistry registry;
    return registry;
}

TypeInfo* TypeRegistry::resolve(Entry& e)
{
    if (!e.built) {
        e.built = true;
        e.build(e.info);
    }
    return &e.info;
}

const TypeInfo* TypeRegistry::find(const std::string& name)
{
    auto it = m_byName.find(name);
    return it == m_byName.end() ? nullptr : resolve(*it->second);
}

const TypeInfo* TypeRegistry::find(std::type_index type)
{
    auto it = m_byType.find(type);
    return it == m_byType.end() ? nullptr : resolve(*it->second);
}

const TypeInfo* TypeRegistry::of(const Component& c) { return find(std::type_index(typeid(c))); }
const TypeInfo* TypeRegistry::of(const GameObject& o) { return find(std::type_index(typeid(o))); }

int TypeRegistry::beginModule() { return m_module = ++m_modules; }

void TypeRegistry::removeModule(int module)
{
    ++m_version;
    for (auto& e : m_entries)
        if (e->info.module == module) m_removed.push_back(std::move(e));
    std::erase(m_entries, nullptr);
    m_byName.clear();
    m_byType.clear();
    for (const auto& e : m_entries) { // (in order: the latest of a name wins, as when they were added)
        m_byName[e->info.name] = e.get();
        m_byType.insert_or_assign(e->info.type, e.get());
    }
}

std::vector<const TypeInfo*> TypeRegistry::all(bool components)
{
    std::vector<const TypeInfo*> out;
    for (auto& e : m_entries) {
        if (m_byName[e->info.name] != e.get()) continue; // replaced by a later one of the same name
        if (e->info.isComponent == components && !e->info.isData) out.push_back(resolve(*e));
    }
    std::sort(out.begin(), out.end(), [](const TypeInfo* a, const TypeInfo* b) {
        return a->category != b->category ? a->category < b->category : a->name < b->name;
    });
    return out;
}

std::vector<const TypeInfo*> TypeRegistry::assetTypes()
{
    std::vector<const TypeInfo*> out;
    for (auto& e : m_entries)
        if (m_byName[e->info.name] == e.get() && !resolve(*e)->asset.extension.empty()) out.push_back(&e->info);
    std::sort(out.begin(), out.end(), [](const TypeInfo* a, const TypeInfo* b) {
        return a->category != b->category ? a->category < b->category : a->asset.title < b->asset.title;
    });
    return out;
}

std::vector<const TypeInfo*> TypeRegistry::kindsOf(std::type_index base)
{
    std::vector<const TypeInfo*> out;
    for (auto& e : m_entries)
        if (m_byName[e->info.name] == e.get() && resolve(*e)->base == base) out.push_back(&e->info);
    std::sort(out.begin(), out.end(), [](const TypeInfo* a, const TypeInfo* b) {
        return a->category != b->category ? a->category < b->category : a->name < b->name;
    });
    return out;
}

const TypeInfo* TypeRegistry::ofAsset(const std::string& path)
{
    const size_t dot = path.find_last_of("./\\");
    if (dot == std::string::npos || path[dot] != '.') return nullptr;
    const std::string extension = path.substr(dot);
    // (From the newest: a game's type wins over one of the engine's with the same extension.)
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it)
        if (m_byName[(*it)->info.name] == it->get() && resolve(**it)->asset.extension == extension) return &(*it)->info;
    return nullptr;
}

// -----------------------------------------------------------------------------
// Scene types. Every other module registers its own (registerPhysicsTypes(),
// registerAudioTypes(), ...: declared in the module's header, defined at the end
// of its .cpp); the Engine calls them all, so scene doesn't include the modules
// above it.
// -----------------------------------------------------------------------------

void registerBuiltinTypes()
{
    static bool done = false;
    if (done) return;
    done = true;
    TypeRegistry& r = TypeRegistry::get();
    r.add<GameObject>("GameObject", [](TypeBuilder<GameObject>& t) { t.category("General"); });
    r.add<Camera>("Camera", [](TypeBuilder<Camera>& t) {
        t.category("Rendering");
        t.field("fovDegrees", &Camera::fovDegrees).range(10.0f, 140.0f);
        t.field("nearPlane", &Camera::nearPlane).range(0.01f, 10.0f).speed(0.01f);
        t.field("farPlane", &Camera::farPlane).range(10.0f, 20000.0f).speed(5.0f);
        t.field("priority", &Camera::priority);
    });
    r.add<DirectionalLight>("DirectionalLight", [](TypeBuilder<DirectionalLight>& t) {
        t.category("Rendering");
        t.field("color", &DirectionalLight::color).color();
        t.field("intensity", &DirectionalLight::intensity).range(0.0f, 20.0f);
        t.field("castShadows", &DirectionalLight::castShadows);
    });
    r.add<SpotLight>("SpotLight", [](TypeBuilder<SpotLight>& t) {
        t.category("Rendering");
        t.field("color", &SpotLight::color).color();
        t.field("intensity", &SpotLight::intensity).range(0.0f, 500.0f).speed(0.2f);
        t.field("range", &SpotLight::range).range(0.1f, 200.0f);
        t.field("innerAngle", &SpotLight::innerAngle).range(0.0f, 89.0f).tooltip("degrees from the axis: full brightness inside");
        t.field("outerAngle", &SpotLight::outerAngle).range(1.0f, 89.0f).tooltip("degrees from the axis: the cone's edge");
        t.field("cookie", &SpotLight::cookie).assets(".png .jpg .jpeg .tga").tooltip("mask projected across the beam (rgb multiplies the light; circle = outer angle)");
        t.field("chromaticAberration", &SpotLight::chromaticAberration).range(0.0f, 0.3f).speed(0.002f).tooltip("lens fringing: red edge outside, blue inside (0 = off)");
        t.field("castShadows", &SpotLight::castShadows);
        t.field("shadowBias", &SpotLight::shadowBias).range(0.0f, 0.2f).speed(0.001f);
        t.onChanged([](SpotLight& s) { s.reload(); });
    });
    r.add<AmbientProbe>("AmbientProbe", [](TypeBuilder<AmbientProbe>& t) {
        t.category("Rendering");
        t.field("size", &AmbientProbe::size).tooltip("full extents of the box (m, local axes): fit it to the inside of the room");
        t.field("offset", &AmbientProbe::offset).tooltip("the box's centre in local space (m)");
        t.field("tint", &AmbientProbe::tint).color().tooltip("colour of the room's light relative to outdoors");
        t.field("intensity", &AmbientProbe::intensity).range(0.0f, 2.0f).speed(0.01f).tooltip("brightness relative to the outdoor ambient light");
        t.field("fade", &AmbientProbe::fade).range(0.01f, 5.0f).speed(0.01f).tooltip("metres over which it blends to the outdoor ambient at the box's faces");
        t.field("roofDrop", &AmbientProbe::roofDrop).tooltip("pitched top: metres the top is lower at the -Z (x) and +Z (y) faces than at the ridge");
        t.field("roofRidge", &AmbientProbe::roofRidge).range(-1.0f, 1.0f).speed(0.01f).tooltip("where the ridge runs: -1 = the -Z face, 0 = the middle (gable), 1 = the +Z face");
        t.field("roofAcrossX", &AmbientProbe::roofAcrossX).tooltip("the roof slopes across local X instead of Z");
    });
    r.add<ReflectionProbe>("ReflectionProbe", [](TypeBuilder<ReflectionProbe>& t) {
        t.category("Rendering");
        t.field("size", &ReflectionProbe::size).tooltip("full extents of the box (m, local axes): fit it to the room's walls, floor and ceiling");
        t.field("offset", &ReflectionProbe::offset).tooltip("the box's centre in local space (m)");
        t.field("captureOffset", &ReflectionProbe::captureOffset).tooltip("where the scene is captured from, relative to the box's centre (m): keep it in open air");
        t.field("fade", &ReflectionProbe::fade).range(0.01f, 5.0f).speed(0.01f).tooltip("metres over which it blends to the sky reflection at the box's faces");
        t.field("intensity", &ReflectionProbe::intensity).range(0.0f, 4.0f).speed(0.01f).tooltip("brightness of the room in reflections and as fill light (1 = as captured)");
        t.field("diffuse", &ReflectionProbe::diffuse).range(0.0f, 1.0f).speed(0.01f).tooltip("how much of the fill light in the box is the room's own (0 = reflections only: the sky or an AmbientProbe lights it)");
        t.onChanged([](ReflectionProbe& p) { p.refresh(); });
    });
    // Model marker nodes (MeshComponents.hpp): PROBE = an AmbientProbe filling the marker's box.
    registerModelMarker("PROBE", [](ModelMarker& m) {
        auto& p = m.object.addComponent<AmbientProbe>(); // follows the object's scale itself
        p.size = m.bounds.extents() * 2.0f;
        p.offset = m.bounds.center();
        p.intensity = m.extra("intensity", p.intensity);
        p.fade = m.extra("fade", p.fade);
        if (const auto tint = m.extra("tint", std::vector<float>{}); tint.size() == 3) p.tint = glm::vec3(tint[0], tint[1], tint[2]);
        // In metres as modelled: the component's are before the object's scale, which holds the box's size here.
        const float scaleY = std::max(std::abs(m.object.transform().localScale().y), 1e-6f);
        if (const auto drop = m.extra("roofDrop", std::vector<float>{}); drop.size() == 2) p.roofDrop = glm::vec2(drop[0], drop[1]) / scaleY;
        p.roofRidge = m.extra("roofRidge", p.roofRidge);
        p.roofAcrossX = m.extra("roofAcrossX", p.roofAcrossX);
    });
    // REFLECTION = a ReflectionProbe filling the marker's box (extras: "fade", "intensity", "diffuse", "capture" = [x, y, z] from its centre).
    registerModelMarker("REFLECTION", [](ModelMarker& m) {
        auto& p = m.object.addComponent<ReflectionProbe>();
        p.size = m.bounds.extents() * 2.0f;
        p.offset = m.bounds.center();
        p.fade = m.extra("fade", p.fade);
        p.intensity = m.extra("intensity", p.intensity);
        p.diffuse = m.extra("diffuse", p.diffuse);
        if (const auto at = m.extra("capture", std::vector<float>{}); at.size() == 3) p.captureOffset = glm::vec3(at[0], at[1], at[2]);
    });
    r.add<PointLight>("PointLight", [](TypeBuilder<PointLight>& t) {
        t.category("Rendering");
        t.field("color", &PointLight::color).color();
        t.field("intensity", &PointLight::intensity).range(0.0f, 200.0f).speed(0.2f);
        t.field("range", &PointLight::range).range(0.1f, 100.0f);
        t.field("castShadows", &PointLight::castShadows);
        t.field("shadowBias", &PointLight::shadowBias).range(0.0f, 0.2f).speed(0.001f);
    });
    r.add<MeshRenderer>("MeshRenderer", [](TypeBuilder<MeshRenderer>& t) {
        t.category("Rendering");
        // (mesh and materials are set by code: ModelInstance, PrimitiveRenderer, game objects)
        t.field("static", &MeshRenderer::isStatic).tooltip("Never moves: batched on the GPU (static batching)");
        t.field("castShadows", &MeshRenderer::castShadows);
        t.field("visible", &MeshRenderer::visible);
        t.onChanged([](MeshRenderer& m) { m.refresh(); });
    });
    r.add<Spline>("Spline", [](TypeBuilder<Spline>& t) {
        t.category("World");
        // Points are edited in the viewport (select the object; Spline > Edit points).
        t.property("closed", FieldKind::Bool, [](const Spline& s) { return Json(s.closed()); },
                   [](Spline& s, const Json& j) { s.setClosed(j.is_boolean() && j.get<bool>()); })
            .tooltip("The last point joins back to the first (a loop: fences around a field, a race track)");
        t.property("points", FieldKind::Json, [](const Spline& s) { return s.pointsJson(); },
                   [](Spline& s, const Json& j) { s.setPointsJson(j); })
            .hidden();
    });
    r.add<DecalProjector>("DecalProjector", [](TypeBuilder<DecalProjector>& t) {
        t.category("Rendering");
        // (the box is the transform: projects along -Z, scale = width, height, depth)
        t.field("albedo", &DecalProjector::albedo).assets(".png .jpg .jpeg .tga").tooltip("rgb colour, a = opacity (sRGB)");
        t.field("normal", &DecalProjector::normal).assets(".png .jpg .jpeg .tga").tooltip("tangent-space normal map (linear)");
        t.field("mask", &DecalProjector::mask).assets(".png .jpg .jpeg .tga").tooltip("G = roughness, B = metallic, A = opacity (linear)");
        t.field("height", &DecalProjector::height).assets(".png .jpg .jpeg .tga")
            .tooltip("parallax height map: R = 1 the surface, 0 parallaxDepth below (linear: name it *_height)");
        t.field("parallaxDepth", &DecalProjector::parallaxDepth).range(0.0f, 1.0f).speed(0.001f)
            .tooltip("metres the height map's black lies below the surface (0 = flat); keep the box deeper");
        t.field("parallaxShadow", &DecalProjector::parallaxShadow).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("how much the relief shades itself from the sun");
        t.field("color", &DecalProjector::color).color().tooltip("tint; alpha = overall opacity");
        t.enumField("blend", &DecalProjector::blend, {"Normal", "Multiply"});
        t.field("albedoOpacity", &DecalProjector::albedoOpacity).range(0.0f, 1.0f).speed(0.01f);
        t.field("normalOpacity", &DecalProjector::normalOpacity).range(0.0f, 1.0f).speed(0.01f);
        t.field("normalStrength", &DecalProjector::normalStrength).range(0.0f, 4.0f).speed(0.01f);
        t.field("flatten", &DecalProjector::flatten).range(0.0f, 1.0f).speed(0.01f).tooltip("smooths out the surface's own bumps (water)");
        t.field("roughness", &DecalProjector::roughness).range(0.0f, 1.0f).speed(0.01f);
        t.field("roughnessOpacity", &DecalProjector::roughnessOpacity).range(0.0f, 1.0f).speed(0.01f);
        t.field("metallic", &DecalProjector::metallic).range(0.0f, 1.0f).speed(0.01f);
        t.field("metallicOpacity", &DecalProjector::metallicOpacity).range(0.0f, 1.0f).speed(0.01f);
        t.field("angleFadeStart", &DecalProjector::angleFadeStart).range(0.0f, 180.0f).tooltip("degrees from the box's +Z");
        t.field("angleFadeEnd", &DecalProjector::angleFadeEnd).range(0.0f, 180.0f);
        t.field("depthFade", &DecalProjector::depthFade).range(0.0f, 1.0f).speed(0.01f);
        t.field("drawDistance", &DecalProjector::drawDistance).range(1.0f, 2000.0f).speed(1.0f);
        t.field("sortOrder", &DecalProjector::sortOrder).tooltip("higher draws on top");
        t.field("layers", &DecalProjector::layers).tooltip("bit mask: 1 = world, 2 = characters");
        t.onChanged([](DecalProjector& d) { d.reload(); });
    });
    r.add<ModelInstance>("ModelInstance", [](TypeBuilder<ModelInstance>& t) {
        t.category("Rendering");
        t.field("path", &ModelInstance::path).assets(".gltf .glb");
        t.field("staticColliders", &ModelInstance::staticColliders).tooltip("Exact mesh colliders on every node");
        t.field("hiddenNodes", &ModelInstance::hiddenNodes).list(",").choicesOf<ModelInstance>(ModelInstance::nodeChoices, true).tooltip("Parts of the model to leave out, e.g. Door");
        t.field("animation", &ModelInstance::animation).choicesOf<ModelInstance>(ModelInstance::clipChoices, true).tooltip("Animated models: the clip to loop (empty = the first)");
        t.field("markers", &ModelInstance::markers).tooltip("Nodes named SNAP_*, BOX_*, EXCL_* become snap points, placement boxes, foliage exclusions");
        t.onChanged([](ModelInstance& m) { m.rebuild(); });
    });
    r.add<PrefabInstance>("PrefabInstance", [](TypeBuilder<PrefabInstance>& t) {
        t.category("Scene");
        t.field("prefab", &PrefabInstance::prefab).assets(".prefab").tooltip("the prefab this object was made from");
        t.field("saveInGame", &PrefabInstance::saveInGame).tooltip("spawned while playing: save games recreate it");
    });
    r.add<PrimitiveRenderer>("PrimitiveRenderer", [](TypeBuilder<PrimitiveRenderer>& t) {
        t.category("Rendering");
        t.enumField("shape", &PrimitiveRenderer::shape, {"Cube", "Sphere", "Cylinder", "Plane"});
        t.field("size", &PrimitiveRenderer::size).range(0.01f, 1000.0f);
        t.field("color", &PrimitiveRenderer::color).color();
        t.field("roughness", &PrimitiveRenderer::roughness).range(0.0f, 1.0f).speed(0.01f);
        t.field("metallic", &PrimitiveRenderer::metallic).range(0.0f, 1.0f).speed(0.01f);
        t.field("texture", &PrimitiveRenderer::texture).assets(".png .jpg .jpeg .tga");
        t.field("uvScale", &PrimitiveRenderer::uvScale);
        t.field("castShadows", &PrimitiveRenderer::castShadows);
        t.field("static", &PrimitiveRenderer::isStatic).tooltip("Never moves: batched on the GPU");
        t.onChanged([](PrimitiveRenderer& p) { p.rebuild(); });
    });
}

} // namespace ve
