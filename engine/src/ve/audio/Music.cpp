#include "ve/audio/Music.hpp"

#include "ve/assets/AssetData.hpp"
#include "ve/assets/AssetManager.hpp"
#include "ve/audio/Audio.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Strings.hpp"
#include "ve/scene/Scene.hpp"

#include <imgui.h>
#include <miniaudio.h>

#include <algorithm>

namespace ve {

namespace {

constexpr float kRemovedFade = 2.0f;   // s a removed mood's track takes to fade out
constexpr float kResumeWindow = 20.0f; // s a faded-out track stays paused (to resume) before it's freed

} // namespace

// -----------------------------------------------------------------------------
// MusicSystem
// -----------------------------------------------------------------------------

void MusicSystem::addMood(MusicMood mood)
{
    const std::string name = mood.name;
    auto it = std::find_if(m_moods.begin(), m_moods.end(), [&](const MusicMood& m) { return m.name == name; });
    if (it != m_moods.end()) {
        if (it->tracks != mood.tracks) m_state.erase(name); // new playlist: new order
        *it = std::move(mood);
    } else {
        // Another scene's mood of this name may still be fading out: only a track they share carries on.
        for (Voice& v : m_voices)
            if (v.mood == name && std::find(mood.tracks.begin(), mood.tracks.end(), v.track) == mood.tracks.end()) v.mood.clear();
        m_moods.push_back(std::move(mood));
    }
    // The mood was asked for before it existed (or got new tracks while silent).
    if (name == m_current && !currentVoice() && m_gapTimer < 0.0f) startTrack(this->mood(name)->fadeIn);
}

void MusicSystem::removeMood(const std::string& name)
{
    if (std::erase_if(m_moods, [&](const MusicMood& m) { return m.name == name; }) == 0) return;
    m_state.erase(name);
    if (m_audio.paused()) std::erase_if(m_voices, [&](const Voice& v) { return v.mood == name; }); // (nothing would fade it out)
    for (Voice& v : m_voices) {
        if (v.mood != name || v.target <= 0.0f) continue;
        v.target = 0.0f;
        v.rate = 1.0f / kRemovedFade;
    }
    if (m_current == name) m_gapTimer = -1.0f; // (no next track either)
    if (m_base == name) m_base.clear();
    select(-1.0f);
}

const MusicMood* MusicSystem::mood(const std::string& name) const
{
    for (const MusicMood& m : m_moods) {
        if (m.name == name) return &m;
    }
    return nullptr;
}

void MusicSystem::setMood(const std::string& name, float fade)
{
    m_base = name;
    select(fade);
}

void MusicSystem::pushMood(const std::string& name, int priority, float fade)
{
    auto it = std::find_if(m_pushes.begin(), m_pushes.end(), [&](const Push& p) { return p.name == name; });
    if (it == m_pushes.end()) {
        m_pushes.push_back({name, priority, 1, ++m_pushOrder});
    } else {
        ++it->count;
        it->priority = std::max(it->priority, priority);
    }
    select(fade);
}

void MusicSystem::popMood(const std::string& name, float fade)
{
    auto it = std::find_if(m_pushes.begin(), m_pushes.end(), [&](const Push& p) { return p.name == name; });
    if (it == m_pushes.end()) return;
    if (--it->count <= 0) m_pushes.erase(it);
    select(fade);
}

std::string MusicSystem::currentTrack() const
{
    for (const Voice& v : m_voices) {
        if (v.mood == m_current && v.target > 0.0f) return v.track;
    }
    return {};
}

std::vector<std::string> MusicSystem::audibleTracks() const
{
    std::vector<std::string> tracks;
    for (const Voice& v : m_voices) {
        if (v.volume > 0.0f) tracks.push_back(v.track);
    }
    return tracks;
}

MusicSystem::Voice* MusicSystem::currentVoice()
{
    for (Voice& v : m_voices) {
        if (v.mood == m_current && v.target > 0.0f) return &v;
    }
    return nullptr;
}

void MusicSystem::select(float fade)
{
    std::string want = m_base;
    const Push* top = nullptr;
    for (const Push& p : m_pushes) {
        if (!top || p.priority > top->priority || (p.priority == top->priority && p.order > top->order)) top = &p;
    }
    if (top) want = top->name;
    if (want == m_current) return;

    m_current = want;
    const MusicMood* m = mood(want);
    const float f = fade >= 0.0f ? fade : (m ? m->fadeIn : 2.0f);
    const float rate = 1.0f / std::max(f, 0.01f);
    m_gapTimer = -1.0f;

    Voice* resume = nullptr;
    for (Voice& v : m_voices) {
        v.rate = rate;
        if (v.mood == want) {
            resume = &v; // the newest one wins (voices are in start order)
        } else {
            v.target = 0.0f;
        }
    }
    if (resume) {
        for (Voice& v : m_voices) {
            if (&v != resume && v.mood == want) v.target = 0.0f;
        }
        resume->target = 1.0f;
        resume->idle = 0.0f;
        if (!ma_sound_is_playing(resume->sound.get())) ma_sound_start(resume->sound.get());
        return;
    }
    startTrack(f);
}

SoundPtr MusicSystem::openTrack(const std::string& path)
{
    if (!m_audio.available()) return nullptr;
    std::string file;
    try {
        // (loadAudio: the cooked Ogg when current, also in a packaged game.)
        file = Engine::get().assets().loadAudio(path, true)->path();
    } catch (const std::exception&) {
        log::warnOnce("Music: track not found: " + path);
        return nullptr;
    }
    SoundPtr sound = openSound(m_audio.engine(), file, MA_SOUND_FLAG_STREAM, m_audio.bus("Music").group.get());
    if (!sound) {
        log::warnOnce("Music: failed to load " + path);
        return nullptr;
    }
    ma_sound_set_spatialization_enabled(sound.get(), MA_FALSE);
    return sound;
}

void MusicSystem::startTrack(float fade)
{
    const MusicMood* m = mood(m_current);
    if (!m || m->tracks.empty()) return;
    if (m_held || m_audio.paused()) {
        m_gapTimer = 0.0f; // (once sound goes on)
        return;
    }
    MoodState& st = m_state[m->name];
    const int n = static_cast<int>(m->tracks.size());
    int index = 0;
    if (m->shuffle) {
        // Shuffled order, reshuffled each round, never the same track twice in a row.
        if (st.next >= st.order.size() || static_cast<int>(st.order.size()) != n) {
            st.order.resize(n);
            for (int i = 0; i < n; ++i) st.order[i] = i;
            std::shuffle(st.order.begin(), st.order.end(), m_rng);
            if (n > 1 && st.order.front() == st.last) std::swap(st.order.front(), st.order.back());
            st.next = 0;
        }
        index = st.order[st.next++];
    } else {
        index = (st.last + 1) % n;
    }
    st.last = index;

    SoundPtr sound = openTrack(m->tracks[index]);
    if (!sound) {
        m_gapTimer = randomGap(*m); // try the next one later
        return;
    }
    ma_sound_set_volume(sound.get(), 0.0f);
    ma_sound_start(sound.get());
    Voice v;
    v.sound = std::move(sound);
    v.mood = m->name;
    v.track = m->tracks[index];
    v.volume = fade > 0.0f ? 0.0f : 1.0f;
    v.target = 1.0f;
    v.rate = 1.0f / std::max(fade, 0.01f);
    m_voices.push_back(std::move(v));
}

float MusicSystem::randomGap(const MusicMood& m)
{
    const float lo = std::max(0.0f, std::min(m.gap.x, m.gap.y));
    const float hi = std::max(lo, std::max(m.gap.x, m.gap.y));
    return std::uniform_real_distribution<float>(lo, hi)(m_rng);
}

void MusicSystem::nextTrack()
{
    if (Voice* v = currentVoice()) {
        v->target = 0.0f;
        v->rate = 1.0f;
        v->mood.clear(); // don't resume it
    }
    m_gapTimer = -1.0f;
    startTrack(1.0f);
}

void MusicSystem::stinger(const std::string& path, float volume, float duck)
{
    if (m_held || !m_audio.available()) return;
    std::string file;
    try {
        file = Engine::get().assets().loadAudio(path)->path();
    } catch (const std::exception&) {
        log::warnOnce("Music: stinger not found: " + path);
        return;
    }
    SoundPtr sound = openSound(m_audio.engine(), file, MA_SOUND_FLAG_DECODE, m_audio.bus("Music").group.get());
    if (!sound) {
        log::warnOnce("Music: failed to load " + path);
        return;
    }
    ma_sound_set_spatialization_enabled(sound.get(), MA_FALSE);
    ma_sound_set_volume(sound.get(), volume * m_volume);
    ma_sound_start(sound.get());
    m_stingers.push_back(std::move(sound));
    m_duckTarget = std::min(m_duckTarget, duck);
}

void MusicSystem::freeVoice(Voice& v)
{
    v.sound.reset();
}

void MusicSystem::update(float dt)
{
    // Stingers: free finished ones; the music comes back up once they're done.
    std::erase_if(m_stingers, [](const SoundPtr& s) { return ma_sound_at_end(s.get()); });
    if (m_stingers.empty()) m_duckTarget = 1.0f;
    m_duck += (m_duckTarget - m_duck) * (1.0f - std::exp(-dt * (m_duckTarget < m_duck ? 12.0f : 1.5f)));

    bool trackEnded = false;
    for (Voice& v : m_voices) {
        const float step = v.rate * dt;
        v.volume = v.target > v.volume ? std::min(v.target, v.volume + step) : std::max(v.target, v.volume - step);
        if (const MusicMood* m = mood(v.mood)) v.gain = m->volume;
        // Equal-power-ish curve: crossfades don't dip in the middle.
        const float curve = std::sin(v.volume * 1.5707963f);
        ma_sound_set_volume(v.sound.get(), curve * v.gain * m_duck * m_volume);
        if (v.target <= 0.0f && v.volume <= 0.0f) {
            if (ma_sound_is_playing(v.sound.get())) ma_sound_stop(v.sound.get()); // paused: can resume
            v.idle += dt;
            if (v.idle > kResumeWindow || v.mood.empty()) freeVoice(v);
        } else if (ma_sound_at_end(v.sound.get())) {
            if (v.mood == m_current && v.target > 0.0f) trackEnded = true;
            freeVoice(v);
        }
    }
    std::erase_if(m_voices, [](const Voice& v) { return v.sound == nullptr; });

    if (trackEnded) {
        if (const MusicMood* m = mood(m_current)) m_gapTimer = randomGap(*m);
    }
    if (m_gapTimer >= 0.0f) {
        m_gapTimer -= dt;
        if (m_gapTimer < 0.0f) startTrack(0.5f);
    }
}

void MusicSystem::setHeld(bool held)
{
    if (held == m_held) return;
    m_held = held;
    if (!held) return;
    release();
    m_gapTimer = 0.0f; // (a track of the mood there is then, once it goes on)
}

void MusicSystem::reset()
{
    release();
    m_pushes.clear();
    m_base.clear();
    m_current.clear();
    m_state.clear();
    m_gapTimer = -1.0f;
}

void MusicSystem::release()
{
    for (Voice& v : m_voices) freeVoice(v);
    m_voices.clear();
    m_stingers.clear();
}

void MusicSystem::onGui()
{
    if (!ImGui::TreeNode("Music")) return;
    ImGui::Text("Mood: %s (base %s)", m_current.empty() ? "-" : m_current.c_str(), m_base.empty() ? "-" : m_base.c_str());
    for (const Push& p : m_pushes) ImGui::BulletText("pushed %s (priority %d, x%d)", p.name.c_str(), p.priority, p.count);
    const std::string track = currentTrack();
    if (!track.empty()) ImGui::Text("Track: %s", track.c_str());
    else if (m_gapTimer >= 0.0f) ImGui::Text("Next track in %.0f s", m_gapTimer);
    for (const MusicMood& m : m_moods) {
        if (ImGui::SmallButton(m.name.c_str())) setMood(m.name);
        ImGui::SameLine();
    }
    if (ImGui::SmallButton("Next track")) nextTrack();
    ImGui::TreePop();
}

// -----------------------------------------------------------------------------
// MusicPlayer / MusicZone
// -----------------------------------------------------------------------------

namespace {

// "music/Combat.mood" or "Combat": the mood's name.
std::string moodName(const std::string& text) { return text.ends_with(".mood") ? assetStem(text) : text; }

} // namespace

MusicPlayer* MusicPlayer::find(const Scene& scene)
{
    MusicPlayer* found = nullptr;
    scene.forEachActive<MusicPlayer>([&](MusicPlayer& m) {
        if (!found) found = &m;
    });
    return found;
}

std::vector<std::string> MusicPlayer::moodNames() const
{
    std::vector<std::string> names;
    for (const std::string& file : str::split(moods, ';')) names.push_back(moodName(file));
    return names;
}

bool MusicPlayer::hasMood(const std::string& name) const
{
    const std::vector<std::string> names = moodNames();
    return std::find(names.begin(), names.end(), moodName(name)) != names.end();
}

void MusicPlayer::apply()
{
    MusicSystem& music = audio().music();
    if (moods != m_listed) {
        // Moods that aren't listed any more.
        const std::vector<std::string> names = moodNames();
        std::erase_if(m_entries, [&](const Entry& e) {
            if (std::find(names.begin(), names.end(), e.name) != names.end()) return false;
            music.removeMood(e.name);
            return true;
        });
        m_listed = moods;
    }
    for (const std::string& file : str::split(moods, ';')) {
        const std::string name = moodName(file);
        const std::shared_ptr<const MusicMood> data = assetData<MusicMood>(file);
        auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& e) { return e.name == name; });
        if (it == m_entries.end()) it = m_entries.insert(m_entries.end(), {name, nullptr});
        if (it->data == data && volume == m_volume) continue;
        it->data = data;
        MusicMood now = *data;
        now.name = name;
        now.volume *= volume;
        music.addMood(std::move(now));
    }
    m_volume = volume;
    if (m_started && mood != m_mood) setMood(mood); // (edited while it plays)
    m_mood = mood;
}

