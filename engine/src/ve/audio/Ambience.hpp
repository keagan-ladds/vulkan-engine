#pragma once

// =============================================================================
// AmbientLayer - one layer of ambience (crickets at night, birds at dawn,
// frogs in the swamp): a looping bed and/or random one-shots around the
// listener, faded in and out by time of day, biome and parameters. Each is a
// file, which an AmbiencePlayer component in the scene lists:
//
//   ambience/Crickets.ambience     loop = crickets.wav, hours 19..5.5, biomes "Savannah:1, Camp:0.6"
//   ambience/Dawn birds.ambience   oneShots = "bird1.wav; bird2.wav", hours 5..9, parameters "rain:-1"
//   ambience/Swamp frogs.ambience  loop = frogs.wav, hours 18..7, biomes "Swamp:1"
//
// Level = time x biome x parameters, smoothed over fadeTime:
//   - time: 1 between fromHour and toHour (wrapping past midnight), blended
//     over hourFade hours at each end. Reads the "timeOfDay" parameter (set
//     by the effects module's DayNightCycle); always 1 without it.
//   - biome: the Terrain's biome weights around the listener (averaged over
//     biomeRadius, so borders crossfade), same syntax as vegetation:
//     "Savannah:1, Swamp:-1"; empty = everywhere.
//   - parameters: "rain:-1, wind:-0.5" = 1 + sum(weight x value), clamped to
//     0..1; "*" sets the constant instead of 1 ("*:0, danger:1" = only with danger).
// One-shots fire less often at lower levels; they're 3D (between distance.x
// and distance.y from the listener) unless distance.y is 0.
// Plays on the "Ambient" bus by default, so AudioZones (huts) muffle it.
// =============================================================================

#include "ve/scene/FieldList.hpp"
#include "ve/scene/GameObject.hpp"

#include <glm/glm.hpp>

#include <memory>
#include <set>
#include <string>
#include <vector>

namespace ve {

/// One ambience layer: a looping bed and / or random one-shots, faded by time of day, biome and
/// audio parameters (see the top of this file). An ".ambience" file holds one.
struct AmbientLayer {
    // ---- Sounds ----
    std::string loop;                ///< Looping bed (2D, streamed): a sound file, "" = none.
    std::string oneShots;            ///< "audio/bird1.wav; audio/bird2.wav"
    glm::vec2 interval{3.0f, 10.0f}; ///< s between one-shots at full level
    glm::vec2 distance{10.0f, 35.0f};///< m from the listener (y = 0: 2D)
    float heightRange = 4.0f;        ///< one-shots: 0..this above the listener
    float pitchVariation = 0.08f;    ///< One-shots: random pitch change, +- this fraction (0.08 = +-8 %).
    float volumeVariation = 0.3f;    ///< One-shots: random volume reduction, up to this fraction.
    float volume = 1.0f;             ///< Linear volume of the layer at full level.
    std::string bus = "Ambient";      ///< Mixer bus (AudioZones muffle "Ambient" indoors).

    // ---- When / where ----
    float fromHour = 0.0f;           ///< Hour (0..24) the layer starts; may be > toHour (wraps past midnight).
    float toHour = 24.0f;            ///< Hour (0..24) it ends; 0..24 = always.
    float hourFade = 0.75f;          ///< Hours to fade in / out at each end.
    std::string biomes;              ///< Biome weights, "Savannah:1, Swamp:-1"; empty = everywhere.
    float biomeRadius = 12.0f;       ///< Metres around the listener the biome weights are averaged over.
    std::string parameters;          ///< Parameter weights, "rain:-1, wind:-0.5" (see the top of this file).
    float fadeTime = 3.0f; ///< s to follow changes

    /// The time-of-day factor alone (exposed for tests and tools).
    static float hourWeight(float hour, float from, float to, float fade);
    /// What `biomes` can name in the open scene (biomeWeightChoices()).
    static std::vector<FieldChoice> biomeChoices();
};

/// The ambience of a scene: plays the layers it lists (".ambience" files), each when and where
/// its file says. It follows the listener; where its object stands doesn't matter. Game code
/// can switch single layers:
///     if (auto* a = ve::AmbiencePlayer::find(scene())) a->setLayerOn("Crickets", false);
class AmbiencePlayer : public Component {
public:
    AmbiencePlayer();
    ~AmbiencePlayer() override;

    std::string layers;  ///< The layers' files separated by ';': "ambience/Crickets.ambience; ...". A layer is called by its file's name ("Crickets").
    float volume = 1.0f; ///< Multiplies every layer's own volume (0..1).

    /// The scene's ambience player (the first active one), or null.
    static AmbiencePlayer* find(const Scene& scene);

    /// Fades a layer out, or lets it play again, over its fadeTime. All are on at first.
    /// @param name its file's name ("Crickets")
    void setLayerOn(const std::string& name, bool on);
    /// Whether a layer may play: listed, and not switched off.
    bool layerOn(const std::string& name) const;
    /// How much of a layer is heard now (0..1); 0 for one that isn't listed.
    float level(const std::string& name) const;
    /// The level a layer is fading towards (0..1).
    float targetLevel(const std::string& name) const;
    /// Whether a layer's loop is playing now (false while its level is 0).
    bool playing(const std::string& name) const;
    /// The names of `layers`, in order.
    std::vector<std::string> layerNames() const;

    void start() override;
    void update(float dt) override;
    void onDestroy() override;

private:
    struct Voice; ///< a layer being played
    void refreshVoices();
    const Voice* voice(const std::string& name) const;

    std::vector<std::unique_ptr<Voice>> m_voices;
    std::set<std::string> m_off; ///< setLayerOn(name, false)
    std::string m_listed;        ///< `layers` that m_voices is for
};

} // namespace ve
