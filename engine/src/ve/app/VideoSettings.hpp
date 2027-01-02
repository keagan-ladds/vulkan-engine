#pragma once

// =============================================================================
// Video settings - the renderer options worth choosing, described once: what a
// project file holds (GameProject::renderer), what the editor's Project
// settings show, and what a game's own options menu can list and save.
//
//   // An options menu:
//   ve::Window& window = engine.window();
//   for (glm::ivec2 r : window.resolutions()) ...            // what to offer
//   window.setDisplay({ve::WindowMode::Fullscreen, 2560, 1440});
//   ve::RendererSettings s = engine.renderer().settings();
//   s.vsync = false;
//   ve::applyRendererSettings(engine.renderer(), s);
//   ve::saveVideoSettings(engine);                           // for the next start
//
// Games started with ve::runGame (every game project) start with what was
// saved. A game with its own main() calls loadVideoSettings(config) before it
// makes the Engine.
// =============================================================================

#include "ve/core/Engine.hpp"

#include <functional>
#include <string>
#include <vector>

namespace ve {

class Renderer;

/// One renderer option (videoSettings()): its name, what it accepts, and how to read and change it.
struct VideoSetting {
    /// What its value is: true / false, a number, or one of `choices` (a string).
    enum class Kind { Bool, Float, Int, Choice };

    std::string key;     ///< Its name in files ("maxShadowDistance").
    std::string label;   ///< Its name for people ("Shadow distance").
    std::string group;   ///< The heading it belongs under ("Shadows").
    std::string tooltip; ///< What it does, for people.
    Kind kind = Kind::Bool;           ///< See Kind.
    float min = 0.0f, max = 1.0f;     ///< Float, Int: the range; values outside are clamped.
    std::vector<std::string> choices; ///< Choice: the values there are.
    std::vector<std::string> names;   ///< Choice: what people call them, in the same order.
    std::string unit;                 ///< What a number is in ("m", "cd/m²"; "" = nothing).
    std::string zero;                 ///< What a 0 means, shown instead of it ("Off"; "" = just 0).
    /// Whether it has an effect with the other options as they are (empty: always).
    std::function<bool(const RendererSettings&)> usable;
    bool restart = false;             ///< Only takes effect when the game starts.
    bool rebuild = false;             ///< Applying it makes the GPU wait (a hitch of some milliseconds).
    std::function<Json(const RendererSettings&)> get; ///< Its value.
    /// Changes it. A value of the wrong type or an unknown choice is ignored.
    std::function<void(RendererSettings&, const Json&)> set;
};

/// Every option described, in the order to show them (options of a group follow each other).
const std::vector<VideoSetting>& videoSettings();

/// The described options as a JSON object, `key`: value.
Json rendererToJson(const RendererSettings& settings);
/// Takes the described options that `json` has; everything else stays as it is.
void rendererFromJson(const Json& json, RendererSettings& settings);
/// Gives a running renderer the described options of `settings`. Options marked
/// `restart` wait for the next start.
void applyRendererSettings(Renderer& renderer, const RendererSettings& settings);

/// Writes the window's mode and size, and the renderer options that differ from
/// the game's own, into the player's folder (save::folder()/config/video.json).
/// @return false if the file can't be written
bool saveVideoSettings(Engine& engine);
/// Puts what saveVideoSettings() wrote over `config`; call it before making the
/// Engine. Its `title` and `saveFolder` say whose settings.
/// @return false if nothing was saved (`config` stays as it is)
bool loadVideoSettings(EngineConfig& config);

} // namespace ve
