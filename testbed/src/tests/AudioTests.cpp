// Sound: what a zone, a wall and a mood do to it. Needs an audio device; the clips are silence.

#include "TestUtil.hpp"

#include <ve/audio/Audio.hpp>
#include <ve/audio/Music.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace tb;

/// Opens the device for the test (the testbed runs without sound) and writes a second of silence to play.
class Sound : public Test {
protected:
    std::filesystem::path m_file = std::filesystem::temp_directory_path() / "ve_testbed_silence.wav";
    ve::AudioSystem& audio() const { return ve::GameObject::audio(); }

    /// Whether there is something to play on; if not, the test passes saying so.
    bool open(Context& ctx)
    {
        if (!audio().available()) audio().init();
        if (!audio().available()) {
            ctx.check("no audio device: nothing checked", true);
            ctx.pass();
            return false;
        }
        std::ofstream out(m_file, std::ios::binary);
        const auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
        const auto u16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
        constexpr uint32_t kRate = 8000;
        out << "RIFF";
        u32(36 + kRate * 2);
        out << "WAVEfmt ";
        u32(16);
        u16(1);
        u16(1);
        u32(kRate);
        u32(kRate * 2);
        u16(2);
        u16(16);
        out << "data";
        u32(kRate * 2);
        for (uint32_t i = 0; i < kRate; ++i) u16(0);
        return true;
    }
    ~Sound() override
    {
        std::error_code ec;
        std::filesystem::remove(m_file, ec);
    }
};

class ZonesAndWalls : public Sound {
    ve::AudioZone* m_zone = nullptr;
    ve::AudioSource* m_open = nullptr;
    ve::AudioSource* m_hidden = nullptr;
    void setup(Context& ctx) override
    {
        if (!open(ctx)) return;
        m_zone = &ctx.spawn("Hut").addComponent<ve::AudioZone>();
        m_zone->shape = ve::AudioZone::Shape::Cylinder;
        m_zone->radius = 2.5f;
        m_zone->effects = {{"TestbedWeather", 0.35f, 500.0f}};
        audio().bus("TestbedWeather");
        box(ctx, "Wall", {-10.0f, 2.0f, 0.0f}, {0.2f, 2.0f, 4.0f}, {0.6f, 0.5f, 0.4f, 1.0f}, ve::BodyType::Static);
        auto source = [&](const char* name, float x) {
            ve::GameObject& o = ctx.spawn(name);
            o.transform().setPosition({x, 1.5f, 0.0f});
            auto& s = o.addComponent<ve::AudioSource>(std::make_shared<ve::AudioClip>(m_file.string(), false));
            s.loop = s.occlusion = true;
            s.play();
            return &s;
        };
        m_open = source("In the open", 12.0f);
        m_hidden = source("Behind the wall", -14.0f);
        ctx.lookAt({0.0f, 1.5f, 0.0f}, {0.0f, 1.5f, -5.0f});
    }
    void update(Context& ctx, float) override
    {
        const ve::AudioBus& bus = audio().bus("TestbedWeather");
        if (ctx.frame() == 60) {
            ctx.check("inside the zone: quieter and muffled", m_zone->listenerInside() && std::abs(bus.zoneVolume - 0.35f) < 0.03f && bus.zoneLowpass < 700.0f,
                      "x" + fmt(bus.zoneVolume, 2) + ", " + fmt(bus.zoneLowpass, 0) + " Hz");
            ctx.check("a wall muffles what is behind it", m_hidden->occluded() > 0.9f && m_open->occluded() < 0.05f, fmt(m_hidden->occluded(), 2) + " and " + fmt(m_open->occluded(), 2));
            ctx.lookAt({6.0f, 1.5f, 0.0f}, {6.0f, 1.5f, -5.0f});
        }
        if (ctx.frame() < 120) return;
        ctx.check("outside it is as before", !m_zone->listenerInside() && bus.zoneVolume > 0.95f && bus.zoneLowpass > 15000.0f, "x" + fmt(bus.zoneVolume, 2) + ", " + fmt(bus.zoneLowpass, 0) + " Hz");
        ctx.pass();
    }
};
TB_TEST(ZonesAndWalls, "audio.zones", "AudioZone changes a bus while the listener is inside; walls muffle a source behind them");

class SceneMusic : public Sound {
    std::filesystem::path m_other = std::filesystem::temp_directory_path() / "ve_testbed_silence2.wav";
    ve::GameObject* m_scene = nullptr;


