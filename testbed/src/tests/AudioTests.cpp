// Sound: what a zone, a wall and a mood do to it. Needs an audio device; the clips are silence.

#include "TestUtil.hpp"

#include <ve/assets/AudioCook.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/audio/Ambience.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/audio/Music.hpp>
#include <ve/core/Engine.hpp>
#include <vfx/EffectPlayer.hpp>
#include <vfx/Vfx.hpp>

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
/// A ClipPlayer on a second of silence: plays, pauses, goes elsewhere, ends, starts again.
class Player : public Sound {
    std::unique_ptr<ve::ClipPlayer> m_player;
    float m_held = 0.0f;
    int m_phase = 0, m_from = 0;
    void setup(Context& ctx) override
    {
        if (!open(ctx)) return;
        m_player = std::make_unique<ve::ClipPlayer>(audio());
        ctx.check("nothing yet", !m_player->isOpen() && !m_player->playing() && m_player->length() == 0.0f);
        ctx.check("a file that isn't there", !m_player->open(ve::AudioClip("no_such_file.wav", false)) && !m_player->isOpen());
        // (What loadAudio gives for most files: a cooked copy, in a format that is awkward to move through.)
        const std::filesystem::path ogg = m_file.parent_path() / "ve_testbed_silence.ogg";
        const ve::AudioCookResult cooked = ve::cookAudio(m_file, {}, ogg);
        const bool opened = cooked.ok && m_player->open(ve::AudioClip(ogg.string(), false));
        m_player->seek(0.7f);
        ctx.check("a cooked sound knows its length, and goes to a place in it", opened && std::abs(m_player->length() - 1.0f) < 0.05f && std::abs(m_player->position() - 0.7f) < 0.01f,
                  cooked.error + fmt(m_player->length(), 3) + " s, at " + fmt(m_player->position(), 3));
        m_player->play(); // (ended by the next)
        const bool wav = m_player->open(ve::AudioClip(m_file.string(), false));
        ctx.check("a second long", wav && std::abs(m_player->length() - 1.0f) < 0.01f, fmt(m_player->length(), 3));
        std::error_code ec;
        ctx.check("the file before is let go", std::filesystem::remove(ogg, ec));
        ctx.check("it waits at the start", !m_player->playing() && m_player->position() == 0.0f);
        m_player->play();
    }
    void update(Context& ctx, float) override
    {
        if (!m_player) return;
        const float at = m_player->position();
        switch (m_phase) {
        case 0: // (in the device's time, not the frames')
            if (at <= 0.1f) return;
            m_player->pause();
            m_held = m_player->position();
            m_from = ctx.frame();
            break;
        case 1:
            if (ctx.frame() < m_from + 30) return;
            ctx.check("paused, it stays where it is", !m_player->playing() && std::abs(at - m_held) < 0.05f, fmt(m_held, 2) + " -> " + fmt(at, 2));
            m_player->seek(0.8f);
            ctx.check("somewhere else, still paused", std::abs(m_player->position() - 0.8f) < 0.01f && !m_player->playing());
            audio().setPaused(true); // (a tool's sounds go on)
            m_player->play();
            break;
        case 2:
            if (m_player->playing()) return;
            audio().setPaused(false);
            ctx.check("played to its end from there", at > 0.95f, fmt(at, 2));
            m_player->play();
            ctx.check("then from the start", m_player->playing() && m_player->position() < 0.5f);
            m_player->stop();
            ctx.check("stopped: back at the start", !m_player->playing() && m_player->position() == 0.0f);
            m_player.reset();
            ctx.pass();
            return;
        }
        ++m_phase;
    }
    ~Player() override { audio().setPaused(false); }
};
TB_TEST(Player, "audio.clip_player", "ClipPlayer: one sound that is paused, moved through and stopped");

TB_TEST(ZonesAndWalls, "audio.zones", "AudioZone changes a bus while the listener is inside; walls muffle a source behind them");

/// A data file that is only in memory: an asset path nothing is at.
void memoryAsset(const std::string& path, ve::Json content) { ve::DataAssets::set(path, std::move(content)); }

class SceneMusic : public Sound {
    std::filesystem::path m_other = std::filesystem::temp_directory_path() / "ve_testbed_silence2.wav";
    ve::GameObject* m_scene = nullptr;

