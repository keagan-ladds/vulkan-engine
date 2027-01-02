#pragma once

// =============================================================================
// Built-in components the renderer understands. They are plain data: add
// them to a GameObject and the renderer picks them up automatically.
// =============================================================================

#include "ve/scene/GameObject.hpp"

#include <memory>
#include <string>
#include <vector>

namespace ve {

class Mesh;
class Material;
class Texture;
struct MeshLodChain;

/// The renderer draws from the active Camera with the highest priority.
class Camera : public Component {
public:
    float fovDegrees = 65.0f; ///< vertical field of view
    float nearPlane = 0.1f;  ///< Near clip distance in metres (> 0; larger = better depth precision).
    float farPlane = 3000.0f;  ///< Far clip distance in metres.
    int priority = 0;  ///< The active camera with the highest priority renders.
    /// Added to where it is drawn from, without moving its object (m, its own axes): shaking, recoil, sway.
    /// Not saved. Several things can use it: each adds its share and takes the same away again.
    glm::vec3 viewOffset{0.0f};
    glm::vec3 viewTurn{0.0f}; ///< The same for the way it looks: turned about its own x, y and z (radians, small).
};

/// Draws a Mesh. materials[i] is used by submeshes whose materialSlot == i.
///
/// Static renderers (isStatic, "static" in scene files and the editor): for
/// things that never move (buildings, huts, props). The renderer puts them
/// into GPU instance groups once (RendererSettings::staticBatching) instead
/// of gathering, culling and drawing each one every frame. Moving the object
/// (or a parent), setActive, destroy and removeComponent are noticed by
/// themselves (moving is fine, just not free: each move re-uploads the
/// instance). Changing mesh, materials, visible, castShadows, isStatic or
/// enabled of a static renderer from code needs refresh() afterwards (the
/// editor and scene files do that). A static renderer is drawn the normal
/// way while it is skinned or uses a transparent material.
///
/// Levels of detail (`lods`): a static renderer switches to coarser meshes as
/// it gets small on screen, crossfaded by dithering, on the GPU. Renderers
/// that aren't batched always draw `mesh`.
class MeshRenderer : public Component {
public:
    MeshRenderer() = default;
    /// A renderer for `m` with one material (slot 0).
    MeshRenderer(std::shared_ptr<Mesh> m, std::shared_ptr<Material> mat)
        : mesh(std::move(m))
    {
        if (mat) materials.push_back(std::move(mat));
    }
    /// A renderer for `m` with one material per slot (submesh materialSlot indexes `mats`).
    MeshRenderer(std::shared_ptr<Mesh> m, std::vector<std::shared_ptr<Material>> mats)
        : mesh(std::move(m)), materials(std::move(mats))
    {
    }

    /// The material for a submesh's `slot` (slot 0's when out of range; null if none).
    Material* material(uint32_t slot) const
    {
        if (materials.empty()) return nullptr;
        return materials[slot < materials.size() ? slot : 0].get();
    }

    std::shared_ptr<Mesh> mesh;  ///< What to draw (shared between renderers).
    std::vector<std::shared_ptr<Material>> materials;  ///< One per material slot; see material().
    bool castShadows = true;  ///< Draw into shadow maps.
    bool visible = true;  ///< Draw at all (unlike `enabled`, keeps the component's hooks running).
    bool isStatic = false; ///< never moves: batched on the GPU (see above)
    /// Coarser versions of `mesh` to draw when it is small on screen (null =
    /// none). Only static renderers use them; renderers batch together when
    /// they share the same chain object, so make one per mesh, not per
    /// renderer (Scene::instantiate uses the model's: Model::nodeRoles).
    std::shared_ptr<const MeshLodChain> lods;

    /// A static renderer's fields (or isStatic / enabled) changed: the renderer
    /// re-checks it next frame. Cheap; does nothing for non-static renderers.
    void refresh();
    void start() override { refresh(); } ///< (fields set after addComponent)

