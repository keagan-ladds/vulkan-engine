#include "ve/audio/Audio.hpp"
#include "ve/audio/Ambience.hpp"
#include "ve/audio/Music.hpp"

#include "ve/core/Engine.hpp"
#include "ve/core/FileSystem.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Strings.hpp"
#include "ve/physics/Physics.hpp"

#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <miniaudio.h>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace ve {

// A 2nd-order low-pass node in miniaudio's node graph: a custom node rather
// than ma_lpf_node, so that cutoff changes happen on the audio thread. The
// main thread only stores the wanted cutoff (an atomic); onProcess picks it up
// before filtering and reinits the filter there (reinit with the same order
// keeps the filter state and allocates nothing). Reiniting from the main
// thread instead would race the audio thread processing the same node.
struct AudioFilter {
    ma_node_base node{}; // must stay first: miniaudio hands us the ma_node* of this struct
    ma_lpf lpf{};
    ma_uint32 channels = 0;
    ma_uint32 sampleRate = 0;
    std::atomic<float> target{AudioSystem::kNoFilter}; // written by the main thread
    float applied = AudioSystem::kNoFilter;             // audio thread only
    float cutoff = AudioSystem::kNoFilter;              // main thread's view (last value sent)
};

void SoundDeleter::operator()(ma_sound* s) const
{
    ma_sound_uninit(s); // (= ma_sound_group_uninit for groups)
    delete s;
}

void FilterDeleter::operator()(AudioFilter* f) const
{
    ma_node_uninit(&f->node, nullptr); // detaches it from the graph first
    ma_lpf_uninit(&f->lpf, nullptr);
    delete f;
}

void EngineDeleter::operator()(ma_engine* e) const
{
    ma_engine_uninit(e);
    delete e;
}

SoundPtr openSound(ma_engine* engine, const std::string& file, uint32_t flags, ma_sound* group)
{
    auto sound = std::make_unique<ma_sound>();
    if (ma_sound_init_from_file(engine, file.c_str(), flags, group, nullptr, sound.get()) != MA_SUCCESS) return nullptr;
    return SoundPtr(sound.release()); // initialized: from now on the deleter uninits it
}

namespace {

constexpr ma_uint32 kFilterOrder = 2;

// Audio thread: apply the latest cutoff, then filter.
void processFilter(ma_node* node, const float** in, ma_uint32* frameCountIn, float** out, ma_uint32* frameCountOut)
{
    (void)frameCountIn;
    auto* f = reinterpret_cast<AudioFilter*>(node);
    const float target = f->target.load(std::memory_order_relaxed);
    if (target != f->applied) {
        f->applied = target;
        const ma_lpf_config cfg = ma_lpf_config_init(ma_format_f32, f->channels, f->sampleRate, target, kFilterOrder);
        ma_lpf_reinit(&cfg, &f->lpf);
    }
    ma_lpf_process_pcm_frames(&f->lpf, out[0], in[0], *frameCountOut);
}

ma_node_vtable g_filterVtable = {processFilter, nullptr, 1, 1, 0}; // one input, one output

FilterPtr createFilter(ma_engine* engine)
{
    auto f = std::make_unique<AudioFilter>();
    f->channels = ma_engine_get_channels(engine);
    f->sampleRate = ma_engine_get_sample_rate(engine);
    const float open = std::min(AudioSystem::kNoFilter, f->sampleRate * 0.45f);
    f->target = f->applied = f->cutoff = open;
    const ma_lpf_config lpf = ma_lpf_config_init(ma_format_f32, f->channels, f->sampleRate, open, kFilterOrder);
    if (ma_lpf_init(&lpf, nullptr, &f->lpf) != MA_SUCCESS) return nullptr;
    ma_node_config cfg = ma_node_config_init();
    cfg.vtable = &g_filterVtable;
    cfg.pInputChannels = &f->channels;
    cfg.pOutputChannels = &f->channels;
    if (ma_node_init(ma_engine_get_node_graph(engine), &cfg, nullptr, &f->node) != MA_SUCCESS) {
        ma_lpf_uninit(&f->lpf, nullptr);
        return nullptr;
    }
    return FilterPtr(f.release());
}

// Changes the cutoff: only hands the value to the audio thread (see
// AudioFilter), so a fade can update it every frame.
void setCutoff(ma_engine* engine, AudioFilter* f, float hz)
{
    if (!f) return;
    const float nyquistSafe = ma_engine_get_sample_rate(engine) * 0.45f;
    const float open = std::min(AudioSystem::kNoFilter, nyquistSafe);
    hz = std::clamp(hz, 40.0f, open);
    if (hz == f->cutoff) return;
    f->cutoff = hz;
    f->target.store(hz, std::memory_order_relaxed);
}

// Low-pass interpolation in log-frequency (perceptually even).
float mixCutoff(float a, float b, float t)
{
    return std::exp(std::log(a) + (std::log(b) - std::log(a)) * t);
}

} // namespace