void MusicPlayer::start()
{
    m_mood = mood;
    apply();
    m_started = true;
    if (!mood.empty()) setMood(mood);
}

void MusicPlayer::update(float) { apply(); }

void MusicPlayer::onDestroy()
{
    for (const Entry& e : m_entries) audio().music().removeMood(e.name);
    m_entries.clear();
    m_listed.clear();
    m_started = false;
}

void MusicPlayer::setMood(const std::string& name, float fade)
{
    if (!name.empty() && !hasMood(name)) {
        log::warnOnce("MusicPlayer '" + gameObject().name() + "' has no mood '" + name + "' (it has: " + moods + ")");
        return;
    }
    audio().music().setMood(moodName(name), fade);
}

void MusicPlayer::pushMood(const std::string& name, int priority, float fade)
{
    if (!hasMood(name)) log::warnOnce("MusicPlayer '" + gameObject().name() + "' has no mood '" + name + "' (it has: " + moods + ")");
    audio().music().pushMood(moodName(name), priority, fade); // (pushed all the same: its popMood takes one back)
}

void MusicPlayer::popMood(const std::string& name, float fade) { audio().music().popMood(moodName(name), fade); }

const std::string& MusicPlayer::currentMood() const { return audio().music().currentMood(); }

std::vector<FieldChoice> musicMoodChoices()
{
    std::vector<FieldChoice> out;
    Engine::get().scene().forEach<MusicPlayer>([&](const MusicPlayer& m) {
        for (const std::string& file : str::split(m.moods, ';')) {
            const std::string name = moodName(file);
            if (std::none_of(out.begin(), out.end(), [&](const FieldChoice& c) { return c.value == name; })) out.push_back({name, file});
        }
    });
    return out;
}

void MusicZone::update(float)
{
    const glm::vec3 local = audio().listenerPosition() - transform().position();
    const float margin = m_inside ? exitMargin : 0.0f;
    bool inside = glm::length(height > 0.0f ? glm::vec2(local.x, local.z) : glm::vec2(glm::length(local), 0.0f)) <=
                  radius + margin;
    if (height > 0.0f) inside = inside && local.y >= -margin && local.y <= height + margin;
    inside = inside && !mood.empty();

    MusicSystem& music = audio().music();
    if (inside && m_pushed != mood) {
        if (!m_pushed.empty()) music.popMood(m_pushed);
        music.pushMood(mood, priority);
        m_pushed = mood;
    } else if (!inside && !m_pushed.empty()) {
        music.popMood(m_pushed);
        m_pushed.clear();
    }
    m_inside = inside;
}

void MusicZone::onDestroy()
{
    if (!m_pushed.empty()) audio().music().popMood(m_pushed);
    m_pushed.clear();
    m_inside = false;
}

} // namespace ve