    // --- Engine internal (Scene, SceneGatherer) ---------------------------------------
    /// staticEntry() of a renderer that isn't batched.
    static constexpr uint32_t kNoStaticEntry = 0xFFFFFFFFu;
    uint32_t staticEntry() const { return m_staticEntry; } ///< batch entry (StaticBatcher), or kNoStaticEntry
    /// SceneGatherer: records the renderer's batch entry.
    void setStaticEntry(uint32_t entry) { m_staticEntry = entry; }
    /// SceneGatherer: last drawn frame's world matrix (motion vectors) and the
    /// gather that recorded it (0 = never drawn: there's no previous one).
    glm::mat4 prevWorld{1.0f};
    uint64_t prevWorldStamp = 0; ///< see prevWorld

private:
    friend class Scene;
    uint32_t m_staticEntry = kNoStaticEntry;
    uint32_t m_staticQueued = kNoStaticEntry; ///< index in Scene::StaticChanges::dirty
    bool m_staticKnown = false;               ///< counted in Scene::StaticChanges::known
};

/// Infinitely distant light (sun, moon). Shines along transform().forward().
/// The brightest `RendererSettings::maxShadowedDirectionalLights` shadowed
/// lights get cascaded shadow maps.
class DirectionalLight : public Component {
public:
    glm::vec3 color{1.0f, 0.96f, 0.9f};  ///< Linear RGB colour.
    float intensity = 3.0f;  ///< Illuminance multiplier (the sun: about 3; the moon: ~0.05).
    bool castShadows = true;  ///< Gets cascaded shadow maps (if among the brightest; see above).
};

/// Omni light with a finite range. The closest
/// `RendererSettings::maxShadowedPointLights` shadowed lights get cube shadow
/// maps; with ray-traced shadows (Renderer::rayTracedShadowsActive) every
/// shadowed light traces shadow rays instead, soft by `sourceRadius`.
class PointLight : public Component {
public:
    glm::vec3 color{1.0f, 0.7f, 0.4f};  ///< Linear RGB colour.
    float intensity = 10.0f;  ///< Brightness multiplier.
    float range = 10.0f;  ///< Metres; the light fades to zero at this distance.
    bool castShadows = false;  ///< Gets a cube shadow map (if among the closest; see above).
    float shadowBias = 0.02f; ///< in units of range (fraction)
    /// Radius of the glowing thing (m; e.g. a campfire's flames 0.3, a torch
    /// 0.06). Ray-traced shadows only: the bigger, the softer the shadows
    /// (sharp at the caster, blurring with distance). 0 = a point (hard).
    float sourceRadius = 0.1f;
};

/// The ambient light inside a box: a room, a hut, a cave mouth. Outdoor
/// ambient light assumes an open sky overhead, which indoors is wrong (blue
/// sky light and sky reflections on surfaces under a roof). Surfaces inside the
/// box (centred on the object, turning and scaling with it) get this instead,
/// the same from every direction: `tint` x `intensity` x the average of the
/// environment's sky and ground ambient (Environment), so it follows the time
/// of day and the weather by itself. It also replaces what they reflect.
/// Baked or screen-space occlusion still darkens corners, and sunlight, point
/// lights and global illumination add on top as everywhere else.
///
/// It is a stand-in for the light a room's openings let in, not a capture of
/// the room: nothing is rendered or baked for it. Where a ReflectionProbe's box
/// holds a surface too, the light that probe finds in the room takes its place
/// (ReflectionProbe::diffuse), once the probe is loaded and while it is among
/// the nearest: keep the two alike so that the change doesn't show. Fit the box to the inside
/// faces of the walls, floor and roof: a surface is inside by where it is and
/// which way it faces (the point half of `fade` along its normal is tested), so
/// a thin wall's inner face is in and its outer face is out. The kMaxAmbientProbes
/// boxes nearest the camera apply; where boxes overlap their light is averaged.
/// A model's marker node named PROBE becomes one (MeshComponents.hpp).
class AmbientProbe : public Component {
public:
    glm::vec3 size{4.0f, 3.0f, 4.0f};  ///< Full extents of the box in the object's local axes (m, before its scale).
    glm::vec3 offset{0.0f};  ///< The box's centre in the object's local space (m).
    glm::vec3 tint{1.0f, 0.93f, 0.84f};  ///< Colour of the light relative to outdoors (linear RGB): the room's surfaces tint what bounces around in it.
    float intensity = 0.45f;  ///< Brightness relative to the outdoor ambient light (0 = pitch dark, 1 = as bright as outside).
    /// Metres over which the light blends to the outdoor ambient across the
    /// box's faces (so floors and props at an open door don't show a hard
    /// line). Half of it is how far along its normal a surface is tested (see
    /// above): keep it small next to a pitched roof, or timbers close under the
    /// roof pick up some of the sky.
    float fade = 0.2f;
    /// A pitched top, to fit under a roof: metres the box's top is lower at
    /// its -Z face (x) and at its +Z face (y) than at the ridge, which stays at
    /// the box's full height. 0, 0 = a flat top.
    glm::vec2 roofDrop{0.0f};
    /// Where the ridge runs between the -Z face (-1) and the +Z face (1): 0 = in
    /// the middle (a gable roof), 1 or -1 = along one wall (a lean-to roof,
    /// falling to the other wall by that side's roofDrop).
    float roofRidge = 0.0f;
    bool roofAcrossX = false;  ///< The roof slopes across local X instead (ridge along Z; read "X" for "Z" above).
};

/// A box whose inside reflects its own surroundings: glass, metal, wet
/// floors and polished wood in a room mirror the window, the lamp and the far
/// wall, where without it they reflect the sky or an AmbientProbe's one
/// colour (docs/24-reflection-probes.md).
///
/// The engine captures a small cube map of the scene from the capture point
/// (once: what is captured is the surfaces, not their light) and keeps
/// lighting it with the current sun and sky, so the reflection follows the
/// time of day. Surfaces inside the box look their reflection up where the
/// reflected ray leaves the box, so fit the box to the room's walls, floor and
/// ceiling: the reflected window then sits where the window is. Only the
/// kMaxReflectionProbes boxes nearest the camera are kept
/// (RendererSettings::reflectionProbes); where boxes overlap they are
/// averaged. Things that move are not in the cube, and only shaders that
/// opted in are captured (the standard ones and the terrain;
/// ShaderDesc::probeCapture). The same cube lights the room (`diffuse`). Ray-traced and screen-space reflections, where
/// they have an answer, come first.
class ReflectionProbe : public Component {
public:
    glm::vec3 size{4.0f, 3.0f, 4.0f}; ///< Full extents of the box (m, in the object's axes): the room it stands for.
    glm::vec3 offset{0.0f};           ///< The box's centre (m, local).
    /// Where the scene is captured from, relative to the box's centre (m,
    /// local). Keep it in open air: a point inside furniture captures the
    /// inside of the furniture.
    glm::vec3 captureOffset{0.0f};
    float fade = 0.3f;      ///< Metres over which it blends to the sky reflection at the box's faces (and to the next box).
    float intensity = 1.0f; ///< Brightness of the room as the probe shows it, in reflections and as fill light (1 = as captured; 0 = off).
    /// How much of the fill (ambient) light in the box is the room's own: the
    /// light its walls, sun patches and lamps shed and the sky through its
    /// windows, different for a surface by the window and one across the room.
    /// 1 = all of it, in place of the sky's or an AmbientProbe's; 0 = the probe
    /// is for reflections only, and an AmbientProbe's hand-set light stays.
    float diffuse = 1.0f;

