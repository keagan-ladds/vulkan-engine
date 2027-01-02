#pragma once

// =============================================================================
// Water - a flat water plane at the object's height with a transparent shader:
// depth-based colour and soft shores (reads SceneDepth), sky reflections (the
// atmosphere's sky LUT) and rain ripples (the weather's wetness). From inside
// it the camera sees UnderwaterPass's fog, caustics and god rays.
// Ripples, foam and wakes show on it as on rivers and lakes, and things float in
// it: it tells the scene's ve::WaterSurface where it is.
// A scene object (registered "Water"): place it and set its size.
// =============================================================================

#include <ve/scene/GameObject.hpp>
#include <ve/scene/ObjectRef.hpp>

#include <glm/glm.hpp>

#include <memory>

namespace ve {
class Material;
class MeshRenderer;
} // namespace ve

namespace vfx {

/// A flat water plane at its object's height: depth-tinted, rippled, with shore foam (water.frag).
class Water : public ve::GameObject {
public:
    Water() : GameObject("Water") { runInEditor = true; }
    void start() override;
    void update(float dt) override;
    void onDestroy() override;

    glm::vec2 size{640.0f};  ///< Plane size in metres (x, z), centred on the object.
    glm::vec4 deepColor{0.05f, 0.09f, 0.06f, 1.0f};  ///< Colour of deep water (linear RGBA).
    glm::vec4 shallowColor{0.22f, 0.25f, 0.15f, 1.0f};  ///< Colour of shallow water near the shore.
    float absorption = 1.2f;     ///< how quickly colour goes from shallow to deep
    float shoreFoam = 0.5f;  ///< Foam where the water meets geometry (0 = none).
    float rippleScale = 0.35f;  ///< Ripple pattern frequency (larger = smaller ripples).
    float rippleStrength = 0.12f;  ///< Ripple normal strength.
    /// Under water (UnderwaterPass): how thick the water looks from inside,
    /// as a factor on `absorption` (0.5 = you see twice as far; 0 = no fog).
    float underwaterFog = 1.0f;
    float caustics = 0.7f;       ///< Under water: bright lines of focused sunlight on what is in the water (0 = none).
    float godRays = 0.6f;        ///< Under water: shafts of sunlight (0 = none).

    void rebuild(); ///< applies size / material fields (editor edits)

private:
    std::shared_ptr<ve::Material> m_material;
    ve::ComponentRef<ve::MeshRenderer> m_renderer; ///< (the editor may remove it)
};

} // namespace vfx
