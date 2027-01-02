#include "vfx/EffectPlayer.hpp"

#include "vfx/EffectLayers.hpp"

#include <ve/assets/AssetData.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Log.hpp>
#include <ve/net/Network.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/world/WaterInteraction.hpp>
#include <ve/render/FrameData.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/FieldList.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <random>

namespace vfx {

namespace {

ve::FieldList controlList()
{
    ve::FieldList list;
    list.separators = ",;";
    list.value = ve::FieldList::Value::Number;
    return list;
}

std::vector<ve::FieldChoice> controlChoices(const EffectPlayer& player)
{
    std::vector<ve::FieldChoice> out;
    for (const EffectControl& c : EffectFile::get(player.effect)->controls) out.push_back({.value = c.name});
    return out;
}

} // namespace

EffectPlayer::~EffectPlayer() = default;

void EffectPlayer::play()
{
    m_instance = nullptr;
    if (effect.empty() || engine().isServer()) return;
    EffectOptions o;
    o.size = size;
    o.strength = strength;
    o.tint = tint;
    o.seed = seed;
    for (const ve::FieldItem& item : ve::splitFieldItems(controlList(), controls))
        o.controls[item.name] = item.value.empty() ? 1.0f : std::strtof(item.value.c_str(), nullptr);
    m_last = transform().position();
    m_instance = std::make_unique<EffectInstance>(gameObject().scene(), effect, m_last, o);
    m_instance->owner = &gameObject();
    m_instance->onEvent = [this](const std::string& event) {
        if (onEvent) onEvent(event);
    };
    m_playing = effect;
    m_controls = controls;
}

void EffectPlayer::stop()
{
    if (m_instance) m_instance->stop();
}

void EffectPlayer::start()
{
    if (playOnStart && !m_instance) play();
}

void EffectPlayer::show(bool shown)
{
    if (shown != m_hidden) return;
    m_hidden = !shown;
    if (m_hidden) {
        m_again = m_instance && m_instance->file().loop && !m_instance->stopped();
        m_instance = nullptr;
    } else if (m_again) {
        play();
    }
}

/// Whether it can stand still for now: one that repeats looks the same later. It goes on from there once it is in view.
bool EffectPlayer::rests()
{
    const EffectFile& f = m_instance->file();
    if (m_looked != &f) {
        m_looked = &f;
        m_quiet = f.loop && std::none_of(f.layers.begin(), f.layers.end(), [](const auto& l) { // (what is heard or told goes on)
            const auto* sound = dynamic_cast<const SoundLayer*>(l.get());
            return (sound && !sound->loop) || dynamic_cast<const EventLayer*>(l.get()) || dynamic_cast<const SubEffectLayer*>(l.get());
        });
    }
    if (!m_quiet || m_instance->stopped() || m_instance->total() < 10.0f || glm::distance(transform().position(), m_last) > 1e-3f) return false;
    return !renderer().frameData().camera.frustum.intersectsSphere(m_last, 40.0f * std::max(size, 0.1f));
}

void EffectPlayer::advance(float dt)
{
    if (!m_instance || rests()) return;
    const glm::vec3 now = transform().position();
    EffectOptions& o = m_instance->options;
    o.size = size;
    o.strength = strength;
    o.tint = tint;
    if (dt > 1e-5f) o.velocity = (now - m_last) / dt;
    m_last = now;
    m_instance->moveTo(now, transform().rotation());
    m_instance->step(dt);
}

void EffectPlayer::lateUpdate(float dt)
{
    advance(dt);
    if (!m_instance || !m_instance->finished()) return;
    m_instance = nullptr;
    if (destroyWhenDone) gameObject().destroy();
}

void EffectPlayer::previewInEditor(float dt)
{
    const bool shown = playOnStart && !effect.empty() && EffectFile::get(effect)->loop;
    if (!shown) {
        m_instance = nullptr;
        return;
    }
    if (!m_instance || m_playing != effect || m_controls != controls) play();
    advance(dt);
}

void EffectPlayer::onDestroy() { m_instance = nullptr; }

EffectPlayer* play(const std::string& effect, const glm::vec3& position, const PlayOptions& options)
{
    ve::Engine& engine = ve::Engine::get();
    if (engine.isServer()) return nullptr;
    ve::Scene& scene = options.follow ? options.follow->scene() : engine.scene();
    ve::GameObject& o = scene.spawn();
    o.setName("Effect");
    o.hideInHierarchy = true;
    o.transform().setPosition(position);
    o.transform().setRotation(rotationTo(options.direction));
    if (options.follow) o.setParent(options.follow);
    auto& player = o.addComponent<EffectPlayer>();
    player.effect = effect;
    player.size = options.size;
    player.strength = options.strength;
    player.tint = options.tint;
    player.seed = options.seed;
    player.destroyWhenDone = true;
    for (const auto& [name, value] : options.controls) player.controls += (player.controls.empty() ? "" : ", ") + name + ":" + std::to_string(value);
    return &player;
}

namespace {
constexpr const char* kPlayMessage = "vfx.play";
constexpr uint64_t kMostControls = 64;

bool sameName(const std::string& a, const std::string& b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return std::tolower(uint8_t(x)) == std::tolower(uint8_t(y)); });
}

ve::FieldList surfaceList()
{
    ve::FieldList list;
    list.separators = ";";
    list.value = ve::FieldList::Value::Text;
    list.between = '=';
    return list;
}
} // namespace

