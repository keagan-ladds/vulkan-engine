#pragma once

// The game's menus, on the engine's UI elements (ve/ui/Gui.hpp) in the
// game's style (GameUi.hpp):
//   - Title: the game starts on a scene of its own (World.hpp's kTitleScene: a
//     man at his camp on a hill, the homestead and the river below him at
//     sunset) with the menu over it and a camera that barely moves: Continue,
//     New game, Load game, Settings, Controls, Quit. Starting a game loads the
//     world; "Main menu" in a game comes back here. In any other scene the
//     title looks at the savanna's camp at dusk.
//   - Pause (Escape / pad Start while playing): Resume, Save, Load, Settings,
//     Controls, Main menu, Quit. The world stops.
//   - Panels over either: Load (save slots), Settings (volumes, mouse,
//     field of view, TAA, help), Controls (every action, rebind).
// Tests and the editor start straight in the game (no title).

#include <ve/scene/GameObject.hpp>
#include <ve/scene/ObjectRef.hpp>
#include <ve/ui/Gui.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <string>

namespace vfx {
class DayNightCycle;
}

namespace savanna {

class Builder;
class Hud;

class MainMenu : public ve::GameObject {
public:
    enum class Screen { Title, Playing, Paused };
    explicit MainMenu(bool showTitle);
    void start() override;
    void update(float dt) override;
    void onDestroy() override;

    Screen screen() const { return m_screen; }
    void newGame();
    void continueGame();
    void pause();
    void resume();
    void toTitle();
    // The menu is over the title's own scene (not over the world).
    bool overTitleScene() const { return m_view; }
    void showPanel(const std::string& name); // "load", "save", "settings", "controls", "multiplayer"; "" = close
    const std::string& panel() const { return m_panel; }
    ve::ui::Canvas& title() { return *m_title; }
    ve::ui::Canvas& pauseMenu() { return *m_pause; }
    ve::ui::Canvas& panels() { return *m_panels; }

    // The first title of this run has been left (a reloaded level goes straight into the game).
    static inline bool s_played = false;

private:
    void buildTitle();
    void buildPause();
    void buildPanels();
    void buildLoad(ve::ui::Element& content);
    void buildSettings(ve::ui::Element& content);
    void buildControls(ve::ui::Element& content);
    void buildSave(ve::ui::Element& content);
    void buildMultiplayer(ve::ui::Element& content);
    void saveAs(const std::string& name);
    void enterPlaying();
    void applySettings();
    void saveSettings() const;
    void loadSettings();

    Screen m_screen = Screen::Playing;
    bool m_showTitle;
    ve::ui::Canvas* m_title = nullptr;
    ve::ui::Canvas* m_pause = nullptr;
    ve::ui::Canvas* m_panels = nullptr;
    std::string m_panel;
    ve::ObjectRef<> m_camera; // the title's camera
    bool m_view = false; // the scene is the title's: m_viewAt, m_viewTurn are where its picture is taken from
    glm::vec3 m_viewAt{0.0f};
    glm::quat m_viewTurn{1.0f, 0.0f, 0.0f, 0.0f};
    // (looked up every frame: SceneLookup.hpp)
    ve::ObjectRef<Hud> m_hud;
    ve::ObjectRef<Builder> m_builder;
    ve::ObjectRef<vfx::DayNightCycle> m_dayNight;
    float m_t = 0.0f;
    float m_leaving = -1.0f; // fading the title out (seconds left)
    bool m_newGameReload = false;
    bool m_joining = false; // waiting for the host to let us in
    std::string m_lastSave;

    struct Settings {
        float master = 0.9f, music = 0.7f, effects = 0.9f, ambience = 0.8f;
        float mouse = 0.4f; // 0..1 -> sensitivity
        float fov = 0.25f;  // 0..1 -> 55..95 degrees (65)
        bool taa = true, help = true;
        int upscaling = 0; // kModes (MainMenu.cpp): off, temporal 75 %, DLSS quality / balanced / performance, FSR / XeSS quality, automatic, DLAA, DLSS ultra performance
        bool rayTracing = true;         // rays for shadows, light and reflections (GPUs that have them)
        bool rayReconstruction = false; // DLSS Ray Reconstruction (with a DLSS mode and ray tracing)
        int frameGeneration = 0;        // frames DLSS makes up between two rendered ones
        int lowLatency = 0;             // ve::LowLatency
        bool hdr = false;               // HDR output, on displays that show it
        int hdrPeak = 0;                // kHdrPeaks (MainMenu.cpp); 0 = as the system says
        float hdrInterface = 0.29f;     // 0..1 -> 80..500 cd/m2 (200)
        bool backlit = true; // leaves lit through from behind (standard material translucency)
        std::string playerName = "Player", address = "127.0.0.1";
        int port = 7777;
    } m_settings;
};

} // namespace savanna
