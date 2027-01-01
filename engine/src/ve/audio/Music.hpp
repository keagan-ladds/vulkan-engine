#pragma once

// =============================================================================
// Music - moods (playlists) with crossfades, a mood stack and stingers.
//
//   MusicMood    a ".mood" file: a playlist and how it is played
//   MusicPlayer  a component: the moods a scene has, and the one it starts with
//   MusicZone    a component: another mood while the listener is there
//   MusicSystem  what plays them (audio().music()), one for the whole game
//
// A mood is a playlist: tracks, shuffle, a silent gap between tracks, a volume
// and a fade time. Exactly one mood plays at a time: the base mood (setMood),
// unless something pushed an override (pushMood), e.g. combat. The highest
// priority push wins (the latest one on ties); popping it returns to whatever
// is underneath, crossfading. A mood that comes back within a few seconds
// resumes its track instead of starting a new one.
//
//   auto& music = audio().music();
//   music.addMood({.name = "Combat", .tracks = {"audio/fight.ogg"}, .fadeIn = 1.0f}); // (or by a scene's MusicPlayer)
//   music.setMood("Explore");             // the base mood
//   music.pushMood("Combat", 10);         // a fight starts (priority 10)...
//   music.popMood("Combat");              // ...and ends: back to Explore
//   music.stinger("audio/victory.ogg");   // plays over the music, which ducks
//
// Everything plays on the "Music" bus, which AudioZones leave alone unless
// they list it.
// =============================================================================

#include "ve/audio/Audio.hpp" // SoundPtr
#include "ve/scene/FieldList.hpp"
#include "ve/scene/GameObject.hpp"

#include <glm/glm.hpp>

#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

struct ma_sound;

namespace ve {

class AudioSystem;

/// The names of the moods that the open scene's MusicPlayers list, with their files (FieldRef::choices).
std::vector<FieldChoice> musicMoodChoices();

/// A music mood: a playlist with its own volume, crossfade time and gaps. A ".mood" file holds one.
struct MusicMood {
    std::string name;                ///< Identifies the mood (setMood / pushMood use it). Not in the file: a MusicPlayer calls it by the file's name.
    std::vector<std::string> tracks; ///< Asset paths of the tracks; empty = the mood is silence.
    bool shuffle = true;             ///< Play the tracks in a shuffled order (no repeat until all played).
    float volume = 1.0f;             ///< Linear volume of this mood's tracks (0..1, before MusicSystem::setVolume).
    float fadeIn = 3.0f;             ///< Seconds to crossfade into this mood when it becomes the playing one.
    glm::vec2 gap{8.0f, 25.0f};      ///< Seconds of silence between tracks: random in [x, y].
};

using MusicMoodDesc [[deprecated("use MusicMood")]] = MusicMood; ///< What MusicMood was called before.

/// Plays music by mood: one mood at a time, crossfaded, with a stack of
/// overrides and one-shot stingers. Owned by the AudioSystem (`audio().music()`).
/// Main thread only.
class MusicSystem {
public:
    /// Created by the AudioSystem; games use `audio().music()`.
    explicit MusicSystem(AudioSystem& audio) : m_audio(audio) {}
    ~MusicSystem() { release(); }

    /// Adds a mood, or replaces the one with the same name (a track of it that
    /// is playing keeps playing).
    void addMood(MusicMood mood);
    /// Removes a mood. Its track fades out within 2 s and, if it was the base mood, there is
    /// none any more. Added again meanwhile with that track in its list, the track carries on
    /// (the next scene has the same music).
    void removeMood(const std::string& name);
    /// The mood called `name`, or null.
    const MusicMood* mood(const std::string& name) const;

    /// Sets the base mood: what plays when no pushed mood overrides it.
    /// @param name the mood's name; "" = silence.
    /// @param fade crossfade time in seconds; < 0 = the new mood's own fadeIn.
    void setMood(const std::string& name, float fade = -1.0f);
    /// The base mood set by setMood ("" = silence).
    const std::string& baseMood() const { return m_base; }
    /// Overrides the base mood until popped (combat, a zone, a cutscene).
    /// Pushes of the same name are counted (two zones and a fight can push the
    /// same mood); it stays until each push is popped.
    /// @param name the mood to play.
    /// @param priority the highest-priority push plays; ties go to the latest push.
    /// @param fade crossfade time in seconds; < 0 = the mood's own fadeIn.
    void pushMood(const std::string& name, int priority = 0, float fade = -1.0f);
    /// Undoes one pushMood(name); when its count reaches 0 the music returns
    /// to the next push down, or the base mood.
    /// @param fade crossfade time in seconds; < 0 = the mood that takes over's fadeIn.
    void popMood(const std::string& name, float fade = -1.0f);
    /// The mood that is playing (or about to, during a gap); "" = silence.
    const std::string& currentMood() const { return m_current; }
    /// Asset path of the track playing now; "" between tracks or in silence.
    std::string currentTrack() const;
    /// Asset paths of every track that can be heard, those fading out included.
    std::vector<std::string> audibleTracks() const;

    /// Plays a one-shot sound over the music (a victory jingle, a discovery),
    /// lowering the music while it plays and bringing it back afterwards.
    /// @param path the sound's asset path.
    /// @param volume the stinger's own volume (0..1).
    /// @param duck the music's volume while the stinger plays, as a fraction of
    ///        its normal volume (0 = silent, 1 = not lowered).
    void stinger(const std::string& path, float volume = 1.0f, float duck = 0.35f);
    /// Skips to the next track of the current mood (after its usual gap).
    void nextTrack();
    /// Overall music volume (0..1), multiplied with each mood's volume. The
    /// "Music" bus volume is a separate setting on top (audio().setBusVolume).
    void setVolume(float v) { m_volume = v; }

