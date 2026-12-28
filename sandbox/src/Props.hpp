#pragma once

// =============================================================================
// Gameplay props for the test scene: campfire, torches, collectible
// "sunstones", the water plane, and the HUD.
// =============================================================================

#include <ve/scene/GameObject.hpp>
#include <ve/scene/ObjectRef.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/ui/Gui.hpp>
#include <ve/world/Foliage.hpp>

#include "Inventory.hpp"

#include <memory>
#include <set>
#include <functional>
#include <string>
#include <vector>

namespace ve {
class Terrain;
class Renderer;
class Material;
class Mesh;
class PointLight;
class AudioClip;
} // namespace ve
namespace vfx {
class Fire;
class ParticleEmitter;
class Weather;
class DayNightCycle;
} // namespace vfx

namespace savanna {

class Player;

// Shared game state (a real game would have an inventory system).
struct GameState {
    int collected = 0;
    int total = 0;
    Inventory inventory; // wood, berries, sunstones... (Inventory.hpp)
    float messageTimer = 0.0f;
    std::string message;
};
GameState& gameState();
// A short message in the HUD's prompt pill ("Game saved", "Sunstone collected!").
void notify(const std::string& text, float seconds = 2.5f);

// The shared vertex-coloured prop material (set once the prop library exists;
// a plain one is created on first use otherwise, e.g. in another game).
void setPropMaterial(std::shared_ptr<ve::Material> material);
std::shared_ptr<ve::Material> propMaterial();

// All of the classes below are registered for the editor / scene files
// (VE_REGISTER_TYPE in Props.cpp) and default constructible.

// Fire pit: flickering shadow-casting point light, flames, smoke, sparks and
// a looping 3D crackle sound.
class Campfire : public ve::GameObject {
public:
    Campfire() : GameObject("Campfire") {}
    void start() override;
    void update(float dt) override;
    void onDestroy() override;
    float baseIntensity = 22.0f;
    // Every started campfire (standing in one hurts: Player), so nobody has
    // to search the scene for them each frame. Resolve each with get(scene).
    static const std::vector<ve::ObjectRef<Campfire>>& all();

private:
    std::shared_ptr<ve::Material> m_material;
    // On child objects the editor can delete.
    ve::ComponentRef<ve::PointLight> m_light;
    ve::ComponentRef<vfx::Fire> m_fire;
};

// Wooden pole with a small flame and a shadow-casting point light.
class Torch : public ve::GameObject {
public:
    Torch() : GameObject("Torch") {}
    float intensity = 7.0f;
    void start() override;
    void update(float dt) override;

private:
    std::shared_ptr<ve::Material> m_material;
    // On child objects the editor can delete.
    ve::ComponentRef<ve::PointLight> m_light;
    ve::ComponentRef<vfx::Fire> m_fire;
};

// Glowing stone that bobs and spins; press E near it to pick it up.
class Sunstone : public ve::GameObject {
public:
    Sunstone() : GameObject("Sunstone") { tag = "collectible"; }
    void start() override;
    void update(float dt) override;
    void onDestroy() override;
    void collect();
    static int remaining(const ve::Scene& scene); // uncollected stones in the scene

private:
    std::shared_ptr<ve::AudioClip> m_sound;
    ve::ObjectRef<> m_visual; // a child: the editor can delete it
    glm::vec3 m_base{0.0f};
    float m_t = 0.0f;
};

// Woven reed fence panel: alpha-tested (cutout) material whose shadow has
// holes too, plus a thin static collider.
class ReedScreen : public ve::GameObject {
public:
    ReedScreen() : GameObject("Reed screen") {}
    void start() override;
};

/// Where the player starts, facing the marker's forward (-Z): when the level loads, on Play in the editor,
/// and on going back to the game (F2) after opening another scene or moving the marker (EditorStart).
/// One per scene; with several the first counts.
class PlayerStart : public ve::GameObject {
public:
    PlayerStart() : GameObject("PlayerStart") {}

    /// Stand on the terrain under the marker, whatever its height. Off: at the marker's own height (a floor,
    /// a roof), but never below the terrain.
    bool onGround = true;

    /// Where the player's feet go (world space, m). @param terrain the level's, null = none (the marker's height)
    glm::vec3 feet(const ve::Terrain* terrain) const;
    /// The way the player faces: rotation about Y in radians, as Player::teleport takes it.
    float yaw() const;
};

/// Puts the player at the level's PlayerStart when the editor hands over to the game: always on Play; on F2
/// only if the marker is elsewhere than when the player last started from it (another scene was opened, the
/// marker was moved), or the player is under the terrain. Otherwise F2 goes on where the player stood.
/// Spawned by code with the level (main.cpp).
class EditorStart : public ve::GameObject {
public:
    EditorStart();
    void start() override;
    void update(float dt) override;

private:
    void place(bool always); // (not always: only if the marker or the ground changed)
    glm::vec3 m_feet{0.0f};  // where the marker last put the player
    float m_yaw = 0.0f;
    bool m_editing = false;  // in Edit mode last frame, or the player isn't placed yet since
};

// A scene's own look: put one in a scene file and Savanna applies it when the
// level is set up (main.cpp, setUpLevel): fog, bloom, grading and depth of
// field of the effect passes, which are otherwise set in code, and whether
// the game's own furniture (the camp's lantern, loose stones and sticks, the
// HUD) appears. For scenes that are something to look at rather than to play
// (scenes/showcase.json). A level without one gets the passes back as they were
// before (main.cpp, `remember`).
class SceneLook : public ve::GameObject {
public:
    SceneLook() : GameObject("SceneLook") {}

