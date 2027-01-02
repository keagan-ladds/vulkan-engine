#pragma once

// =============================================================================
// Effect - what an effect file (.effect, docs/31-effect-files.md) holds, and
// one of them playing.
//
//   EffectFile      the file: a length, controls, and layers on a timeline
//   EffectLayer     one layer's values: sparks, a light, a mark, a sound...
//   EffectRun       one layer while its effect plays
//   EffectModule    something added to a layer: wind, turbulence, collision...
//   EffectInstance  a playing effect
//
// Games use EffectPlayer.hpp: vfx::play(), or an EffectPlayer on an object.
//
// A new kind of layer or module is a class that is registered (in the engine
// or in a game's code/); the editor then offers it and shows its fields:
//
//   struct Swirl : vfx::EffectModule {
//       float speed = 2.0f;
//       void apply(vfx::SpriteEmitter& sprites, const vfx::EffectStep&) const override { sprites.gpu.vortex.y = speed; }
//   };
//   VE_REGISTER_TYPE(Swirl, "Swirl")
//   {
//       t.category("Motion").kindOf<vfx::EffectModule>();
//       t.field("speed", &Swirl::speed).range(0.0f, 20.0f);
//   }
// =============================================================================

#include <ve/scene/ObjectRef.hpp>
#include <ve/scene/Reflection.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ve {
class Scene;
}

namespace vfx {

class EffectInstance;
struct EffectLayer;
struct EffectRun;
struct SpriteEmitter;

/// A piece or point of a playing layer in its last step, for what follows it (a Trail).
struct EffectPoint {
    glm::vec3 before; ///< Where it was (world).
    glm::vec3 now;    ///< Where it is.
    bool there;       ///< It exists; its place in the list stays its own when it is gone.
    bool fresh;       ///< It has just begun.
};

/// A lamp of a playing effect, for what it lights within the effect (the smoke of a Volume).
struct EffectLamp {
    glm::vec3 position{0.0f}; ///< Where it is (world).
    glm::vec3 color{0.0f};    ///< Times its intensity, as PointLight's.
    float range = 1.0f;       ///< How far it reaches (m).
};

/// One step of a playing layer.
struct EffectStep {
    EffectInstance& effect; ///< The playing effect: where it is, its size, strength and colour.
    float dt = 0.0f;        ///< Seconds the step covers.
    float time = 0.0f;      ///< Seconds since the layer began, at the end of the step.
    float length = 0.0f;    ///< Seconds the layer lasts (0: a single moment).
    bool on = false;        ///< Within its length: it makes things. After it, what it made lives on.
    SpriteEmitter* sprites = nullptr; ///< For modules: the layer's particles, its steps of this frame included (null: it has none).
    /// How far through its length it is (0..1).
    float progress() const { return length > 0.0f ? glm::clamp(time / length, 0.0f, 1.0f) : 1.0f; }
};

/// Something added to a layer that changes what it does. Register kinds with TypeBuilder::kindOf<EffectModule>().
struct EffectModule {
    virtual ~EffectModule() = default;
    /// Changes the particles of a Sprites layer; called each step, after the layer has set its own values.
    virtual void apply(SpriteEmitter& sprites, const EffectStep& step) const = 0;
    /// Something to do besides, on the CPU, for as long as the layer plays (null: nothing).
    virtual std::unique_ptr<EffectRun> run() const;

    std::string type;    ///< Its registered name.
    bool enabled = true; ///< Off: as if it weren't there.
};

/// A layer, or a module, while its effect plays: what it remembers from step to step.
struct EffectRun {
    virtual ~EffectRun() = default;
    /// The layer begins (again at each round of an effect that repeats).
    virtual void begin([[maybe_unused]] const EffectLayer& layer, [[maybe_unused]] const EffectStep& step) {}
    /// A step, from the one it begins in until the effect ends.
    /// @param layer its values now: an edit in the editor shows at once
    virtual void update(const EffectLayer& layer, const EffectStep& step) = 0;
    /// Whether something of it can still be seen or heard once its length is over.
    virtual bool alive() const { return false; }
    /// Takes away what it left behind in the world (marks); the editor starts the effect anew.
    virtual void clear() {}
    /// Its particles, if it has any: its layer's modules get them (EffectStep::sprites).
    virtual SpriteEmitter* sprites() { return nullptr; }
    /// Its moving pieces or points, if it has any, each in the same place from step to step (null: none).
    virtual const std::vector<EffectPoint>* points() const { return nullptr; }
    /// Its lamp, if it has one and it shines now (null: none).
    virtual const EffectLamp* lamp() const { return nullptr; }
};

/// One layer of an effect file. Register kinds with TypeBuilder::kindOf<EffectLayer>().
struct EffectLayer {
    virtual ~EffectLayer() = default;
    /// Starts it for an effect that begins to play.
    virtual std::unique_ptr<EffectRun> run() const = 0;
    /// Whether modules can be added to it.
    virtual bool takesModules() const { return false; }