void playForEveryone(const std::string& effect, const glm::vec3& position, const PlayOptions& options)
{
    ve::net::Network& net = ve::Engine::get().net();
    if (!net.isServer()) {
        static bool told = false;
        if (!told) ve::log::warn("Effects: playForEveryone({}) on a client does nothing; ask the host", effect);
        told = true;
        return;
    }
    PlayOptions o = options;
    if (o.seed == 0) {
        static std::mt19937 seeds{std::random_device{}()};
        o.seed = uint32_t(seeds()) | 1u;
    }
    ve::net::Writer w;
    w.writeString(effect);
    w.write(position);
    w.write(o.direction);
    w.write(o.size);
    w.write(o.strength);
    w.write(o.tint);
    w.write(o.seed);
    w.write(uint64_t(o.follow ? o.follow->id() : 0));
    w.writeVarint(std::min<uint64_t>(o.controls.size(), kMostControls));
    uint64_t sent = 0;
    for (const auto& [name, value] : o.controls) {
        if (sent++ >= kMostControls) break;
        w.writeString(name);
        w.write(value);
    }
    net.toClients(kPlayMessage, w);
    play(effect, position, o);
}

void listenForEffects()
{
    ve::Engine::get().net().on(
        kPlayMessage,
        [](ve::net::PeerId, ve::net::Reader& r) {
            PlayOptions o;
            const std::string effect = r.readString();
            const auto position = r.read<glm::vec3>();
            o.direction = r.read<glm::vec3>();
            o.size = r.read<float>();
            o.strength = r.read<float>();
            o.tint = r.read<glm::vec3>();
            o.seed = r.read<uint32_t>();
            const auto follow = r.read<uint64_t>();
            const uint64_t controls = r.readVarint();
            for (uint64_t i = 0; i < controls && i < kMostControls && !r.failed(); ++i) {
                const std::string name = r.readString();
                o.controls[name] = r.read<float>();
            }
            if (r.failed()) return;
            if (follow != 0) o.follow = ve::ObjectRef<>(follow).get(ve::Engine::get().scene());
            play(effect, position, o);
        },
        ve::net::From::Host);
}

std::string ImpactTable::effectFor(const std::string& surface) const
{
    for (const ve::FieldItem& item : ve::splitFieldItems(surfaceList(), surfaces))
        if (sameName(item.name, surface)) return item.value;
    return otherwise;
}

EffectPlayer* impact(const std::string& table, const ve::RaycastHit& hit, PlayOptions options)
{
    const std::string effect = ve::assetData<ImpactTable>(table)->effectFor(hit.surface);
    if (effect.empty()) return nullptr;
    options.direction = hit.normal;
    if (!options.follow && hit.gameObject && hit.body && hit.body->type != ve::BodyType::Static) options.follow = hit.gameObject;
    return play(effect, hit.point, options);
}

std::optional<ve::WaterHit> waterImpact(const std::string& table, const glm::vec3& from, const glm::vec3& to, PlayOptions options)
{
    const auto hit = ve::waterCrossing(ve::Engine::get().scene(), from, to);
    const std::string& effect = ve::assetData<ImpactTable>(table)->water;
    if (!hit || effect.empty()) return hit;
    options.direction = {0.0f, 1.0f, 0.0f};
    play(effect, hit->point, options);
    return hit;
}

void registerEffectPlayer()
{
    ve::TypeRegistry::get().add<ImpactTable>("Impacts", [](ve::TypeBuilder<ImpactTable>& t) {
        t.category("Effects").asset({.extension = ".impacts", .title = "Impacts", .folder = "effects", .badge = "HIT", .color = {0.92f, 0.45f, 0.35f},
                                     .about = "Which effect something makes on which surface."});
        t.about("Which effect something makes on which surface.");
        t.field("surfaces", &ImpactTable::surfaces).texts(";", '=', "effect").assets(".effect")
            .tooltip("The effect for each physics surface, by the surface's name.");
        t.field("water", &ImpactTable::water).assets(".effect").tooltip("The effect on rivers, lakes and the sea. Empty plays nothing.");
        t.field("otherwise", &ImpactTable::otherwise).assets(".effect").label("Other surfaces")
            .tooltip("The effect on any surface not listed. Empty plays nothing.");
    });
    ve::TypeRegistry::get().add<EffectPlayer>("EffectPlayer", [](ve::TypeBuilder<EffectPlayer>& t) {
        using P = EffectPlayer;
        t.category("Effects").about("Plays an effect file where the object is. The object's Y axis is the effect's up.");
        t.field("effect", &P::effect).assets(".effect").tooltip("The effect file to play.");
        t.field("playOnStart", &P::playOnStart).label("Start automatically").tooltip("Plays when the game starts. A looping effect also plays in the editor.");
        t.field("size", &P::size).range(0.01f, 100.0f).speed(0.01f).label("Scale").tooltip("Makes the whole effect larger or smaller. 1 is as made.");
        t.field("strength", &P::strength).range(0.0f, 20.0f).speed(0.01f).tooltip("Multiplies the particles and the light. 1 is as made.");
        t.field("tint", &P::tint).color().tooltip("Multiplies the colors of the effect. White leaves them as they are.");
        t.field("controls", &P::controls).weights("value", 0.0f, 10.0f, 1.0f).choicesOf<P>(controlChoices)
            .tooltip("The settings this effect file offers to change, each with its value.");
        t.field("destroyWhenDone", &P::destroyWhenDone).tooltip("Removes the object from the game when the effect is over.").header("Advanced", true);
        t.field("seed", &P::seed).label("Random seed").tooltip("The same number plays the effect the same way each time. 0 makes every time different.");
    });
}

} // namespace vfx