// -----------------------------------------------------------------------------
// AudioSystem
// -----------------------------------------------------------------------------

AudioSystem::AudioSystem() : m_music(std::make_unique<MusicSystem>(*this)) {}

float AudioSystem::parameter(const std::string& name, float fallback) const
{
    const auto it = m_parameters.find(name);
    return it != m_parameters.end() ? it->second : fallback;
}

AudioSystem::~AudioSystem()
{
    shutdown();
}

namespace {

// miniaudio opens sound files itself (also on its streaming threads): give it
// the engine's virtual file system, so sounds play from a packaged game's
// archive like from disk (FileSystem.hpp). Read-only.
struct VfsFile {
    std::unique_ptr<std::istream> in;
};

ma_result vfsOpen(ma_vfs*, const char* path, ma_uint32 mode, ma_vfs_file* file)
{
    if (mode & MA_OPEN_MODE_WRITE) return MA_NOT_IMPLEMENTED;
    std::unique_ptr<std::istream> in = vfs::open(std::filesystem::path(path));
    if (!in) return MA_DOES_NOT_EXIST;
    *file = new VfsFile{std::move(in)};
    return MA_SUCCESS;
}

ma_result vfsOpenW(ma_vfs* v, const wchar_t* path, ma_uint32 mode, ma_vfs_file* file)
{
    return vfsOpen(v, std::filesystem::path(path).string().c_str(), mode, file);
}

ma_result vfsClose(ma_vfs*, ma_vfs_file file)
{
    delete static_cast<VfsFile*>(file);
    return MA_SUCCESS;
}

ma_result vfsRead(ma_vfs*, ma_vfs_file file, void* dst, size_t size, size_t* read)
{
    std::istream& in = *static_cast<VfsFile*>(file)->in;
    in.read(static_cast<char*>(dst), std::streamsize(size));
    const size_t got = size_t(in.gcount());
    if (read) *read = got;
    in.clear(); // (a short read at the end isn't an error)
    return got == 0 && size > 0 ? MA_AT_END : MA_SUCCESS;
}

ma_result vfsWrite(ma_vfs*, ma_vfs_file, const void*, size_t, size_t*) { return MA_NOT_IMPLEMENTED; }

ma_result vfsSeek(ma_vfs*, ma_vfs_file file, ma_int64 offset, ma_seek_origin origin)
{
    std::istream& in = *static_cast<VfsFile*>(file)->in;
    in.clear();
    in.seekg(std::streamoff(offset), origin == ma_seek_origin_start ? std::ios::beg : origin == ma_seek_origin_current ? std::ios::cur : std::ios::end);
    return in.fail() ? MA_BAD_SEEK : MA_SUCCESS;
}

ma_result vfsTell(ma_vfs*, ma_vfs_file file, ma_int64* cursor)
{
    *cursor = ma_int64(static_cast<VfsFile*>(file)->in->tellg());
    return MA_SUCCESS;
}

ma_result vfsInfo(ma_vfs*, ma_vfs_file file, ma_file_info* info)
{
    std::istream& in = *static_cast<VfsFile*>(file)->in;
    const auto at = in.tellg();
    in.seekg(0, std::ios::end);
    info->sizeInBytes = ma_uint64(in.tellg());
    in.seekg(at);
    return MA_SUCCESS;
}

ma_vfs_callbacks g_vfs{vfsOpen, vfsOpenW, vfsClose, vfsRead, vfsWrite, vfsSeek, vfsTell, vfsInfo};

} // namespace

void AudioSystem::init()
{
    auto e = std::make_unique<ma_engine>();
    ma_engine_config config = ma_engine_config_init();
    config.pResourceManagerVFS = &g_vfs; // (sound files through the virtual file system)
    if (ma_engine_init(&config, e.get()) != MA_SUCCESS) {
        log::warn("Audio: no output device available; sound disabled");
        return;
    }
    m_engine.reset(e.release()); // initialized: the deleter uninits it
    for (const char* name : {"SFX", "Ambient", "Weather", "Music", "UI"}) bus(name);
    log::info("Audio: {} Hz, {} channels", ma_engine_get_sample_rate(engine()), ma_engine_get_channels(engine()));
}

void AudioSystem::shutdown()
{
    if (!m_engine) return;
    // Sounds, then the buses they play into, then the engine.
    m_music->release();
    m_oneShots.clear();
    m_buses.clear();
    m_engine.reset();
}

