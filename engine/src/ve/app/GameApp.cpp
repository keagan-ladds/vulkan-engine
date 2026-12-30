#include "ve/app/GameApp.hpp"

#include "ve/app/GameModule.hpp"
#include "ve/app/VideoSettings.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/Env.hpp"
#include "ve/core/Log.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/SceneSerializer.hpp"

#include <imgui.h>

#include <algorithm>
#include <memory>

namespace ve {

namespace {

/// The screen until the start scene is in place: a bar on black.
class LoadingBar : public GameObject {
public:
    LoadingBar() : GameObject("Loading bar") {}
    void onGui() override
    {
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        const ImVec2 from(size.x * 0.35f, size.y * 0.5f), to(size.x * 0.65f, size.y * 0.5f + 4.0f);
        ImDrawList* draw = ImGui::GetForegroundDrawList();
        draw->AddRectFilled(from, to, IM_COL32(60, 60, 64, 255), 2.0f);
        draw->AddRectFilled(from, {from.x + (to.x - from.x) * std::clamp(engine().loadProgress(), 0.0f, 1.0f), to.y}, IM_COL32(210, 210, 215, 255), 2.0f);
    }
};

} // namespace

int runGame(const GameProject& project, const GameRunOptions& options)
{
    EngineConfig config = project.config();
    if (options.packaged) {
        const EngineConfig defaults; // (assets, shaders and archives next to the program)
        config.assetPaths = defaults.assetPaths;
        config.shaderPaths = defaults.shaderPaths;
        config.cookCache = defaults.cookCache;
        config.mountArchives = true;
    }
    config.enableEditor = false;
    if (!env::flag("VE_HEADLESS")) loadVideoSettings(config); // what the player chose (tests run as the project says)
    Engine engine(config);
    if (options.setup) options.setup(engine);

    GameCode code(engine, false);
    if (options.packaged) {
        code.useLinkedCode();
    } else if (!options.module.empty() && !code.load(options.module, false)) {
        log::error("Can't load the game's code: {}", code.error());
        return 1;
    }

    bool failed = false;
    const std::filesystem::path scene = options.scene.empty() ? std::filesystem::path(project.startScene) : options.scene;
    std::unique_ptr<SceneLoad> load;
    auto screen = std::make_unique<Scene>();
    screen->spawn<LoadingBar>();
    engine.beginLoading(std::move(screen));
    engine.addLoadStepOverFrames("Loading " + scene.filename().string(), [&]() -> float {
        if (!load) load = std::make_unique<SceneLoad>(engine.scene(), scene);
        const float progress = load->step(20.0f);
        if (!load->done()) return std::min(progress, 0.99f);
        if (!load->ok()) {
            log::error("Can't open the scene {}: {}", scene.string(), load->error());
            failed = true;
            engine.quit();
            return 1.0f;
        }
        code.sceneLoaded();
        return 1.0f;
    });
    engine.run();
    load.reset();
    return failed ? 1 : 0;
}

} // namespace ve
