#pragma once

// Rebuilding Savanna's world (main.cpp) for a new game, or to load a saved
// game into a freshly built one, behind the loading screen.

#include <cstdint>
#include <string>

namespace ve {
class Engine;
}

namespace savanna {

// Reloads the level as built (a new game), behind the loading screen.
void reloadFresh(ve::Engine& engine);
// Reloads the level (clear + build, behind the loading screen) and applies
// the save in `slot`; false if there is no such save.
bool reloadWithSave(ve::Engine& engine, const std::string& slot);
// Reloads the level as built and joins the game at `address` in it.
void reloadAndJoin(ve::Engine& engine, const std::string& address, uint16_t port);
// Loads the title's own scene with the menu over it (MainMenu.hpp), behind the loading screen.
void loadTitle(ve::Engine& engine);

// The title's scene: a camp on a hill at sunset (docs/27-menu-scene.md). Its object "Menu view" is where the menu looks from.
inline constexpr const char* kTitleScene = "scenes/menu_valley.json";
inline constexpr const char* kTitleView = "Menu view";

} // namespace savanna