    bool gameProps = true;      ///< the camp lantern and the stones / sticks to pick up
    bool hud = true;            ///< hotbar, clock, health, the name under the crosshair
    float fogDensity = 0.005f;  ///< vfx::VolumetricFogPass::density (per metre at fogBaseHeight)
    float fogHeightFalloff = 0.06f;
    float fogBaseHeight = 0.0f;
    glm::vec3 fogTint{1.0f, 0.97f, 0.92f}; ///< vfx::VolumetricFogPass::albedo: the haze's own colour (linear RGB)
    float fogDistance = 0.0f;  ///< vfx::VolumetricFogPass::surfaceDistance: how far the haze over the land still grows (m); 0 = the pass's 900 m
    float sunShafts = 0.4f;
    bool clouds = true;         ///< vfx::AtmospherePass::clouds (off: a clear sky, graded by the haze alone)
    float cloudScale = 0.0f;    ///< vfx::AtmospherePass::baseScale: metres per cloud noise tile (smaller = more, smaller clouds); 0 = the pass's own
    float cloudDetail = -1.0f;  ///< vfx::AtmospherePass::detailStrength: how ragged the cloud edges are (0..1); < 0 = the pass's own
    glm::vec2 cloudOffset{0.0f}; ///< vfx::AtmospherePass::cloudOffset: which clouds the sky starts with (m)
    float sunClearing = 0.0f; ///< vfx::AtmospherePass::sunClearing: degrees around the sun's disc that clouds draw back from; 0 = none
    float cloudWisps = 0.0f; ///< vfx::AtmospherePass::cloudWisps: 0 = crisp clouds .. 1 = frayed ones
    float haze = 1.5f;          ///< vfx::AtmospherePass::haze (dust in the air: whiter horizon, bigger sun glow). A vfx::Weather in the scene sets the pass's haze from its own presets every frame: this then has no effect
    float multipleScattering = 1.0f; ///< vfx::AtmospherePass::multipleScattering: light the air scatters more than once (1 = the pass's own: a bright, milky sky; 0 = none: a deeper blue above a pale horizon, and less fill light from the sky)
    float sunDiskSize = 1.0f;   ///< vfx::AtmospherePass::sunDiskSize: the sun's disc in the sky, times its real size (0.27 degrees of radius). Only how it looks: light and shadows stay as they are
    float sunDiskBrightness = 40.0f; ///< vfx::AtmospherePass::sunDiskBrightness: multiplier on the disc's radiance (a lower one lets a big disc keep its colour)
    float bloom = 0.05f;        ///< vfx::BloomPass::intensity
    bool grading = false;       ///< vfx::ColorGradingPass on, with the settings below
    int tonemapper = 2;         ///< ColorGradingSettings::Tonemapper (0 ACES fitted, 1 ACES Hill, 2 AgX, 3 filmic, 4 Reinhard, 5 Khronos neutral, 6 none: the frame is the scene-linear value clipped at 1, to measure light, 8 Gran Turismo 7). A `viewLut` goes before it
    /// Asset path of a view LUT (ColorGradingSettings::viewLut, written by tools/blender/view_lut.py): the display
    /// transform of Blender in place of `tonemapper`, so a colour shows as it does there. Its look carries the
    /// contrast: leave `contrast` at 1. Empty = none; a file that isn't there falls back to `tonemapper`.
    std::string viewLut;
    float exposureEV = 0.0f;
    float contrast = 1.0f;
    float saturation = 1.0f;
    float vibrance = 0.0f;
    float temperature = 0.0f;   ///< -100 (cool) .. 100 (warm)
    bool depthOfField = false;  ///< vfx::DepthOfFieldPass on (auto focus)
    float aperture = 2.0f;
    float giIntensity = 1.0f;   ///< vfx::ScreenSpaceGIPass::intensity
    float contactShadows = 1.0f; ///< vfx::ContactShadowsPass::strength: the sun's small shadows from the depth buffer (0 = none, 1 = full)
    float ambient = 1.0f;       ///< vfx::AtmospherePass::ambientScale: multiplier on the fill light from the sky and the ground
    float groundBounce = 3.14159265f; ///< vfx::AtmospherePass::groundBounce: sunlight the ground bounces into the fill light (1 = physical for a sun light as bright as the sky's sun, pi = the pass's default)
    glm::vec3 groundAlbedo{0.3f, 0.25f, 0.18f}; ///< vfx::AtmospherePass::groundAlbedo: the colour of the scene's ground as the fill light from below sees it (linear RGB; the default is the pass's own, a dry yellow grey)
    glm::vec3 sunTint{1.0f};    ///< vfx::AtmospherePass::sunTint: multiplies the sun's colour on everything it lights, not the sky's (1, 1, 1 = as the clean air of the sky model leaves it)

    void apply(ve::Renderer& renderer) const; ///< Sets the passes (those that exist).
    /// The passes' values as they are now, as a function that puts them back: call it before a level's look is
    /// applied, and the result when a level without one follows (the title's scene, then the world).
    static std::function<void(ve::Renderer&)> remember(ve::Renderer& renderer);
};


} // namespace savanna