    ve::MusicSystem& music() const { return audio().music(); }
    bool heard(const std::filesystem::path& track) const
    {
        const auto tracks = music().audibleTracks();
        return std::find(tracks.begin(), tracks.end(), track.string()) != tracks.end();
    }
    static ve::Json mood(const std::filesystem::path& track) { return {{"tracks", track.string()}, {"fadeIn", 0.1f}, {"gap", {0.0f, 0.0f}}}; }
    /// Closes the scene that is open and opens one whose player lists this mood.
    void open(Context& ctx, const char* file, const char* start)
    {
        if (m_scene) m_scene->destroy();
        m_scene = &ctx.spawn("Music");
        auto& player = m_scene->addComponent<ve::MusicPlayer>();
        player.moods = file;
        player.mood = start;
    }
    void setup(Context& ctx) override
    {
        if (!Sound::open(ctx)) return;
        std::error_code ec;
        std::filesystem::copy_file(m_file, m_other, std::filesystem::copy_options::overwrite_existing, ec);
        memoryAsset("testbed/TestbedExplore.mood", mood(m_file));
        memoryAsset("testbed/other/TestbedExplore.mood", mood(m_other)); // (the same name, another scene's)
        memoryAsset("testbed/TestbedFight.mood", mood(m_other));
        open(ctx, "testbed/TestbedExplore.mood", "TestbedExplore");
    }
    void update(Context& ctx, float) override
    {
        ve::MusicPlayer* player = ve::MusicPlayer::find(ve::GameObject::engine().scene());
        switch (ctx.frame()) {
        case 20:
            ctx.check("the scene's music plays", heard(m_file) && music().baseMood() == "TestbedExplore", music().currentTrack());
            open(ctx, "testbed/TestbedExplore.mood", "TestbedExplore");
            break;
        case 25:
            ctx.check("the next scene has the same track: it carries on", heard(m_file) && music().audibleTracks().size() == 1 && music().currentTrack() == m_file.string());
            open(ctx, "testbed/other/TestbedExplore.mood", "TestbedExplore");
            break;
        case 60:
            ctx.check("another track takes its place", heard(m_other) && !heard(m_file) && music().currentTrack() == m_other.string(), music().currentTrack());
            open(ctx, "testbed/TestbedExplore.mood; testbed/TestbedFight.mood", "");
            break;
        case 200:
            ctx.check("a scene that starts none is silent", music().audibleTracks().empty() && music().baseMood().empty() && music().currentMood().empty(), music().currentTrack());
            if (!ctx.check("a scene's player is found", player && player->moodNames() == std::vector<std::string>{"TestbedExplore", "TestbedFight"})) return ctx.fail("no player");
            player->setMood("TestbedExplore");
            break;
        case 220:
            ctx.check("code sets its mood", player->currentMood() == "TestbedExplore" && heard(m_file));
            player->pushMood("TestbedFight", 5);
            ctx.check("or pushes one over it", player->currentMood() == "TestbedFight");
            player->popMood("TestbedFight");
            player->setMood("Nonsense");
            ctx.check("a mood it doesn't list is refused", player->currentMood() == "TestbedExplore", player->currentMood());
            memoryAsset("testbed/TestbedExplore.mood", {{"tracks", m_file.string()}, {"volume", 0.25f}});
            player->volume = 0.5f;
            break;
        case 225:
            ctx.check("an edited mood file counts at once, times the player's volume", music().mood("TestbedExplore") && std::abs(music().mood("TestbedExplore")->volume - 0.125f) < 1e-4f);
            player->moods = "testbed/TestbedFight.mood";
            break;
        case 230:
            ctx.check("a mood that is taken off the list is gone", !music().mood("TestbedExplore") && music().mood("TestbedFight") && music().baseMood().empty());
            player->setMood("testbed/TestbedFight.mood");
            ctx.check("a mood can be named by its file", player->currentMood() == "TestbedFight");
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
TB_TEST(SceneMusic, "audio.scene_music", "MusicPlayer: a scene's moods are files it lists; code changes the mood; the next scene takes over");

class SceneAmbience : public Sound {
    ve::AmbiencePlayer* m_player = nullptr;
    void setup(Context& ctx) override
    {
        if (!Sound::open(ctx)) return;
        memoryAsset("testbed/Crickets.ambience", {{"loop", m_file.string()}, {"fadeTime", 0.05f}});
        memoryAsset("testbed/Danger.ambience", {{"loop", m_file.string()}, {"fadeTime", 0.05f}, {"parameters", "*:0, testbedDanger:1"}});
        m_player = &ctx.spawn("Ambience").addComponent<ve::AmbiencePlayer>();
        m_player->layers = "testbed/Crickets.ambience; testbed/Danger.ambience";
    }
    void update(Context& ctx, float) override
    {
        switch (ctx.frame()) {
        case 20:
            ctx.check("the player is found", ve::AmbiencePlayer::find(ve::GameObject::engine().scene()) == m_player && m_player->layerNames() == std::vector<std::string>{"Crickets", "Danger"});
            ctx.check("a layer plays, one without its parameter waits", m_player->playing("Crickets") && m_player->level("Crickets") > 0.99f && !m_player->playing("Danger"));
            audio().setParameter("testbedDanger", 1.0f);
            m_player->setLayerOn("Crickets", false);
            break;
        case 80:
            ctx.check("code switches one off, a parameter another on", !m_player->playing("Crickets") && !m_player->layerOn("Crickets") && m_player->playing("Danger"), fmt(m_player->level("Crickets"), 3));
            m_player->setLayerOn("Crickets", true);
            memoryAsset("testbed/Danger.ambience", {{"loop", m_file.string()}, {"fadeTime", 0.05f}, {"volume", 0.0f}});
            break;
        case 140:
            ctx.check("an edited file counts at once", m_player->playing("Crickets") && !m_player->playing("Danger"));
            m_player->layers = "testbed/Danger.ambience";
            break;
        case 145:
            ctx.check("a layer that is taken off the list ends", !m_player->playing("Crickets") && m_player->level("Crickets") == 0.0f);
            audio().setParameter("testbedDanger", 0.0f);
            ctx.pass();
            break;
        default: break;
        }
    }
};
TB_TEST(SceneAmbience, "audio.scene_ambience", "AmbiencePlayer: plays the layers it lists, which are files; single ones can be switched");

class Moods : public Sound {
    void setup(Context& ctx) override
    {
        if (!open(ctx)) return;
        ve::MusicSystem& music = audio().music();
        for (const char* name : {"TestbedCalm", "TestbedTense", "TestbedFight"}) {
            ve::MusicMood mood;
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
        ve::MusicSystem& music = audio().music();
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
TB_TEST(Moods, "audio.music", "MusicSystem: a base mood, and moods pushed over it by priority");

/// An effect file's sound: it goes on for its layer's length, where the effect is.
class EffectSound : public Sound {
    bool m_heard = false;
    void setup(Context& ctx) override
    {
        if (!open(ctx)) return;
        vfx::registerTypes();
        ve::DataAssets::set("effects/made_by_test_sound.effect", {{"duration", 1.0f}, {"layers", ve::Json::array({{{"type", "Sound"}, {"name", "Hiss"}, {"length", 0.5f},
                            {"fields", {{"clips", m_file.generic_string()}, {"loop", true}, {"volume", 0.5f}}}}})}});
        vfx::play("effects/made_by_test_sound.effect", {3.0f, 1.0f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 0.25f || (m_heard && ctx.time() < 0.9f)) return;
        int playing = 0;
        glm::vec3 at(0.0f);
        ve::Engine::get().scene().forEachActive<ve::AudioSource>([&](ve::AudioSource& s) {
            playing += s.isPlaying() && s.loop && s.volume == 0.5f ? 1 : 0;
            at = glm::vec3(s.transform().worldMatrix()[3]);
        });
        if (!m_heard) {
            m_heard = true;
            ctx.check("it is heard where the effect is", playing == 1 && glm::distance(at, glm::vec3(3.0f, 1.0f, 0.0f)) < 0.01f, std::to_string(playing));
            return;
        }
        ctx.check("and ends with its layer", playing == 0, std::to_string(playing));
        ctx.pass();
    }
};
TB_TEST(EffectSound, "audio.effect_sound", "The sound layer of an effect file");

} // namespace