    std::string type;     ///< Its registered name.
    std::string name;     ///< What its author calls it.
    bool enabled = true;  ///< Off: it doesn't play.
    float start = 0.0f;   ///< Seconds into the effect when it begins.
    float length = 0.0f;  ///< Seconds it lasts (0: a single moment).
    std::vector<std::shared_ptr<const EffectModule>> modules; ///< What was added to it.
};

/// A value an effect offers to whoever places it: it multiplies some of the layers' fields.
struct EffectControl {
    std::string name;      ///< What it's called, "heat".
    float value = 1.0f;    ///< What it is unless the user of the effect says otherwise.
    float min = 0.0f;      ///< The least it can be set to.
    float max = 2.0f;      ///< The most.
    std::vector<std::string> fields; ///< What it multiplies: "Sparks.speed", or "Sparks.Wind.strength" for a module.
};

/// What an effect file holds.
struct EffectFile {
    float duration = 2.0f;  ///< Seconds until it repeats, or is over once nothing of it is left.
    bool loop = false;      ///< It repeats until it is stopped.
    std::vector<EffectControl> controls;                     ///< What it offers to whoever places it.
    std::vector<std::shared_ptr<const EffectLayer>> layers;  ///< First to last. Kinds this build doesn't know are left out (logged once).

    /// Reads one.
    /// @param controls values of its controls by name; others keep the file's
    static std::shared_ptr<const EffectFile> fromJson(const ve::Json& json, const std::map<std::string, float>& controls = {});
    /// A file's, read once and again when it changes (on the disk or in the editor).
    /// @return never null; without layers if there is no such file
    static std::shared_ptr<const EffectFile> get(const std::string& path);
};

/// How an effect plays, this time.
struct EffectOptions {
    glm::vec3 direction{0.0f, 1.0f, 0.0f}; ///< Where the effect's "up" points (world): a surface's normal, the way a shot went.
    float size = 1.0f;       ///< Everything this much larger.
    float strength = 1.0f;   ///< This many times the particles and the light.
    glm::vec3 tint{1.0f};    ///< Times every colour.
    glm::vec3 velocity{0.0f};///< Of what it comes from (m/s), for layers that take some of it along.
    uint32_t seed = 0;       ///< The same number gives the same effect; 0 = another one each time.
    std::map<std::string, float> controls; ///< The file's controls, by name.
};

/// Which of an effect's layers play.
enum class EffectPart {
    All,       ///< Every one.
    Particles, ///< Only the Sprites layers.
    Rest,      ///< All but those.
};

/// Places an effect's particles are born at instead of its own (AreaEffect).
struct EffectSpread {
    std::vector<glm::vec4> places; ///< Corners of square metres of ground (world); w = the sum of the weights up to and with this one.
    float coarse = 1.0f;           ///< Particles so many times as large, and that much squared fewer.
    uint32_t most = 1000;          ///< Particles of one layer at most.
    /// Adds a place.
    /// @param weight so many times the particles the file says
    void add(const glm::vec3& corner, float weight) { places.emplace_back(corner, weight + total()); }
    /// How many times the particles the file says it has, all places together.
    float total() const { return places.empty() ? 0.0f : places.back().w; }
};

/// An effect file that is playing.
class EffectInstance {
public:
    /// Starts at its beginning with the first step().
    /// @param path asset path of the .effect file
    EffectInstance(ve::Scene& scene, std::string path, const glm::vec3& position, const EffectOptions& options = {});
    /// Plays an effect that isn't a file of its own; setFile() changes it.
    EffectInstance(ve::Scene& scene, std::shared_ptr<const EffectFile> file, const glm::vec3& position, const EffectOptions& options = {});
    ~EffectInstance();
    EffectInstance(const EffectInstance&) = delete;
    EffectInstance& operator=(const EffectInstance&) = delete;