AudioBus& AudioSystem::bus(const std::string& name)
{
    for (auto& b : m_buses) {
        if (b->name == name) return *b;
    }
    auto b = std::make_unique<AudioBus>();
    b->name = name;
    if (m_engine) {
        // sounds -> group -> low-pass -> output
        auto group = std::make_unique<ma_sound>();
        if (ma_sound_group_init(engine(), 0, nullptr, group.get()) == MA_SUCCESS) b->group.reset(group.release());
        b->filter = createFilter(engine());
        if (b->group && b->filter) {
            ma_node_attach_output_bus(b->group.get(), 0, &b->filter->node, 0);
            ma_node_attach_output_bus(&b->filter->node, 0, ma_engine_get_endpoint(engine()), 0);
        }
        if (m_paused && b->group && name != kToolBus) ma_sound_group_stop(b->group.get());
    }
    m_buses.push_back(std::move(b));
    return *m_buses.back();
}

void AudioSystem::setListener(const glm::vec3& p, const glm::vec3& f, const glm::vec3& u)
{
    m_listener = p;
    if (!m_engine) return;
    ma_engine_listener_set_position(engine(), 0, p.x, p.y, p.z);
    ma_engine_listener_set_direction(engine(), 0, f.x, f.y, f.z);
    ma_engine_listener_set_world_up(engine(), 0, u.x, u.y, u.z);
}

void AudioSystem::setPaused(bool paused)
{
    if (paused == m_paused) return;
    m_paused = paused;
    for (auto& b : m_buses) {
        // (A stopped group doesn't read its sounds: they stay where they are.)
        if (b->group && b->name != kToolBus) paused ? ma_sound_group_stop(b->group.get()) : ma_sound_group_start(b->group.get());
    }
}

void AudioSystem::restart(Scene& scene)
{
    m_oneShots.clear();
    scene.forEach<MusicZone>([](MusicZone& z) { z.onDestroy(); }); // (takes its push back)
    m_music->reset();
    scene.forEach<AmbiencePlayer>([](AmbiencePlayer& a) {
        a.onDestroy();
        if (a.isActive()) a.start();
    });
    scene.forEach<AudioSource>([](AudioSource& s) {
        s.stop();
        if (s.playOnStart && s.isActive()) s.play();
    });
    scene.forEach<MusicPlayer>([](MusicPlayer& m) {
        if (m.isActive()) m.start();
    });
}

void AudioSystem::setMasterVolume(float volume)
{
    m_masterVolume = volume;
    if (m_engine) ma_engine_set_volume(engine(), volume);
}

void AudioSystem::playOneShot(const AudioClip& clip, float volume, std::optional<glm::vec3> position, float pitch,
                              const std::string& busName)
{
    OneShotSettings s;
    s.volume = volume;
    s.position = position;
    s.pitch = pitch;
    s.bus = busName;
    playOneShot(clip, s);
}

void AudioSystem::playOneShot(const AudioClip& clip, const OneShotSettings& settings)
{
    if (!m_engine) return;
    SoundPtr owned = openSound(engine(), clip.path(), MA_SOUND_FLAG_DECODE | MA_SOUND_FLAG_ASYNC, bus(settings.bus).group.get());
    if (!owned) {
        log::warn("Audio: failed to load {}", clip.path());
        return;
    }
    ma_sound* sound = owned.get();
    ma_sound_set_volume(sound, settings.volume);
    ma_sound_set_pitch(sound, settings.pitch);
    if (const auto& position = settings.position) {
        ma_sound_set_position(sound, position->x, position->y, position->z);
        if (settings.maxDistance > 0.0f) {
            ma_sound_set_attenuation_model(sound, ma_attenuation_model_linear);
            ma_sound_set_min_distance(sound, settings.minDistance);
            ma_sound_set_max_distance(sound, std::max(settings.maxDistance, settings.minDistance + 0.01f));
        }
    } else {
        ma_sound_set_spatialization_enabled(sound, MA_FALSE);
    }
    ma_sound_start(sound);
    m_oneShots.push_back(std::move(owned));
}

void AudioSystem::update(float dt)
{
    if (!m_engine) return;
    if (!m_paused && !m_music->held()) m_music->update(dt);
    std::erase_if(m_oneShots, [](const SoundPtr& s) { return ma_sound_at_end(s.get()); });

    // Zones: which ones hold the listener, and the strongest effect per bus.
    for (AudioZone* z : m_zones) z->m_inside = z->isActive() && z->contains(m_listener);
    for (auto& b : m_buses) {
        float targetVolume = 1.0f, targetLowpass = kNoFilter, fade = 0.35f;
        for (AudioZone* z : m_zones) {
            if (!z->m_inside) continue;
            for (const AudioZone::Effect& e : z->effects) {
                if (e.bus != b->name) continue;
                targetVolume = std::min(targetVolume, e.volume);
                targetLowpass = std::min(targetLowpass, e.lowpass);
                fade = z->fadeTime;
            }
        }
        // Exponential approach: ~95 % of the way after fadeTime.
        const float k = 1.0f - std::exp(-3.0f * dt / std::max(fade, 0.01f));
        b->zoneVolume += (targetVolume - b->zoneVolume) * k;
        b->zoneLowpass = mixCutoff(b->zoneLowpass, targetLowpass, k);
        if (b->group) ma_sound_group_set_volume(b->group.get(), b->volume * b->zoneVolume);
        setCutoff(engine(), b->filter.get(), std::min(b->lowpass, b->zoneLowpass));
    }
}

