#include "ve/audio/Ambience.hpp"

#include "ve/assets/AssetData.hpp"
#include "ve/assets/AssetManager.hpp"
#include "ve/audio/Audio.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Strings.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/Vegetation.hpp"

#include <miniaudio.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <utility>

namespace ve {

namespace {

float smooth01(float edge0, float edge1, float x)
{
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

/// One layer that an AmbiencePlayer plays.
struct AmbiencePlayer::Voice {
    std::string name, file;
    std::shared_ptr<const AmbientLayer> layer;
    SoundPtr loop;
    std::string loopFile;   ///< AmbientLayer::loop that `loop` plays
    std::string failedLoop; ///< a loop file that wouldn't open: not retried every frame
    std::vector<std::shared_ptr<AudioClip>> shots;
    std::string shotsSpec;
    std::vector<std::pair<int, float>> biomeWeights;
    std::string biomeSpec;    ///< AmbientLayer::biomes that biomeWeights was parsed from...
    uint64_t biomeVersion = 0; ///< ...for this terrain version
    std::vector<std::pair<std::string, float>> params; ///< parsed AmbientLayer::parameters
    std::string paramsSpec;
    float level = 0.0f, target = 0.0f;
    float shotTimer = -1.0f;
    std::mt19937 rng;

    Voice(std::string layerName, std::string path) : name(std::move(layerName)), file(std::move(path)), rng(static_cast<uint32_t>(std::hash<std::string>{}(name))) {}

    void stop()
    {
        loop.reset();
        loopFile.clear();
    }
    float computeTarget(const AudioSystem& sys, const Scene& scene);
    /// @param master the player's volume
    void update(AudioSystem& sys, AssetManager& assets, float master, float dt);
};

float AmbientLayer::hourWeight(float hour, float from, float to, float fade)
{
    const float len = to - from;
    if (std::abs(len) >= 24.0f || std::abs(len) < 1e-4f) return 1.0f; // all day
    const float span = std::fmod(len + 48.0f, 24.0f);                 // window length (wraps past midnight)
    const float x = std::fmod(hour - from + 48.0f, 24.0f);            // hours since the window opened
    // Signed distance to the nearest edge: positive inside.
    const float d = x <= span ? std::min(x, span - x) : -std::min(x - span, 24.0f - x);
    if (fade <= 1e-4f) return d >= 0.0f ? 1.0f : 0.0f;
    return smooth01(-0.5f * fade, 0.5f * fade, d);
}

float AmbiencePlayer::Voice::computeTarget(const AudioSystem& sys, const Scene& scene)
{
    const AmbientLayer& l = *layer;
    float t = std::max(l.volume, 0.0f) > 0.0f ? 1.0f : 0.0f;

    if (sys.hasParameter(AudioSystem::kTimeOfDay)) t *= AmbientLayer::hourWeight(sys.parameter(AudioSystem::kTimeOfDay), l.fromHour, l.toHour, l.hourFade);

    if (!l.parameters.empty() && t > 0.0f) {
        float base = 1.0f, sum = 0.0f;
        if (l.parameters != paramsSpec) {
            paramsSpec = l.parameters;
            params = parseNameValues(l.parameters);
        }
        for (const auto& [key, k] : params) {
            if (key == "*") base = k;
            else sum += k * sys.parameter(key);
        }
        t *= std::clamp(base + sum, 0.0f, 1.0f);
    }

    if (!l.biomes.empty() && t > 0.0f) {
        const Terrain* terrain = Terrain::find(scene);
        const std::shared_ptr<const TerrainData> td = terrain ? terrain->data() : nullptr;
        if (td) {
            if (l.biomes != biomeSpec || terrain->version() != biomeVersion) {
                biomeSpec = l.biomes;
                biomeVersion = terrain->version();
                biomeWeights = parseBiomeWeights(l.biomes, *td, file);
            }
            // The listener and four points around it: borders crossfade over ~biomeRadius.
            const glm::vec3 ear = sys.listenerPosition();
            const glm::vec2 c(ear.x, ear.z);
            const float r = std::max(l.biomeRadius, 0.0f);
            float b = biomeDensity(biomeWeights, *td, c) * 2.0f;
            for (const glm::vec2 o : {glm::vec2(r, 0), glm::vec2(-r, 0), glm::vec2(0, r), glm::vec2(0, -r)})
                b += biomeDensity(biomeWeights, *td, c + o);
            t *= b / 6.0f;
        }
    }
    return t;
}

void AmbiencePlayer::Voice::update(AudioSystem& sys, AssetManager& assets, float master, float dt)
{
    const AmbientLayer& l = *layer;
    const float gain = l.volume * master;
    const float k = 1.0f - std::exp(-3.0f * dt / std::max(l.fadeTime, 0.01f));
    level += (target - level) * k;
    if (target <= 0.0f && level < 1e-3f) level = 0.0f;
    if (!sys.available()) return;

    // ---- Loop ----
    if (l.loop != loopFile) stop();
    // (Opening is a synchronous file open: a file that failed isn't tried again
    // every frame, only once `loop` names another one.)
    if (!l.loop.empty() && level > 1e-3f && !loop && l.loop != failedLoop) {
        try {
            loop = openSound(sys.engine(), assets.loadAudio(l.loop, true)->path(), MA_SOUND_FLAG_STREAM, sys.bus(l.bus).group.get());
        } catch (const std::exception&) { // (no such file: as one that can't be read)
        }
        if (!loop) {
            log::warnOnce(file + ": failed to load " + l.loop);
            failedLoop = l.loop;
        } else {
            loopFile = l.loop;
            failedLoop.clear();
            ma_sound* s = loop.get();
            ma_sound_set_spatialization_enabled(s, MA_FALSE);
            ma_sound_set_looping(s, MA_TRUE);
            ma_sound_set_volume(s, 0.0f);
            // Start somewhere in the loop so layers sharing a file don't phase.
            ma_uint64 frames = 0;
            if (ma_sound_get_length_in_pcm_frames(s, &frames) == MA_SUCCESS && frames > 0)
                ma_sound_seek_to_pcm_frame(s, std::uniform_int_distribution<ma_uint64>(0, frames - 1)(rng));
            ma_sound_start(s);
        }
    }
    if (loop) {
        if (level <= 0.0f) stop();
        else ma_sound_set_volume(loop.get(), gain * level);
    }

    // ---- One-shots ----
    if (l.oneShots != shotsSpec) {
        shotsSpec = l.oneShots;
        shots.clear();
        for (const std::string& item : str::split(l.oneShots, ';')) {
            try {
                shots.push_back(assets.loadAudio(item));
            } catch (const std::exception&) {
                log::warnOnce(file + ": sound not found: " + item);
            }
        }
    }
    if (shots.empty() || level <= 0.0f) return;
    auto rand01 = [&] { return std::uniform_real_distribution<float>(0.0f, 1.0f)(rng); };
    const float lo = std::max(0.05f, std::min(l.interval.x, l.interval.y));
    const float hi = std::max(lo, std::max(l.interval.x, l.interval.y));
    if (shotTimer < 0.0f) shotTimer = lo + (hi - lo) * rand01();
    // Lower levels stretch the interval rather than just playing quieter.
    shotTimer -= dt * level;
    if (shotTimer > 0.0f) return;
    shotTimer = lo + (hi - lo) * rand01();

    OneShotSettings s;
    s.bus = l.bus;
    s.volume = gain * std::sqrt(level) * (1.0f - l.volumeVariation * rand01());
    s.pitch = 1.0f + l.pitchVariation * (rand01() * 2.0f - 1.0f);
    if (l.distance.y > 0.0f) {
        const float a = rand01() * 6.2831853f;
        const float d = l.distance.x + (l.distance.y - l.distance.x) * rand01();
        s.position = sys.listenerPosition() + glm::vec3(std::cos(a) * d, rand01() * l.heightRange, std::sin(a) * d);
        s.minDistance = std::max(l.distance.x, 1.0f);
        s.maxDistance = std::max(l.distance.y, l.distance.x) * 3.0f;
    }
    sys.playOneShot(*shots[std::uniform_int_distribution<size_t>(0, shots.size() - 1)(rng)], s);
}

std::vector<FieldChoice> AmbientLayer::biomeChoices() { return biomeWeightChoices(); }

// -----------------------------------------------------------------------------
// AmbiencePlayer
// -----------------------------------------------------------------------------

AmbiencePlayer::AmbiencePlayer() = default;
AmbiencePlayer::~AmbiencePlayer() = default;

AmbiencePlayer* AmbiencePlayer::find(const Scene& scene)
{
    AmbiencePlayer* found = nullptr;
    scene.forEachActive<AmbiencePlayer>([&](AmbiencePlayer& a) {
        if (!found) found = &a;
    });
    return found;
}

std::vector<std::string> AmbiencePlayer::layerNames() const
{
    std::vector<std::string> names;
    for (const std::string& file : str::split(layers, ';')) names.push_back(assetStem(file));
    return names;
}

// A voice for each layer listed; the ones that stay play on.
void AmbiencePlayer::refreshVoices()
{
    if (layers != m_listed) {
        m_listed = layers;
        std::vector<std::unique_ptr<Voice>> now;
        for (const std::string& file : str::split(layers, ';')) {
            const auto old = std::find_if(m_voices.begin(), m_voices.end(), [&](const auto& v) { return v && v->file == file; });
            if (old != m_voices.end()) now.push_back(std::move(*old));
            else if (std::none_of(now.begin(), now.end(), [&](const auto& v) { return v->file == file; })) now.push_back(std::make_unique<Voice>(assetStem(file), file));
        }
        m_voices = std::move(now);
    }
    for (const auto& v : m_voices) v->layer = assetData<AmbientLayer>(v->file);
}

const AmbiencePlayer::Voice* AmbiencePlayer::voice(const std::string& name) const
{
    for (const auto& v : m_voices)
        if (v->name == name) return v.get();
    return nullptr;
}

void AmbiencePlayer::start()
{
    refreshVoices();
    for (const auto& v : m_voices) v->level = v->target = layerOn(v->name) ? v->computeTarget(audio(), gameObject().scene()) : 0.0f; // the right level at once, no fading in on load
}

void AmbiencePlayer::update(float dt)
{
    refreshVoices();
    for (const auto& v : m_voices) {
        v->target = volume > 0.0f && !m_off.contains(v->name) ? v->computeTarget(audio(), gameObject().scene()) : 0.0f;
        v->update(audio(), assets(), volume, dt);
    }
}

void AmbiencePlayer::onDestroy()
{
    m_voices.clear();
    m_listed.clear();
}

void AmbiencePlayer::setLayerOn(const std::string& name, bool on)
{
    const std::vector<std::string> names = layerNames();
    if (std::find(names.begin(), names.end(), name) == names.end()) log::warnOnce("AmbiencePlayer '" + gameObject().name() + "' has no layer '" + name + "' (it has: " + layers + ")");
    if (on) m_off.erase(name);
    else m_off.insert(name);
}

bool AmbiencePlayer::layerOn(const std::string& name) const
{
    const std::vector<std::string> names = layerNames();
    return !m_off.contains(name) && std::find(names.begin(), names.end(), name) != names.end();
}

float AmbiencePlayer::level(const std::string& name) const
{
    const Voice* v = voice(name);
    return v ? v->level : 0.0f;
}

float AmbiencePlayer::targetLevel(const std::string& name) const
{
    const Voice* v = voice(name);
    return v ? v->target : 0.0f;
}

bool AmbiencePlayer::playing(const std::string& name) const
{
    const Voice* v = voice(name);
    return v && v->loop != nullptr;
}

} // namespace ve
