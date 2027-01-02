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

double toShown(FieldShown how, double v)
{
    switch (how) {
    case FieldShown::AsStored: break;
    case FieldShown::Degrees: return glm::degrees(v);
    case FieldShown::Size: return v > 0.0 ? 1.0 / v : 0.0;
    case FieldShown::Slope: return glm::degrees(std::acos(std::clamp(1.0 - v, -1.0, 1.0)));
    }
    return v;
}

double toStored(FieldShown how, double v)
{
    switch (how) {
    case FieldShown::AsStored: break;
    case FieldShown::Degrees: return glm::radians(v);
    case FieldShown::Size: return v > 0.0 ? 1.0 / v : 0.0;
    case FieldShown::Slope: return 1.0 - std::cos(glm::radians(v));
    }
    return v;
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

std::vector<const TypeInfo*> TypeRegistry::allKinds()
{
    std::vector<const TypeInfo*> out;
    for (auto& e : m_entries)
        if (m_byName[e->info.name] == e.get() && resolve(*e)->base != std::type_index(typeid(void))) out.push_back(&e->info);
    std::sort(out.begin(), out.end(), [](const TypeInfo* a, const TypeInfo* b) {
        return a->category != b->category ? a->category < b->category : a->name < b->name;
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
    r.add<GameObject>("GameObject", [](TypeBuilder<GameObject>& t) {
        t.category("General").about("An empty object. Add components to give it a look and behavior.");
    });
    r.add<Camera>("Camera", [](TypeBuilder<Camera>& t) {
        t.category("Rendering").about("What the game is seen through. The active camera with the highest priority is used.");
        t.field("fovDegrees", &Camera::fovDegrees).label("Field of view").unit("°").range(10.0f, 140.0f)
            .tooltip("How much the camera sees from top to bottom. Lower values zoom in.");
        t.field("nearPlane", &Camera::nearPlane).label("Near distance").unit("m").range(0.01f, 10.0f).speed(0.01f)
            .tooltip("Anything closer than this isn't drawn. Raise it if distant surfaces flicker.");
        t.field("farPlane", &Camera::farPlane).label("Draw distance").unit("m").range(10.0f, 20000.0f).speed(5.0f)
            .tooltip("Anything farther away than this isn't drawn.");
        t.field("priority", &Camera::priority).tooltip("The active camera with the highest number is the one the game shows.");
    });
    r.add<DirectionalLight>("DirectionalLight", [](TypeBuilder<DirectionalLight>& t) {
        t.category("Rendering").about("The sun or the moon: light from one direction over the whole scene. Turn the object to aim it.");
        t.field("color", &DirectionalLight::color).color().tooltip("Color of the light.");
        t.field("intensity", &DirectionalLight::intensity).label("Brightness").range(0.0f, 20.0f)
            .tooltip("How bright the light is. The sun is about 3, the moon about 0.05. 0 turns it off.");
        t.field("castShadows", &DirectionalLight::castShadows).tooltip("Objects block this light. Only the brightest lights of this kind get shadows.");
    });
    r.add<SpotLight>("SpotLight", [](TypeBuilder<SpotLight>& t) {
        t.category("Rendering").about("A light that shines in a cone: flashlights, headlights, stage and street lamps.");
        t.field("color", &SpotLight::color).color().tooltip("Color of the light.");
        t.field("intensity", &SpotLight::intensity).label("Brightness").range(0.0f, 500.0f).speed(0.2f)
            .tooltip("How bright the light is. A new light has 30, a car's headlight about 60. 0 turns it off.");
        t.field("range", &SpotLight::range).unit("m").range(0.1f, 200.0f).tooltip("How far the light reaches. It fades to nothing at this distance.");
        t.field("innerAngle", &SpotLight::innerAngle).header("Shape").unit("°").range(0.0f, 89.0f)
            .tooltip("The beam has its full brightness up to this angle from its center line.");
        t.field("outerAngle", &SpotLight::outerAngle).unit("°").range(1.0f, 89.0f)
            .tooltip("The beam ends at this angle from its center line. The gap to the inner angle is its soft edge.");
        t.field("cookie", &SpotLight::cookie).header("Appearance").label("Beam image").assets(".png .jpg .jpeg .tga")
            .tooltip("An image projected through the beam, such as rings or smudges. Its colors multiply the light. Empty is a clean beam.");
        t.field("chromaticAberration", &SpotLight::chromaticAberration).label("Color fringes").range(0.0f, 0.3f).speed(0.002f)
            .tooltip("Splits the colors at the beam's edge, red outside and blue inside, like a cheap lens. 0 turns it off.");
        t.field("castShadows", &SpotLight::castShadows).header("Shadows")
            .tooltip("Objects block this light. Without ray tracing, only the lights closest to the camera get shadows.");
        t.field("shadowBias", &SpotLight::shadowBias).range(0.0f, 0.2f).speed(0.001f)
            .tooltip("Raise it if lit surfaces show dark stripes, lower it if shadows come loose from objects. A share of the range. Not used with ray tracing.");
        t.onChanged([](SpotLight& s) { s.reload(); });
    });
    r.add<AmbientProbe>("AmbientProbe", [](TypeBuilder<AmbientProbe>& t) {
        t.category("Rendering").about("Sets the fill light inside a room or cave, so that it isn't lit as if it stood under the open sky.");
        t.field("size", &AmbientProbe::size).unit("m").tooltip("Width, height and depth of the box in meters. Fit it to the inside of the room.");
        t.field("offset", &AmbientProbe::offset).unit("m").tooltip("Moves the center of the box away from the object, in meters along the object's axes.");
        t.field("tint", &AmbientProbe::tint).color().tooltip("Color of the light in the room, compared with the light outdoors.");
        t.field("intensity", &AmbientProbe::intensity).label("Brightness").range(0.0f, 2.0f).speed(0.01f)
            .tooltip("Fill light in the room compared with outdoors. 0 is pitch dark, 1 is as bright as outside.");
        t.field("fade", &AmbientProbe::fade).label("Fade distance").unit("m").range(0.01f, 5.0f).speed(0.01f)
            .tooltip("How gradually the light changes to the outdoor light at the sides of the box. Keep it small under a sloped roof.");
        t.field("roofDrop", &AmbientProbe::roofDrop).header("Roof").unit("m")
            .tooltip("How much lower the top of the box is at its -Z side (first number) and +Z side (second) than at the ridge. 0, 0 is a flat top.");
        t.field("roofRidge", &AmbientProbe::roofRidge).label("Ridge position").range(-1.0f, 1.0f).speed(0.01f)
            .tooltip("Where the ridge is between the -Z side (-1) and the +Z side (1) of the box. 0 is in the middle.");
        t.field("roofAcrossX", &AmbientProbe::roofAcrossX).label("Slope along X").tooltip("The roof slopes along the box's X axis instead of its Z axis.");
    });
    r.add<ReflectionProbe>("ReflectionProbe", [](TypeBuilder<ReflectionProbe>& t) {
        t.category("Rendering").about("Lets glass, metal and wet floors in a room reflect that room instead of the sky.");
        t.field("size", &ReflectionProbe::size).unit("m").tooltip("Width, height and depth of the box in meters. Fit it to the room's walls, floor and ceiling.");
        t.field("offset", &ReflectionProbe::offset).unit("m").tooltip("Moves the center of the box away from the object, in meters along the object's axes.");
        t.field("captureOffset", &ReflectionProbe::captureOffset).label("Capture point").unit("m")
            .tooltip("Where the room is captured from, in meters from the center of the box. Keep it in open air, not inside furniture.");
        t.field("fade", &ReflectionProbe::fade).label("Fade distance").unit("m").range(0.01f, 5.0f).speed(0.01f)
            .tooltip("How gradually the room's reflection changes to the sky's at the sides of the box.");
        t.field("intensity", &ReflectionProbe::intensity).header("Appearance").label("Brightness").range(0.0f, 4.0f).speed(0.01f)
            .tooltip("How bright the room is in reflections and as fill light. 1 is as captured.");
        t.field("diffuse", &ReflectionProbe::diffuse).label("Fill light").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much of the fill light in the box comes from the room itself. 0 gives reflections only.");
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
        t.category("Rendering").about("A light that shines in all directions: bulbs, lanterns, campfires.");
        t.field("color", &PointLight::color).color().tooltip("Color of the light.");
        t.field("intensity", &PointLight::intensity).label("Brightness").range(0.0f, 200.0f).speed(0.2f)
            .tooltip("How bright the light is. A new light has 10. 0 turns it off.");
        t.field("range", &PointLight::range).unit("m").range(0.1f, 100.0f).tooltip("How far the light reaches. It fades to nothing at this distance.");
        t.field("castShadows", &PointLight::castShadows).tooltip("Objects block this light. Without ray tracing, only the lights closest to the camera get shadows.");
        t.field("shadowBias", &PointLight::shadowBias).range(0.0f, 0.2f).speed(0.001f)
            .tooltip("Raise it if lit surfaces show dark stripes, lower it if shadows come loose from objects. A share of the range. Not used with ray tracing.");
    });
    r.add<MeshRenderer>("MeshRenderer", [](TypeBuilder<MeshRenderer>& t) {
        t.category("Rendering").about("Draws a mesh that game code or a model provides.");
        // (mesh and materials are set by code: ModelInstance, PrimitiveRenderer, game objects)
        t.field("visible", &MeshRenderer::visible).tooltip("Draws the mesh. Off hides it while the object's other components keep working.");
        t.field("castShadows", &MeshRenderer::castShadows).tooltip("The mesh blocks light.");
        t.field("static", &MeshRenderer::isStatic).tooltip("For things that stay where they are, such as buildings. They draw faster, but moving them costs more.");
        t.onChanged([](MeshRenderer& m) { m.refresh(); });
    });
    r.add<Spline>("Spline", [](TypeBuilder<Spline>& t) {
        t.category("World").about("A curved line through points that other components follow, such as roads, rivers and fences.");
        // Points are edited in the viewport (select the object; Spline > Edit points).
        t.property("closed", FieldKind::Bool, [](const Spline& s) { return Json(s.closed()); },
                   [](Spline& s, const Json& j) { s.setClosed(j.is_boolean() && j.get<bool>()); })
            .label("Closed loop")
            .tooltip("Joins the last point to the first, for a race track or a fence around a field.");
        t.property("points", FieldKind::Json, [](const Spline& s) { return s.pointsJson(); },
                   [](Spline& s, const Json& j) { s.setPointsJson(j); })
            .hidden();
    });
    r.add<DecalProjector>("DecalProjector", [](TypeBuilder<DecalProjector>& t) {
        t.category("Rendering").title("Decal")
            .about("Projects an image onto the surfaces inside its box: cracks, puddles, dirt, painted signs. The object's scale is its size.");
        // (the box is the transform: projects along -Z, scale = width, height, depth)
        t.field("albedo", &DecalProjector::albedo).label("Color texture").assets(".png .jpg .jpeg .tga").tooltip("The image to project. Its alpha is the decal's opacity.");
        t.field("color", &DecalProjector::color).label("Tint").color().tooltip("Multiplies the color texture. Alpha is the opacity of the whole decal.");
        t.enumField("blend", &DecalProjector::blend, {"Normal", "Multiply"}).label("Blend mode")
            .tooltip("Normal covers the surface's color. Multiply darkens it, for dirt, soot and wet patches.");
        t.field("albedoOpacity", &DecalProjector::albedoOpacity).label("Color opacity").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much the decal changes the surface's color. 0 leaves the color alone.");
        t.field("mask", &DecalProjector::mask).label("Mask texture").assets(".png .jpg .jpeg .tga")
            .tooltip("Alpha is opacity. Green multiplies the roughness and blue the metallic value. End the file's name in _mask.");
        t.field("roughness", &DecalProjector::roughness).header("Surface").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("0 is smooth and shiny, 1 is dull. Shows only where the roughness opacity is above 0.");
        t.field("roughnessOpacity", &DecalProjector::roughnessOpacity).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much the decal's roughness replaces the surface's. 0 keeps the surface's own.");
        t.field("metallic", &DecalProjector::metallic).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("0 is not metal, 1 is bare metal. Shows only where the metallic opacity is above 0.");
        t.field("metallicOpacity", &DecalProjector::metallicOpacity).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much the decal's metallic value replaces the surface's. 0 keeps the surface's own.");
        t.field("normal", &DecalProjector::normal).header("Relief").label("Normal map").assets(".png .jpg .jpeg .tga")
            .tooltip("Adds small bumps to the lighting. End the file's name in _normal.");
        t.field("normalStrength", &DecalProjector::normalStrength).range(0.0f, 4.0f).speed(0.01f)
            .tooltip("How deep the normal map's bumps look. 0 is flat, 1 is as made.");
        t.field("normalOpacity", &DecalProjector::normalOpacity).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much the normal map replaces the surface's own bumps. 0 keeps the surface's.");
        t.field("flatten", &DecalProjector::flatten).label("Smooth surface").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("Smooths out the surface's own bumps. 1 is flat, for standing water.");
        t.field("height", &DecalProjector::height).label("Height map").assets(".png .jpg .jpeg .tga")
            .tooltip("Makes the decal look dug into the surface. White is the surface, black the deepest. End the file's name in _height.");
        t.field("parallaxDepth", &DecalProjector::parallaxDepth).label("Relief depth").unit("m").range(0.0f, 1.0f).speed(0.001f)
            .tooltip("How deep the height map's black looks. 0 turns it off. Cracks are 0.01 to 0.03, a pothole 0.1 to 0.2. Keep the box deeper.");
        t.field("parallaxShadow", &DecalProjector::parallaxShadow).label("Relief shadow").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much the height map's relief shades itself from the sun. 0 turns it off.");
        t.field("drawDistance", &DecalProjector::drawDistance).header("Distance").unit("m").range(1.0f, 2000.0f).speed(1.0f)
            .tooltip("The decal isn't drawn farther from the camera than this. It fades out over the last 15%.");
        t.field("angleFadeStart", &DecalProjector::angleFadeStart).unit("°").range(0.0f, 180.0f)
            .tooltip("Surfaces turned away from the decal by more than this start to fade, which keeps it from smearing down sides.");
        t.field("angleFadeEnd", &DecalProjector::angleFadeEnd).unit("°").range(0.0f, 180.0f)
            .tooltip("Surfaces turned away from the decal by more than this don't show it.");
        t.field("depthFade", &DecalProjector::depthFade).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("Fades the decal near the front and back of its box. The value is the share of the box's depth that fades.");
        t.field("sortOrder", &DecalProjector::sortOrder).header("Advanced", true).tooltip("Where decals overlap, the one with the higher number is on top.");
        t.field("layers", &DecalProjector::layers).label("Shown on").tooltip("What the decal appears on: 1 is the world, 2 is characters, 3 is both.");
        t.onChanged([](DecalProjector& d) { d.reload(); });
    });
    r.add<ModelInstance>("ModelInstance", [](TypeBuilder<ModelInstance>& t) {
        t.category("Rendering").title("Model").about("Places a 3D model from a file, with all its parts.");
        t.field("path", &ModelInstance::path).label("Model file").assets(".gltf .glb").tooltip("The model to show.");
        t.field("staticColliders", &ModelInstance::staticColliders).label("Exact collision")
            .tooltip("Makes every part solid in its exact shape. For buildings and other things that never move.");
        t.field("hiddenNodes", &ModelInstance::hiddenNodes).label("Hidden parts").list(",").choicesOf<ModelInstance>(ModelInstance::nodeChoices, true)
            .tooltip("Parts of the model to leave out, such as a door. They aren't solid either.");
        t.field("animation", &ModelInstance::animation).choicesOf<ModelInstance>(ModelInstance::clipChoices, true)
            .tooltip("The animation an animated model plays. Empty uses its first.");
        t.field("markers", &ModelInstance::markers).label("Use markers")
            .tooltip("Turns nodes named SNAP, BOX, EXCL, PROBE or REFLECTION into snap points, placement boxes, plant-free areas and probes.");
        t.onChanged([](ModelInstance& m) { m.rebuild(); });
    });
    r.add<PrefabInstance>("PrefabInstance", [](TypeBuilder<PrefabInstance>& t) {
        t.category("Scene").about("Links the object to the prefab it was made from, so that it follows changes to it.");
        t.field("prefab", &PrefabInstance::prefab).assets(".prefab").tooltip("The prefab this object was made from.");
        t.field("saveInGame", &PrefabInstance::saveInGame).label("Keep in saved games")
            .tooltip("If the object was made while playing, loading a saved game brings it back.");
    });
    r.add<PrimitiveRenderer>("PrimitiveRenderer", [](TypeBuilder<PrimitiveRenderer>& t) {
        t.category("Rendering").title("Basic shape").about("Draws a cube, sphere, cylinder or plane. Handy for blocking out a level.");
        t.enumField("shape", &PrimitiveRenderer::shape, {"Cube", "Sphere", "Cylinder", "Plane"}).tooltip("Which shape to draw.");
        t.field("size", &PrimitiveRenderer::size).unit("m").range(0.01f, 1000.0f)
            .tooltip("Width, height and depth in meters. Spheres and cylinders use X as the diameter, and cylinders Y as the height.");
        t.field("castShadows", &PrimitiveRenderer::castShadows).tooltip("The shape blocks light.");
        t.field("static", &PrimitiveRenderer::isStatic).tooltip("For things that stay where they are. They draw faster, but moving them costs more.");
        t.field("color", &PrimitiveRenderer::color).header("Appearance").color()
            .tooltip("Color of the surface. It multiplies the texture. Alpha doesn't make it transparent.");
        t.field("texture", &PrimitiveRenderer::texture).assets(".png .jpg .jpeg .tga").tooltip("An image on the surface. Empty is a plain color.");
        t.field("uvScale", &PrimitiveRenderer::uvScale).label("Texture repeats").tooltip("How many times the texture repeats in each direction.");
        t.field("roughness", &PrimitiveRenderer::roughness).range(0.0f, 1.0f).speed(0.01f).tooltip("0 is smooth like a mirror, 1 is completely dull.");
        t.field("metallic", &PrimitiveRenderer::metallic).range(0.0f, 1.0f).speed(0.01f).tooltip("0 for anything that isn't metal, 1 for bare metal.");
        t.onChanged([](PrimitiveRenderer& p) { p.rebuild(); });
    });
}

} // namespace ve