void AudioSystem::onGui()
{
    for (auto& b : m_buses) {
        ImGui::PushID(b.get());
        ImGui::SliderFloat(b->name.c_str(), &b->volume, 0.0f, 1.5f);
        ImGui::SameLine();
        ImGui::TextDisabled("x%.2f, %.0f Hz", b->zoneVolume, b->filter ? b->filter->cutoff : 0.0f);
        ImGui::PopID();
    }
    int inside = 0;
    for (AudioZone* z : m_zones) inside += z->m_inside ? 1 : 0;
    ImGui::Text("Zones: %zu (listener inside %d)", m_zones.size(), inside);
    if (!m_parameters.empty() && ImGui::TreeNode("Parameters")) {
        for (auto& [name, value] : m_parameters) ImGui::DragFloat(name.c_str(), &value, 0.01f);
        ImGui::TreePop();
    }
    m_music->onGui();
}

// -----------------------------------------------------------------------------
// ClipPlayer
// -----------------------------------------------------------------------------

// Decoded from the file in memory: that way every format knows its length and
// goes to any place at once (from a stream, Ogg Vorbis does neither).
struct ClipPlayer::Data {
    std::vector<uint8_t> bytes;
    ma_decoder decoder{};
    bool decoding = false;
    ma_uint32 rate = 0;
    ma_uint64 frames = 0;
    SoundPtr sound;

    ~Data()
    {
        sound.reset(); // (reads the decoder)
        if (decoding) ma_decoder_uninit(&decoder);
    }
};

ClipPlayer::ClipPlayer(AudioSystem& audio, std::string bus) : m_audio(audio), m_bus(std::move(bus)) {}
ClipPlayer::~ClipPlayer() = default;

bool ClipPlayer::open(const AudioClip& clip)
{
    close();
    if (!m_audio.available()) return false;
    auto bytes = vfs::read(clip.path());
    if (!bytes || bytes->empty()) return false;
    auto d = std::make_unique<Data>();
    d->bytes = std::move(*bytes);
    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
    d->decoding = ma_decoder_init_memory(d->bytes.data(), d->bytes.size(), &config, &d->decoder) == MA_SUCCESS;
    if (!d->decoding) return false;
    ma_decoder_get_length_in_pcm_frames(&d->decoder, &d->frames);
    d->rate = d->decoder.outputSampleRate;
    auto sound = std::make_unique<ma_sound>();
    if (ma_sound_init_from_data_source(m_audio.engine(), &d->decoder, MA_SOUND_FLAG_NO_SPATIALIZATION, m_audio.bus(m_bus).group.get(), sound.get()) != MA_SUCCESS)
        return false;
    d->sound.reset(sound.release()); // initialized: from now on the deleter uninits it
    m_data = std::move(d);
    return true;
}

void ClipPlayer::close() { m_data.reset(); }

void ClipPlayer::play()
{
    if (m_data) ma_sound_start(m_data->sound.get());
}

void ClipPlayer::pause()
{
    if (m_data) ma_sound_stop(m_data->sound.get());
}

void ClipPlayer::stop()
{
    pause();
    seek(0.0f);
}

bool ClipPlayer::playing() const { return m_data && ma_sound_is_playing(m_data->sound.get()); }

void ClipPlayer::seek(float seconds)
{
    if (!m_data) return;
    const ma_uint64 frame = ma_uint64(std::max(seconds, 0.0f) * double(m_data->rate));
    ma_sound_seek_to_pcm_frame(m_data->sound.get(), m_data->frames ? std::min(frame, m_data->frames) : frame);
}

float ClipPlayer::position() const
{
    ma_uint64 frame = 0;
    if (!m_data || ma_sound_get_cursor_in_pcm_frames(m_data->sound.get(), &frame) != MA_SUCCESS) return 0.0f;
    return float(double(frame) / double(m_data->rate));
}

float ClipPlayer::length() const { return m_data ? float(double(m_data->frames) / double(m_data->rate)) : 0.0f; }

// -----------------------------------------------------------------------------
// AudioZone
// -----------------------------------------------------------------------------

bool AudioZone::contains(const glm::vec3& worldPoint) const
{
    const Transform& t = transform();
    glm::vec3 scale = glm::vec3(glm::length(glm::vec3(t.worldMatrix()[0])), glm::length(glm::vec3(t.worldMatrix()[1])),
                                glm::length(glm::vec3(t.worldMatrix()[2])));
    scale = glm::max(scale, glm::vec3(1e-6f));
    const glm::vec3 local = glm::inverse(t.rotation()) * (worldPoint - t.position()) / scale;
    switch (shape) {
    case Shape::Box: return glm::all(glm::lessThanEqual(glm::abs(local), halfExtents));
    case Shape::Sphere: return glm::length(local) <= radius;
    case Shape::Cylinder: return local.y >= 0.0f && local.y <= height && glm::length(glm::vec2(local.x, local.z)) <= radius;
    }
    return false;
}