    /// Lets time pass (s). Long ones are cut into steps of maxStep.
    void step(float dt);
    /// Plays on with other content: layers that are in both go on with their new values.
    void setFile(std::shared_ptr<const EffectFile> file);
    /// Nothing more is made; what there is lives on until it ends.
    void stop() { m_stopped = true; }
    bool stopped() const { return m_stopped; } ///< stop() was called.
    /// Takes everything of it away and goes back to the beginning.
    void restart();
    /// Over: stopped or at its end, and nothing of it is left.
    bool finished() const;

    /// Moves and turns it. (options.velocity is the caller's to set.)
    void moveTo(const glm::vec3& position, const glm::quat& rotation);
    const glm::vec3& position() const { return m_position; } ///< Where it is (world).
    const glm::quat& rotation() const { return m_rotation; } ///< Its space to the world; its "up" is +Y.
    /// A point of its space in the world, its size included.
    glm::vec3 toWorld(const glm::vec3& p) const { return m_position + m_rotation * (p * options.size); }

    ve::Scene& scene() const { return m_scene; }        ///< Where it plays.
    const std::string& path() const { return m_path; }  ///< Its file ("" = it has none).
    const EffectFile& file() const { return *m_file; }  ///< What is in it now.
    float time() const { return m_time; }               ///< Seconds into it (of this round).
    float total() const { return m_total; }             ///< Seconds it has played, all rounds.
    uint32_t seed() const { return m_seed; }            ///< Its random number.
    /// The particles of a layer, by its name; null if it has none (yet). For tools and tests.
    SpriteEmitter* sprites(const std::string& layer) const;
    /// The moving pieces or points of a layer, by its name; null if it has none.
    const std::vector<EffectPoint>* points(const std::string& layer) const;
    /// The lamps of its layers that shine, as of the last step. The list stays the same object, so it can be kept.
    std::shared_ptr<const std::vector<EffectLamp>> lamps() const { return m_lamps; }
    /// A random number of its own (0..1): the same each time it is played with the same seed.
    float random();

    EffectOptions options; ///< Change size, strength, tint and velocity any time; controls apply at restart().
    EffectPart part = EffectPart::All; ///< Which layers play.
    const EffectSpread* spread = nullptr; ///< Its particles are born all over these places (null: where it is).
    int solo = -1;         ///< Only this layer plays (its place in the file, counting those that are off); -1 = all.
    /// Told of each moment the file has an Event layer for, by the event's name. It may not destroy the effect.
    std::function<void(const std::string& event)> onEvent;
    int depth = 0;         ///< How many effects it is played inside of (an Effect file layer).
    ve::ObjectRef<> owner; ///< The object it belongs to, if any.

    static constexpr float maxStep = 1.0f / 30.0f; ///< Longest step (s).

private:
    struct Playing {
        std::shared_ptr<const EffectLayer> layer;
        std::unique_ptr<EffectRun> run;
        std::vector<std::pair<size_t, std::unique_ptr<EffectRun>>> modules; ///< by place in layer->modules
        bool begun = false;
        float time = 0.0f; ///< since it began
    };
    void load(bool keep);
    void advance(float dt);

    ve::Scene& m_scene;
    std::string m_path;
    std::shared_ptr<const EffectFile> m_file;
    std::shared_ptr<const EffectFile> m_own; ///< without a path: what it plays
    uint64_t m_seen = 0; ///< DataAssets::generation() at load()
    uint32_t m_types = 0; ///< TypeRegistry::version() at load()
    std::vector<Playing> m_layers;
    std::shared_ptr<std::vector<EffectLamp>> m_lamps = std::make_shared<std::vector<EffectLamp>>();
    glm::vec3 m_position{0.0f};
    glm::quat m_rotation{1.0f, 0.0f, 0.0f, 0.0f};
    float m_time = 0.0f, m_total = 0.0f;
    uint32_t m_seed = 1, m_random = 1;
    bool m_stopped = false, m_over = false;
};

/// The rotation that turns +Y to a direction (any length; zero: none).
glm::quat rotationTo(const glm::vec3& up);

} // namespace vfx