    /// Advances fades, gaps and track changes. Called by the AudioSystem each frame.
    void update(float dt);
    /// Keeps the music silent: what plays ends at once, moods are still set and pushed but open no
    /// track until it's called with false. The Engine does it while the editor is in Edit mode.
    void setHeld(bool held);
    /// Whether the music is kept silent (setHeld).
    bool held() const { return m_held; }
    /// Silence at once: no track, no pushed moods, no base mood. The moods stay known.
    void reset();
    /// Stops and frees every voice and stinger (shutdown).
    void release();
    /// Debug panel contents (moods, pushes, voices) for the audio debug window.
    void onGui();

private:
    struct Voice {
        SoundPtr sound;
        std::string mood, track;
        float volume = 0.0f; ///< fade level 0..1
        float target = 1.0f;
        float rate = 1.0f;   ///< fade units per second
        float idle = 0.0f;   ///< s spent faded out (paused); freed after a while
        float gain = 1.0f;   ///< its mood's volume (kept while it fades out after the mood is gone)
    };
    struct Push {
        std::string name;
        int priority = 0;
        int count = 0;
        uint64_t order = 0;
    };
    struct MoodState {
        std::vector<int> order; ///< shuffled play order
        size_t next = 0;
        int last = -1;
    };

    void select(float fade);       ///< re-evaluates which mood should play
    void startTrack(float fade);   ///< starts the next track of m_current
    Voice* currentVoice();
    SoundPtr openTrack(const std::string& path);
    void freeVoice(Voice& v);
    float randomGap(const MusicMood& m);

    AudioSystem& m_audio;
    std::vector<MusicMood> m_moods;
    std::map<std::string, MoodState> m_state;
    std::vector<Push> m_pushes;
    std::vector<Voice> m_voices;
    std::vector<SoundPtr> m_stingers;
    std::string m_base, m_current;
    bool m_held = false;
    float m_gapTimer = -1.0f; ///< >= 0: counting down to the next track
    float m_duck = 1.0f, m_duckTarget = 1.0f;
    float m_volume = 1.0f;
    uint64_t m_pushOrder = 0;
    std::mt19937 m_rng{12345};
};

/// The music of a scene: the moods it has (".mood" files) and the one it starts with. Game
/// code finds it and changes the mood:
///     if (auto* music = ve::MusicPlayer::find(scene())) music->setMood("Combat");
class MusicPlayer : public Component {
public:
    std::string moods;    ///< The moods' files separated by ';': "music/Explore.mood; music/Combat.mood". A mood is called by its file's name ("Combat").
    std::string mood;     ///< The mood that plays when the scene starts; "" = silence until setMood().
    float volume = 1.0f;  ///< Multiplies every mood's own volume (0..1).

    /// The scene's music player (the first active one), or null.
    static MusicPlayer* find(const Scene& scene);

    /// Changes what plays, crossfading. Pushed moods still go over it.
    /// @param name one of `moods` ("Combat", or its file); "" = silence. One that isn't listed is refused with a warning.
    /// @param fade crossfade time in seconds; < 0 = the new mood's own fadeIn
    void setMood(const std::string& name, float fade = -1.0f);
    /// Plays a mood over the one that is set until popMood() (a fight, a cutscene): see MusicSystem::pushMood.
    /// @param priority the highest plays; the latest push among equals
    /// @param fade crossfade time in seconds; < 0 = the mood's own fadeIn
    void pushMood(const std::string& name, int priority = 0, float fade = -1.0f);
    /// Takes one pushMood(name) back.
    /// @param fade crossfade time in seconds; < 0 = the fadeIn of the mood that takes over
    void popMood(const std::string& name, float fade = -1.0f);
    /// The mood that plays now, pushed ones included; "" = silence.
    const std::string& currentMood() const;
    /// Whether `moods` lists it.
    bool hasMood(const std::string& name) const;
    /// The names of `moods`, in order.
    std::vector<std::string> moodNames() const;

    void start() override;
    void update(float dt) override;
    void onDestroy() override;
    /// Takes over changed fields now instead of at the next update (the editor calls it after edits).
    void apply();

private:
    struct Entry {
        std::string name;
        std::shared_ptr<const MusicMood> data; ///< what the system was told
    };
    std::vector<Entry> m_entries;
    std::string m_listed, m_mood; ///< `moods` and `mood` as they were applied
    float m_volume = 1.0f;
    bool m_started = false;
};

/// Pushes a mood while the listener is within `radius` (a sphere, or a
/// vertical cylinder when height > 0, from the object up).
class MusicZone : public Component {
public:
    std::string mood;        ///< Name of the mood to push (one of a MusicPlayer, or MusicSystem::addMood).
    float radius = 15.0f;    ///< Metres from the object's position.
    float height = 0.0f;     ///< > 0: a vertical cylinder this tall (from the object up) instead of a sphere.
    float exitMargin = 2.0f; ///< Metres further out the listener must go to leave (no flapping at the edge).
    int priority = 0;        ///< Push priority (MusicSystem::pushMood).

    /// Whether the listener (the camera's audio listener) is in the zone, i.e. the mood is pushed.
    bool listenerInside() const { return m_inside; }
    void update(float dt) override;
    void onDestroy() override;

private:
    bool m_inside = false;
    std::string m_pushed;
};

} // namespace ve