void AudioZone::start()
{
    audio().addZone(this);
    m_registered = true;
}

void AudioZone::unregister()
{
    if (m_registered) audio().removeZone(this);
    m_registered = false;
    m_inside = false;
}

void AudioZone::onDestroy() { unregister(); }

AudioZone::~AudioZone() { unregister(); }

// -----------------------------------------------------------------------------
// AudioSource
// -----------------------------------------------------------------------------

AudioSource::~AudioSource()
{
    release();
}

void AudioSource::release()
{
    m_sound.reset(); // (the sound first: it feeds the filter)
    m_filter.reset();
}

void AudioSource::start()
{
    if (playOnStart) play();
}

void AudioSource::play()
{
    AudioSystem& sys = audio();
    if (!sys.available() || !clip) return;
    if (!m_sound) {
        AudioBus& b = sys.bus(bus);
        const bool filtered = occlusion && spatial;
        const ma_uint32 flags = clip->stream() ? MA_SOUND_FLAG_STREAM : MA_SOUND_FLAG_DECODE;
        // Occluded sources get their own low-pass: sound -> filter -> bus.
        m_sound = openSound(sys.engine(), clip->path(), flags, filtered ? nullptr : b.group.get());
        if (!m_sound) {
            log::warn("Audio: failed to load {}", clip->path());
            return;
        }
        if (filtered && (m_filter = createFilter(sys.engine()))) {
            ma_node_attach_output_bus(m_sound.get(), 0, &m_filter->node, 0);
            ma_node_attach_output_bus(&m_filter->node, 0, b.group ? static_cast<ma_node*>(b.group.get()) : ma_engine_get_endpoint(sys.engine()), 0);
        }
    }
    applySettings();
    const glm::vec3 p = transform().position();
    ma_sound_set_position(m_sound.get(), p.x, p.y, p.z);
    ma_sound_seek_to_pcm_frame(m_sound.get(), 0);
    ma_sound_start(m_sound.get());
}

void AudioSource::applySettings()
{
    ma_sound* s = m_sound.get();
    if (!s) return;
    ma_sound_set_volume(s, volume * (1.0f + (occlusionVolume - 1.0f) * m_occluded));
    ma_sound_set_pitch(s, pitch);
    ma_sound_set_looping(s, loop ? MA_TRUE : MA_FALSE);
    ma_sound_set_spatialization_enabled(s, spatial ? MA_TRUE : MA_FALSE);
    ma_sound_set_min_distance(s, minDistance);
    ma_sound_set_max_distance(s, maxDistance);
    ma_sound_set_attenuation_model(s, ma_attenuation_model_linear);
}

void AudioSource::stop()
{
    if (m_sound) ma_sound_stop(m_sound.get());
}

bool AudioSource::isPlaying() const
{
    return m_sound && ma_sound_is_playing(m_sound.get());
}

void AudioSource::updateOcclusion(float dt)
{
    const glm::vec3 listener = audio().listenerPosition();
    const glm::vec3 source = transform().position();
    const float dist = glm::length(source - listener);

    // A few rays per second (staggered per source), to the source and two
    // points beside it: partial blocking (a doorway, a thin post) gives
    // partial muffling.
    m_rayTimer -= dt;
    if (m_rayTimer <= 0.0f) {
        m_rayTimer = 0.12f + 0.04f * static_cast<float>(reinterpret_cast<uintptr_t>(this) % 7) / 7.0f;
        if (dist > maxDistance || dist < 0.5f) {
            m_occlusionTarget = 0.0f;
        } else {
            const glm::vec3 dir = (source - listener) / dist;
            glm::vec3 side = glm::cross(dir, glm::vec3(0, 1, 0));
            side = glm::length(side) > 1e-3f ? glm::normalize(side) * 0.5f : glm::vec3(0.5f, 0, 0);
            const Rigidbody* own = gameObject().getComponent<Rigidbody>();
            int blocked = 0;
            for (const glm::vec3& target : {source, source + side, source - side + glm::vec3(0, 0.4f, 0)}) {
                const glm::vec3 d = target - listener;
                const float len = glm::length(d);
                // Stop short of the source so colliders right at it don't count.
                if (physics().raycast(listener, d / len, std::max(len - 0.6f, 0.0f), own)) ++blocked;
            }
            m_occlusionTarget = static_cast<float>(blocked) / 3.0f;
        }
    }
    m_occluded += (m_occlusionTarget - m_occluded) * (1.0f - std::exp(-dt * 8.0f));

    ma_sound_set_volume(m_sound.get(), volume * (1.0f + (occlusionVolume - 1.0f) * m_occluded));
    setCutoff(audio().engine(), m_filter.get(), mixCutoff(AudioSystem::kNoFilter, occlusionLowpass, m_occluded));
}

