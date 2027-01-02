#pragma once

// =============================================================================
// EffectLayerTools - what the built-in layers (EffectLayers.cpp,
// EffectPieces.cpp) share. Internal to the effects library.
// =============================================================================

#include "vfx/Effect.hpp"
#include "vfx/EffectSprites.hpp"

#include <ve/scene/GameObject.hpp>

#include <memory>
#include <string>
#include <vector>

namespace vfx {

/// The names of SpritePicture, in its order.
extern const std::vector<std::string> kPictureNames;
/// Those that don't move: for marks and trails.
std::vector<std::string> stillPictures();

/// The particles' pool (null: the renderer draws no effects).
SpritePool* spritePool();
/// A layer's picture: the file's if it names one that can be read, else the built-in one.
std::shared_ptr<ve::Texture> pictureOf(const std::string& file, SpritePicture picture);
/// `v` with length 1; `otherwise` if it has none.
glm::vec3 unit(const glm::vec3& v, const glm::vec3& otherwise);
/// One of the effect's random numbers between range.x and range.y.
float between(EffectInstance& e, const glm::vec2& range);

/// An object that goes where a layer's effect goes and ends with it: a lamp, a sound's source, a chunk.
class EffectHelper {
public:
    EffectHelper() = default;
    EffectHelper(const EffectHelper&) = delete;
    EffectHelper& operator=(const EffectHelper&) = delete;
    EffectHelper(EffectHelper&& other) noexcept : m_scene(other.m_scene), m_object(other.m_object) { other.m_object.reset(); }
    ~EffectHelper() { drop(); }

    /// Makes the object (in place of the one before).
    ve::GameObject& make(EffectInstance& e, const char* name);
    /// The object; null if there is none, or something else destroyed it.
    ve::GameObject* get() const;
    /// Destroys it.
    void drop();

private:
    ve::Scene* m_scene = nullptr;
    ve::ObjectRef<> m_object;
};

/// A layer's share of the particles: room, picture, values, its modules.
class EffectSprites {
public:
    /// Makes sure there is room. An edit may need more: then it starts over.
    /// @param need particles at once
    /// @return false if the pool is full
    bool ready(uint32_t need, const EffectStep& step);
    /// Sets its values for this step and lets the layer's modules change them.
    void set(const EffectLayer& layer, const GpuSprites& values, const std::string& texture, SpritePicture picture, const EffectStep& step);
    SpriteEmitter* get() const { return m_emitter.get(); } ///< The pool's entry (null before ready()).

private:
    void ground(const EffectStep& step);

    std::shared_ptr<SpriteEmitter> m_emitter;
    std::string m_file;
    SpritePicture m_picture = SpritePicture::Soft;
    uint32_t m_seed = 1;
    float m_look = 0.0f;
    glm::vec3 m_lookedAt{0.0f};
    bool m_onWater = false; ///< m_ground is the surface of water
    glm::vec4 m_ground{0.0f, 1.0f, 0.0f, 1e9f};
};

/// Registers the layers of EffectPieces.hpp (registerEffectLayers() calls it).
void registerEffectPieces();

} // namespace vfx