    ve::MusicPlayer& music() const { return audio().music(); }
    bool heard(const std::filesystem::path& track) const
    {
        const auto tracks = music().audibleTracks();
        return std::find(tracks.begin(), tracks.end(), track.string()) != tracks.end();
    }
    /// Closes the scene that is open and opens one with a mood of the same name.
    void open(Context& ctx, const std::filesystem::path& track, bool playOnStart)
    {
        if (m_scene) m_scene->destroy();
        m_scene = &ctx.spawn("TestbedExplore");
        auto& mood = m_scene->addComponent<ve::MusicMood>();
        mood.tracks = track.string();
        mood.fadeIn = 0.1f;
        mood.gap = glm::vec2(0.0f);
        mood.playOnStart = playOnStart;
    }
    void setup(Context& ctx) override
    {
        if (!Sound::open(ctx)) return;
        std::error_code ec;
        std::filesystem::copy_file(m_file, m_other, std::filesystem::copy_options::overwrite_existing, ec);
        open(ctx, m_file, true);
    }
    void update(Context& ctx, float) override
    {
        switch (ctx.frame()) {
        case 20:
            ctx.check("the scene's music plays", heard(m_file) && music().baseMood() == "TestbedExplore", music().currentTrack());
            open(ctx, m_file, true);
            break;
        case 25:
            ctx.check("the next scene has the same track: it carries on", heard(m_file) && music().audibleTracks().size() == 1 && music().currentTrack() == m_file.string());
            open(ctx, m_other, true);
            break;
        case 60:
            ctx.check("another track takes its place", heard(m_other) && !heard(m_file) && music().currentTrack() == m_other.string(), music().currentTrack());
            open(ctx, m_file, false);
            break;
        case 200:
            ctx.check("a scene that starts none is silent", music().audibleTracks().empty() && music().baseMood().empty() && music().currentMood().empty(), music().currentTrack());
            music().setMood("TestbedExplore");
            break;
        case 220:
            ctx.check("its mood can still be chosen", heard(m_file));
            m_scene->setName("TestbedRenamed");
            break;
        case 240:
            ctx.check("a mood that is renamed stays the base mood", music().baseMood() == "TestbedRenamed" && music().currentTrack() == m_file.string(), music().baseMood());
            m_scene->destroy();
            break;
        case 380:
            ctx.check("without a scene there is no music", music().audibleTracks().empty() && music().baseMood().empty());
            ctx.pass();
            break;
        default: break;
        }
    }

public:
    ~SceneMusic() override
    {
        std::error_code ec;
        std::filesystem::remove(m_other, ec);
    }
};
TB_TEST(SceneMusic, "audio.scene_music", "The music of a scene that is closed stops, unless the next one has the same track");

class Moods : public Sound {
    void setup(Context& ctx) override
    {
        if (!open(ctx)) return;
        ve::MusicPlayer& music = audio().music();
        for (const char* name : {"TestbedCalm", "TestbedTense", "TestbedFight"}) {
            ve::MusicMoodDesc mood;
            mood.name = name;
            mood.tracks = {m_file.string()};
            mood.fadeIn = 0.1f;
            mood.gap = glm::vec2(0.0f);
            music.addMood(mood);
        }
        music.setMood("TestbedCalm");
    }
    void update(Context& ctx, float) override
    {
        ve::MusicPlayer& music = audio().music();
        if (ctx.frame() < 10) return;
        ctx.check("the base mood plays its track", music.currentMood() == "TestbedCalm" && !music.currentTrack().empty(), music.currentTrack());
        music.pushMood("TestbedFight", 10);
        music.pushMood("TestbedTense", 5);
        ctx.check("the highest priority wins, not the latest", music.currentMood() == "TestbedFight", music.currentMood());
        music.pushMood("TestbedFight", 10);
        music.popMood("TestbedFight");
        ctx.check("pushed twice, popped once: it stays", music.currentMood() == "TestbedFight");
        music.popMood("TestbedFight");
        ctx.check("then the next one down", music.currentMood() == "TestbedTense", music.currentMood());
        music.popMood("TestbedTense");
        ctx.check("and back to the base", music.currentMood() == "TestbedCalm", music.currentMood());
        for (const char* name : {"TestbedCalm", "TestbedTense", "TestbedFight"}) music.removeMood(name);
        music.setMood("");
        ctx.pass();
    }
};
TB_TEST(Moods, "audio.music", "MusicPlayer: a base mood, and moods pushed over it by priority");

} // namespace