void AudioSource::lateUpdate(float dt)
{
    if (!m_sound || !spatial) return;
    const glm::vec3 p = transform().position();
    ma_sound_set_position(m_sound.get(), p.x, p.y, p.z);
    if (occlusion && m_filter) updateOcclusion(dt);
}

void AudioSource::onDestroy()
{
    release();
}

} // namespace ve

// -----------------------------------------------------------------------------
// Reflection
// -----------------------------------------------------------------------------

#include "ve/scene/Reflection.hpp"
#include "ve/assets/AssetManager.hpp"
#include "ve/audio/Music.hpp"

namespace ve {

// Reflection.hpp's std::shared_ptr<AudioClip> fields (stored as the clip's path).
namespace detail {
std::shared_ptr<AudioClip> loadAudioClip(const std::string& path)
{
    try {
        return Engine::get().assets().loadAudio(path);
    } catch (const std::exception&) {
        return nullptr;
    }
}
std::string audioClipPath(const std::shared_ptr<AudioClip>& clip)
{
    return clip ? clip->assetPath() : std::string();
}
} // namespace detail

namespace {

std::vector<FieldChoice> busChoices()
{
    std::vector<FieldChoice> out;
    for (const char* name : {"SFX", "Ambient", "Weather", "Music", "UI"}) out.push_back({name, {}});
    for (const auto& b : Engine::get().audio().buses())
        if (b->name != AudioSystem::kToolBus && std::none_of(out.begin(), out.end(), [&](const FieldChoice& c) { return c.value == b->name; })) out.push_back({b->name, {}});
    return out;
}

std::vector<FieldChoice> parameterChoices()
{
    std::vector<FieldChoice> out{{"*", "what it starts from, instead of 1"}, {"rain", "0..1"}, {"wind", "0..1"}, {"storm", "0..1"}, {"night", "0..1"}};
    for (const auto& [name, value] : Engine::get().audio().parameters())
        if (name != AudioSystem::kTimeOfDay && std::none_of(out.begin(), out.end(), [&](const FieldChoice& c) { return c.value == name; })) out.push_back({name, {}});
    return out;
}

} // namespace

void registerAudioTypes(TypeRegistry& r)
{
    r.add<AudioSource>("AudioSource", [](TypeBuilder<AudioSource>& t) {
        t.category("Audio").about("Plays a sound from the object.");
        t.field("clip", &AudioSource::clip).label("Sound").tooltip("The sound to play.");
        t.field("volume", &AudioSource::volume).range(0.0f, 2.0f).speed(0.01f).tooltip("How loud it is. 0 is silent, 1 is as recorded.");
        t.field("pitch", &AudioSource::pitch).range(0.1f, 4.0f).speed(0.01f)
            .tooltip("Speed and pitch together. 1 is as recorded, 2 is twice as fast and an octave higher.");
        t.field("loop", &AudioSource::loop).tooltip("Repeats the sound until it is stopped.");
        t.field("playOnStart", &AudioSource::playOnStart).label("Start automatically").tooltip("Plays as soon as the object appears. Off waits for game code.");
        t.field("bus", &AudioSource::bus).label("Sound group").choices(busChoices, true).tooltip("The group of sounds it belongs to, whose volume can be changed together.");
        t.field("spatial", &AudioSource::spatial).header("Distance").label("3D sound")
            .tooltip("The sound comes from the object and gets quieter farther away. Off plays it the same everywhere.");
        t.field("minDistance", &AudioSource::minDistance).label("Full volume within").unit("m").range(0.0f, 1000.0f)
            .tooltip("The sound doesn't get louder when the listener is closer than this.");
        t.field("maxDistance", &AudioSource::maxDistance).label("Silent beyond").unit("m").range(0.1f, 1000.0f).tooltip("The sound fades to silence at this distance.");
        t.field("occlusion", &AudioSource::occlusion).header("Obstacles").label("Muffled by obstacles")
            .tooltip("Solid things between the sound and the listener, such as walls and hills, muffle it. 3D sounds only.");
        t.field("occlusionVolume", &AudioSource::occlusionVolume).label("Muffled volume").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much of the volume is left when the sound is fully blocked.");
        t.field("occlusionLowpass", &AudioSource::occlusionLowpass).label("Muffled cutoff").unit("Hz").range(50.0f, 20000.0f).speed(10.0f)
            .tooltip("Removes tones above this when the sound is fully blocked. Lower sounds duller.");
        t.onChanged([](AudioSource& s) { s.applySettings(); });
    });
    r.add<AudioZone>("AudioZone", [](TypeBuilder<AudioZone>& t) {
        t.category("Audio").about("Changes how groups of sounds are heard while the listener is inside, such as quieter rain in a hut.");
        t.enumField("shape", &AudioZone::shape, {"Box", "Sphere", "Cylinder"})
            .tooltip("Shape of the zone. A cylinder stands on the object, the others are centered on it.");
        t.field("halfExtents", &AudioZone::halfExtents).label("Half size").unit("m").range(0.0f, 1000.0f)
            .tooltip("Box only: the distance from its center to each side, in meters.");
        t.field("radius", &AudioZone::radius).unit("m").range(0.0f, 1000.0f).tooltip("Sphere and cylinder only: the distance from the center to the edge.");
        t.field("height", &AudioZone::height).unit("m").range(0.0f, 1000.0f).tooltip("Cylinder only: how tall it is, from the object up.");
        t.field("fadeTime", &AudioZone::fadeTime).header("Sound").unit("s").range(0.0f, 10.0f).speed(0.01f)
            .tooltip("How long the change takes when the listener enters or leaves.");
        t.property(
             "effects", FieldKind::Json,
             [](const AudioZone& z) {
                 Json a = Json::array();
                 for (const auto& e : z.effects) a.push_back({{"bus", e.bus}, {"volume", e.volume}, {"lowpass", e.lowpass}});
                 return a;
             },
             [](AudioZone& z, const Json& j) {
                 if (!j.is_array()) return;
                 z.effects.clear();
                 for (const auto& e : j) {
                     AudioZone::Effect fx;
                     fx.bus = e.value("bus", std::string("Weather"));
                     fx.volume = e.value("volume", 1.0f);
                     fx.lowpass = e.value("lowpass", AudioSystem::kNoFilter);
                     z.effects.push_back(fx);
                 }
             })
            .tooltip("What changes for each sound group: its volume, and the tone in Hz above which it is cut. "
                     "[{\"bus\": \"Weather\", \"volume\": 0.3, \"lowpass\": 450}]");
    });
    r.add<AmbiencePlayer>("AmbiencePlayer", [](TypeBuilder<AmbiencePlayer>& t) {
        t.category("Audio").about("Plays the background sounds of the scene, such as wind, birds and insects.");
        t.field("layers", &AmbiencePlayer::layers).assetList(".ambience").tooltip("The ambient layers to play. Each one's file says when and where it is heard.");
        t.field("volume", &AmbiencePlayer::volume).range(0.0f, 2.0f).speed(0.01f).tooltip("How loud all layers are together. It multiplies each layer's own volume.");
    });
    r.add<AmbientLayer>("AmbientLayer", [](TypeBuilder<AmbientLayer>& t) {
        t.about("One background sound of a scene, heard at the hours and in the places you choose.");
        t.category("Audio").asset({.extension = ".ambience", .title = "Ambient layer", .folder = "ambience", .color = {0.45f, 0.78f, 0.76f},
                                   .about = "Heard in the scenes whose ambience player lists it, at the hours and in the biomes given here."});
        t.field("loop", &AmbientLayer::loop).label("Looping sound").assets(".wav .ogg .mp3 .flac")
            .tooltip("Plays all the time, the same in every direction. Empty is none.");
        t.field("volume", &AmbientLayer::volume).range(0.0f, 2.0f).speed(0.01f).tooltip("How loud the layer is. 0 is silent, 1 is as recorded.");
        t.field("fadeTime", &AmbientLayer::fadeTime).unit("s").range(0.0f, 60.0f).speed(0.05f)
            .tooltip("How long it takes to follow a change, such as walking into another biome.");
        t.field("bus", &AmbientLayer::bus).label("Sound group").choices(busChoices, true)
            .tooltip("The group of sounds it belongs to. Audio zones can make a whole group quieter indoors.");
        t.field("oneShots", &AmbientLayer::oneShots).header("Random sounds").label("Sounds").assetList(".wav .ogg .mp3 .flac")
            .tooltip("Played one at a time, at random moments and places around the listener.");
        t.field("interval", &AmbientLayer::interval).label("Time between").unit("s").fromTo().range(0.05f, 3600.0f).speed(0.05f)
            .tooltip("The wait between two sounds is a random time in this range. It gets longer where the layer is quieter.");
        t.field("distance", &AmbientLayer::distance).unit("m").fromTo().range(0.0f, 1000.0f)
            .tooltip("How far from the listener the sounds are. If the second number is 0, they have no direction.");
        t.field("heightRange", &AmbientLayer::heightRange).label("Maximum height").unit("m").range(0.0f, 100.0f).speed(0.05f)
            .tooltip("The sounds come from up to this far above the listener.");
        t.field("pitchVariation", &AmbientLayer::pitchVariation).range(0.0f, 1.0f).speed(0.005f)
            .tooltip("Plays each sound a little higher or lower. 0.08 is up to 8% either way, 0 is always the same.");
        t.field("volumeVariation", &AmbientLayer::volumeVariation).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("Plays some sounds quieter. 0.3 is up to 30% quieter, 0 is always the same.");
        t.field("fromHour", &AmbientLayer::fromHour).header("When and where").unit("h").range(0.0f, 24.0f).speed(0.05f)
            .tooltip("The time of day it starts. It can be later than the end, to play through the night.");
        t.field("toHour", &AmbientLayer::toHour).unit("h").range(0.0f, 24.0f).speed(0.05f).tooltip("The time of day it ends. From 0 to 24 is always.");
        t.field("hourFade", &AmbientLayer::hourFade).label("Hour fade").unit("h").range(0.0f, 12.0f).speed(0.05f)
            .tooltip("How many hours of the day it takes to fade in at the start and out at the end.");
        t.field("biomes", &AmbientLayer::biomes).weights("Volume", -1.0f, 1.0f).choices(AmbientLayer::biomeChoices)
            .tooltip("How loud it is in each of the terrain's biomes. Empty is everywhere.");
        t.field("biomeRadius", &AmbientLayer::biomeRadius).label("Biome blending").unit("m").range(0.0f, 500.0f)
            .tooltip("How far around the listener the biomes count. Higher changes more gradually at a border.");
        t.field("parameters", &AmbientLayer::parameters)
            .weights("Multiplier", -10.0f, 10.0f)
            .choices(parameterChoices, true)
            .tooltip("What makes it louder or quieter. Rain at -1 is silent in full rain. * is the level it starts from, 1 if not listed: "
                     "* at 0 and danger at 1 plays only in danger.");
    });
    r.add<MusicPlayer>("MusicPlayer", [](TypeBuilder<MusicPlayer>& t) {
        t.category("Audio").about("The music of the scene: the moods it has, and the one it starts with.");
        t.field("moods", &MusicPlayer::moods).assetList(".mood").tooltip("The music moods this scene can play. A mood is called by its file's name.");
        t.field("mood", &MusicPlayer::mood).choicesOf<MusicPlayer>([](const MusicPlayer& m) {
            std::vector<FieldChoice> names;
            for (const std::string& n : m.moodNames()) names.push_back({n, {}});
            return names;
        }).label("Starting mood").tooltip("Plays when the scene starts. Empty is silence until the game chooses one.");
        t.field("volume", &MusicPlayer::volume).range(0.0f, 2.0f).speed(0.01f).tooltip("How loud all the music is. It multiplies each mood's own volume.");
        t.onChanged([](MusicPlayer& m) { m.apply(); });
    });
    r.add<MusicMood>("MusicMood", [](TypeBuilder<MusicMood>& t) {
        t.about("A playlist for one mood of the game, such as exploring or fighting.");
        t.category("Audio").asset({.extension = ".mood", .title = "Music mood", .folder = "music", .badge = "MUS", .color = {0.86f, 0.55f, 0.75f},
                                   .about = "Plays in the scenes whose music player lists it, while it is their mood. Code and music zones call it by the file's name."});
        t.property("tracks", FieldKind::String, [](const MusicMood& m) {
             std::string all;
             for (const std::string& track : m.tracks) all += (all.empty() ? "" : "; ") + track;
             return Json(all);
         }, [](MusicMood& m, const Json& j) {
             if (j.is_string()) m.tracks = str::split(j.get<std::string>(), ';');
         }).assetList(".wav .ogg .mp3 .flac").tooltip("The music to play, one after another. Empty is silence.");
        t.field("shuffle", &MusicMood::shuffle).tooltip("Plays the tracks in random order. None repeats until all have played.");
        t.field("volume", &MusicMood::volume).range(0.0f, 2.0f).speed(0.01f).tooltip("How loud this mood is. 0 is silent, 1 is as recorded.");
        t.field("fadeIn", &MusicMood::fadeIn).label("Fade-in time").unit("s").range(0.0f, 60.0f).speed(0.05f)
            .tooltip("How long it takes to change from the previous mood to this one.");
        t.field("gap", &MusicMood::gap).label("Pause between tracks").unit("s").fromTo().range(0.0f, 3600.0f)
            .tooltip("The silence after a track is a random time in this range.");
    });
    r.add<MusicZone>("MusicZone", [](TypeBuilder<MusicZone>& t) {
        t.category("Audio").about("Changes the music while the listener is inside.");
        t.field("mood", &MusicZone::mood).choices(musicMoodChoices).tooltip("The music mood that plays in the zone. The scene's music player must list it.");
        t.field("radius", &MusicZone::radius).unit("m").range(0.0f, 10000.0f).tooltip("How far the zone reaches from the object.");
        t.field("height", &MusicZone::height).unit("m").range(0.0f, 10000.0f).tooltip("Makes the zone a cylinder this tall, from the object up. 0 is a sphere.");
        t.field("exitMargin", &MusicZone::exitMargin).unit("m").range(0.0f, 100.0f)
            .tooltip("How much farther out the listener must go before the music changes back. Keeps it from switching at the edge.");
        t.field("priority", &MusicZone::priority).tooltip("Where several moods want to play, the highest number wins. Give combat music more.");
    });
}

} // namespace ve
