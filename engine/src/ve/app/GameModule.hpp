#pragma once

// =============================================================================
// GameModule - a game project's code (docs/29-game-projects.md). Components
// and objects only need VE_REGISTER_TYPE; what a game's main() would do goes
// in one optional class:
//
//   class MyGame : public ve::GameModule {
//       void start(ve::Engine& e) override;                                       // render passes, input actions
//       void sceneLoaded(ve::Engine& e, const std::vector<ve::GameObject*>& roots) override; // spawn the player, HUD
//       void stop(ve::Engine& e) override;                                        // undo start()
//   };
//   VE_GAME_MODULE(MyGame)
//
// The editor and veplayer load the code as a DLL and can replace it while they
// run (GameCode); a packaged game has it linked in. The same source is used
// for both.
// =============================================================================

#include "ve/core/Fault.hpp"
#include "ve/scene/Scene.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ve {

class Engine;
class RenderPass;

/// The game's own setup, beside its components. Derive from it and add VE_GAME_MODULE(MyGame) in one .cpp.
class GameModule {
public:
    virtual ~GameModule() = default;
    /// What cooking has to know besides the component types: ve::MeshLibrary meshes, generated data. Called
    /// before start(), and by a packaged game's cook without an Engine: use no Engine::get() here.
    virtual void registerContent() {}
    /// The code was loaded, before any scene: add render passes, input
    /// actions, registered meshes. Runs in the editor too (also in Edit mode).
    virtual void start([[maybe_unused]] Engine& engine) {}
    /// Where the game begins: a title screen's scene, say. Not asked when a scene is asked for by name, as the
    /// editor's Play does, which starts in the open one.
    /// @param scene the project's start scene (an asset path)
    /// @return the scene to open first (an asset path)
    virtual std::string startScene([[maybe_unused]] Engine& engine, const std::string& scene) { return scene; }
    /// The game starts in a scene that is in place (its objects may not have
    /// had their start() yet): spawn the player and the HUD. In the editor when Play is pressed, not in Edit mode.
    /// @param roots the scene's objects without a parent
    virtual void sceneLoaded([[maybe_unused]] Engine& engine, [[maybe_unused]] const std::vector<GameObject*>& roots) {}
    /// The code is about to be replaced or the program ends: undo start().
    /// (Render passes added in start() are removed for you.)
    virtual void stop([[maybe_unused]] Engine& engine) {}
};

namespace detail {
/// Remembers how to make the game's GameModule (VE_GAME_MODULE).
struct GameModuleFactory {
    /// @param make creates the module
    explicit GameModuleFactory(std::unique_ptr<GameModule> (*make)());
};
/// GameModule::registerContent of the code linked into this program, if it has a module (a packaged game's --cook).
void registerLinkedContent();
} // namespace detail

/// Loads a project's code and calls it. One per program, made after the Engine
/// and gone before it.
class GameCode : public HookGuard {
public:
    /// @param guard catch mistakes in the game's hooks: the object is switched
    ///        off and the fault reported (the editor). Off: they crash the
    ///        program (veplayer, whose crash the editor reports; a packaged game).
    GameCode(Engine& engine, bool guard);
    /// Calls the game's stop().
    ~GameCode() override;

    /// Loads the code in `dll`, replacing what was loaded. Every scene object
    /// is made again from its saved fields, so none keeps running old code;
    /// what Saveables keep is restored too while playing. The old DLL stays in
    /// memory. If the new one can't be loaded the old code keeps running.
    /// Call it between frames (Engine::betweenFrames).
    /// @param playing the game is running in the scene: sceneLoaded() is called again
    /// @return false with error()
    bool load(const std::filesystem::path& dll, bool playing);
    /// Uses the code linked into this program (a packaged game).
    void useLinkedCode();
    /// Whether code is in use.
    bool loaded() const { return m_version > 0; }
    /// How many times code was loaded.
    int version() const { return m_version; }
    /// Why the last load() failed.
    const std::string& error() const { return m_error; }

    /// The scene the game wants to begin in (GameModule::startScene).
    /// @param scene the project's start scene, the answer without a module
    std::string startScene(const std::string& scene);
    /// Tells the game its scene is in place (GameModule::sceneLoaded).
    void sceneLoaded();
    /// Switched off objects (guard) run again: when Play starts or stops.
    void clearFaults();

    /// A mistake the guard caught: what, and in which object ("" = in the GameModule or while loading).
    std::function<void(const Fault&, const std::string& objectName)> onFault;

    /// (HookGuard: the scene calls the game through this.)
    bool run(GameObject* object, const char* hook, void (*fn)(void*), void* argument) override;

private:
    void startModule();
    void stopModule();
    bool call(const std::function<void()>& fn);

    Engine& m_engine;
    std::unique_ptr<GameModule> m_module;
    std::vector<RenderPass*> m_passes; ///< the render passes there were before start()
    std::string m_error;
    int m_version = 0;
    int m_types = 0; ///< TypeRegistry module number
    bool m_guard;
};

} // namespace ve

/// Makes T the game's GameModule. Once per game, in a .cpp.
#define VE_GAME_MODULE(T) \
    static const ::ve::detail::GameModuleFactory veGameModule([]() -> std::unique_ptr<::ve::GameModule> { return std::make_unique<T>(); });