    /// Captures the surroundings again (after the room around it changed).
    void refresh() { ++m_revision; }
    /// Counts refresh() calls (the renderer captures again when it changes).
    uint32_t revision() const { return m_revision; }

private:
    uint32_t m_revision = 0;
};

/// A light that shines in a cone: torches, headlights, stage and street lamps.
/// It shines along transform().forward() (-Z), from the object's position, up
/// to `range` metres, fully bright within innerAngle of the axis and fading
/// to nothing at outerAngle. Otherwise a PointLight (colour, intensity,
/// range, shadows): it counts towards the point-light limits, and a shadowed
/// spot only renders the cube-map faces its cone touches.
///   auto& beam = car.addComponent<ve::SpotLight>();   // on a child placed at the lamp
///   beam.range = 40; beam.outerAngle = 28; beam.innerAngle = 18; beam.intensity = 60;
///
/// Optional extras for a less perfect beam (an old torch, a cheap lens):
///   beam.cookie = "textures/torch_cookie.png"; // mask projected across the cone
///   beam.chromaticAberration = 0.06f;           // red fringe outside, blue inside
class SpotLight : public PointLight {
public:
    SpotLight() { range = 20.0f; intensity = 30.0f; color = {1.0f, 0.95f, 0.85f}; }
    float innerAngle = 20.0f; ///< Degrees from the axis: full brightness inside.
    float outerAngle = 30.0f; ///< Degrees from the axis: the cone's edge (dark beyond). At most 89.
    /// Asset path of a mask ("cookie") projected across the beam: its RGB
    /// multiplies the light. The image's centre is the beam's axis and its
    /// inscribed circle reaches the outer angle; image up = the light's up
    /// (+Y). Rings, a dark spot from the bulb, smudges: an unfocused torch.
    /// Empty = keep whatever cookieTexture code set (none: a clean cone).
    /// Load it with the image's TextureSettings (use a *_mask name or a
    /// .texture file for linear data). Changing it from code: call reload().
    std::string cookie;
    std::shared_ptr<Texture> cookieTexture; ///< The loaded mask (set from code instead of `cookie` if you like); null = none.
    /// Lens colour fringing, 0..0.3: red spreads this fraction wider than
    /// green and blue this much narrower, so the cone's edge (and the
    /// cookie's rings) get a red outer and a blue inner fringe. 0 = off.
    float chromaticAberration = 0.0f;

    void start() override { reload(); } ///< (fields set after addComponent)
    /// Loads `cookie` if it changed since the last load (a cleared path drops the texture).
    void reload();

private:
    std::string m_loadedCookie; ///< the path cookieTexture came from
};

} // namespace ve
