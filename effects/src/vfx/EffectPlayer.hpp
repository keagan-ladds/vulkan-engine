#pragma once

// =============================================================================
// EffectPlayer - effect files (.effect) in a game: docs/31-effect-files.md.
//
//   vfx::play("effects/bullet_hit.effect", hit->point, {.direction = hit->normal});   // and forget
//
//   auto& leak = pipe.addComponent<vfx::EffectPlayer>();    // stays on its object
//   leak.effect = "effects/steam.effect";
//
// An EffectPlayer can also be placed in the editor, where effects that repeat
// play while you work. On a dedicated server nothing plays.
// =============================================================================

#include "vfx/Effect.hpp"

#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace ve {
struct RaycastHit;
struct WaterHit;
}

namespace vfx {

/// Plays an effect file where its object is; the object's +Y is the effect's "up".
class EffectPlayer : public ve::Component {
public:
    std::string effect;          ///< Asset path of the .effect file.
    bool playOnStart = true;     ///< Plays from the beginning of the game (and, if it repeats, in the editor).
    float size = 1.0f;           ///< Everything this much larger.
    float strength = 1.0f;       ///< This many times the particles and the light; change it any time.
    glm::vec3 tint{1.0f};        ///< Times every colour.
    std::string controls;        ///< The effect's own controls: "heat:1.5, smoke:0.5". They apply the next time it plays.
    bool destroyWhenDone = false;///< The object goes when the effect is over (play() sets it).
    uint32_t seed = 0;           ///< The same number plays the same way each time; 0 = always another.

    /// Called at each moment the file has an Event layer for, with the event's name. It may not destroy the object at once (destroy() is fine).
    std::function<void(const std::string& event)> onEvent;

    /// Plays it from its beginning.
    void play();
    /// Nothing more is made; what there is lives on until it ends.
    void stop();
    /// Something of it is going on.
    bool playing() const { return m_instance != nullptr; }
    /// What is playing (null: nothing).
    EffectInstance* instance() const { return m_instance.get(); }

    /// Keeps an effect that repeats going while the editor has the game paused. Engine internal.
    /// @param dt real seconds since the last frame
    void previewInEditor(float dt);

    /// Hides it with its object: an effect that repeats starts anew when it is shown again. Engine internal.
    void show(bool shown);

    void start() override;
    void lateUpdate(float dt) override;
    void onDestroy() override;
    ~EffectPlayer() override;

private:
    void advance(float dt);
    bool rests();

    std::unique_ptr<EffectInstance> m_instance;
    std::string m_playing; ///< the file m_instance plays
    std::string m_controls;
    glm::vec3 m_last{0.0f};
    const EffectFile* m_looked = nullptr; ///< the file m_quiet is about
    bool m_quiet = false;                 ///< nobody notices when it stands still out of view
    bool m_hidden = false, m_again = false;
};

/// How play() plays an effect.
struct PlayOptions {
    glm::vec3 direction{0.0f, 1.0f, 0.0f}; ///< Where the effect's "up" points (world): the normal of what was hit, the way a shot went.
    float size = 1.0f;                     ///< Everything this much larger.
    float strength = 1.0f;                 ///< This many times the particles and the light.
    glm::vec3 tint{1.0f};                  ///< Times every colour.
    uint32_t seed = 0;                     ///< The same number plays the same way each time; 0 = always another.
    ve::GameObject* follow = nullptr;      ///< It stays on this object, and stops when that is destroyed.
    std::map<std::string, float> controls; ///< The file's controls, by name.
};

/// Plays an effect file once and forgets it; one that repeats goes on until it is stopped. Main thread.
/// @param effect asset path of the .effect file
/// @param position where (world)
/// @return its player, to stop or change it; null on a dedicated server, where nothing is seen. Gone once it is over:
///         remember it with a ComponentRef
EffectPlayer* play(const std::string& effect, const glm::vec3& position, const PlayOptions& options = {});

/// play() for every player of a multiplayer game: the host calls it, and it plays there and on every client, the same way
/// (they get one seed). Offline it is play(). On a client it does nothing (logged once): ask the host with a request of
/// your own, which can say no. `follow` has to be an object every machine knows (a NetworkObject), or the effect stays
/// where it is.
void playForEveryone(const std::string& effect, const glm::vec3& position, const PlayOptions& options = {});

/// Which effect something makes on which surface: what an impacts file (.impacts) holds.
struct ImpactTable {
    std::string surfaces; ///< "Wood = effects/wood_hit.effect; Stone = effects/stone_hit.effect", by the physics surfaces' names.
    std::string otherwise;///< Any other surface ("" = nothing plays).
    std::string water;    ///< Water: what waterImpact() plays ("" = nothing).
    /// The effect for a surface ("" = none). Upper and lower case are the same.
    std::string effectFor(const std::string& surface) const;
};
/// Plays what an impacts file says for the surface that was hit, where it was hit and away from it.
/// @param table asset path of the .impacts file
/// @param options its direction is the surface's normal instead; without `follow`, what moves is followed
/// @return the player, as play(); null if nothing plays
EffectPlayer* impact(const std::string& table, const ve::RaycastHit& hit, PlayOptions options = {});

/// Plays what an impacts file says for water where a shot or a throw goes into it: a river, a lake or the sea. A raycast
/// goes through water, so ask both; whichever is nearer was hit first, and a shot usually still hits the bed.
/// @param table asset path of the .impacts file
/// @param from where the path begins (world)
/// @param to where it ends: what a raycast along it hit
/// @param options its direction is straight up instead
/// @return where it went in; nothing if it didn't
std::optional<ve::WaterHit> waterImpact(const std::string& table, const glm::vec3& from, const glm::vec3& to, PlayOptions options = {});

/// Registers EffectPlayer and ImpactTable (registerTypes() calls it).
void registerEffectPlayer();
/// Lets this machine hear the host's playForEveryone() (addDefaultEffects() calls it).
void listenForEffects();

} // namespace vfx
