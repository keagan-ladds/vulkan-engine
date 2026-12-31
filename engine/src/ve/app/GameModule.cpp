#include "ve/app/GameModule.hpp"

#include "ve/core/Engine.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/EditorHook.hpp"
#include "ve/render/RenderGraph.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/SaveGame.hpp"
#include "ve/scene/SceneSerializer.hpp"

#include <algorithm>
#include <chrono>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace ve {

namespace {

using Factory = std::unique_ptr<GameModule> (*)();
Factory& factory()
{
    static Factory f = nullptr;
    return f;
}

// Loads a DLL for good (it is never unloaded: see GameCode::load). "" or why not.
std::string openLibrary(const std::filesystem::path& path)
{
#ifdef _WIN32
    if (LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)) return "";
    const DWORD code = GetLastError();
    char text[512] = {};
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, text, DWORD(sizeof(text)), nullptr);
    std::string s = text;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s.empty() ? "error " + std::to_string(code) : s;
#else
    if (dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL)) return "";
    const char* why = dlerror();
    return why ? why : "unknown error";
#endif
}

} // namespace

detail::GameModuleFactory::GameModuleFactory(std::unique_ptr<GameModule> (*make)()) { factory() = make; }

void detail::registerLinkedContent()
{
    if (const Factory make = factory())
        if (const auto module = make()) module->registerContent();
}

GameCode::GameCode(Engine& engine, bool guard) : m_engine(engine), m_guard(guard)
{
    if (guard) engine.scene().setHookGuard(this);
}

GameCode::~GameCode()
{
    // Objects first: their code may use what the module set up.
    if (m_guard) m_engine.scene().clear();
    stopModule();
    m_engine.scene().setHookGuard(nullptr);
}

bool GameCode::call(const std::function<void()>& fn)
{
    if (!m_guard) {
        fn();
        return true;
    }
    Fault fault;
    if (guarded(fn, fault)) return true;
    log::error("Game code: {}", fault.summary());
    if (onFault) onFault(fault, "");
    return false;
}

bool GameCode::run(GameObject* object, const char* hook, void (*fn)(void*), void* argument)
{
    Fault fault;
    if (detail::guardedCall(fn, argument, fault)) return true;
    const std::string name = object ? object->name() : std::string();
    log::error("Game code: {} ({}{})", fault.summary(), hook, name.empty() ? "" : " of '" + name + "', now switched off");
    if (onFault) onFault(fault, name);
    return false;
}

void GameCode::clearFaults()
{
    for (const auto& o : m_engine.scene().objects()) o->setFaulted(false);
}

void GameCode::startModule()
{
    m_passes.clear();
    for (const auto& p : m_engine.renderer().graph().passes()) m_passes.push_back(p.get());
    if (Factory make = factory()) {
        // (One that fails in start() stays: what it did set up is undone by stop().)
        m_engine.renderer().graph().setModuleStarting(true);
        call([&] { m_module = make(); });
        if (m_module) call([&] { m_module->registerContent(); });
        if (m_module) call([&] { m_module->start(m_engine); });
        m_engine.renderer().graph().setModuleStarting(false);
    }
}

void GameCode::stopModule()
{
    if (m_module) {
        call([&] { m_module->stop(m_engine); });
        call([&] { m_module.reset(); });
    }
    if (m_version == 0) return;
    RenderGraph& graph = m_engine.renderer().graph();
    std::vector<RenderPass*> added;
    for (const auto& p : graph.passes())
        if (std::find(m_passes.begin(), m_passes.end(), p.get()) == m_passes.end()) added.push_back(p.get());
    if (!added.empty()) m_engine.renderer().device().waitIdle(); // (frames in flight use their pipelines)
    for (RenderPass* p : added) graph.removePass(*p);
}

void GameCode::useLinkedCode()
{
    ++m_version;
    startModule();
}

std::string GameCode::startScene(const std::string& scene)
{
    std::string first = scene;
    if (m_module) call([&] { first = m_module->startScene(m_engine, scene); });
    return first;
}

void GameCode::sceneLoaded()
{
    if (!m_module) return;
    std::vector<GameObject*> roots;
    // (Right after a load they all still wait to be added.)
    for (const auto* list : {&m_engine.scene().objects(), &m_engine.scene().pendingObjects()})
        for (const auto& o : *list)
            if (!o->isDestroyed() && o->persistent && !o->transform().parent()) roots.push_back(o.get());
    call([&] { m_module->sceneLoaded(m_engine, roots); });
}

bool GameCode::load(const std::filesystem::path& dll, bool playing)
{
    const auto begin = std::chrono::steady_clock::now();
    Scene& scene = m_engine.scene();
    TypeRegistry& types = TypeRegistry::get();
    m_error.clear();

    // The scene as data, while the types that wrote it are still registered.
    scene.startPending(); // (objects that wait to be added are part of it)
    Json objects, state;
    if (!call([&] {
            objects = SceneSerializer::serializeScene(scene);
            if (playing) state = save::capture(scene);
        })) {
        m_error = "the scene couldn't be saved for the change of code";
        return false;
    }

    // The new code registers its types while it loads, over the old ones' names.
    const Factory before = std::exchange(factory(), nullptr);
    const int newTypes = types.beginModule();
    std::string problem = "it failed while loading (a static variable's initialisation?)";
    call([&] { problem = openLibrary(dll); });
    types.endModule();
    if (!problem.empty()) {
        types.removeModule(newTypes);
        factory() = before;
        m_error = dll.filename().string() + ": " + problem;
        return false;
    }

    // Nothing the old code made may stay: the same class may have another
    // layout now. Hidden objects are the engine's and the editor's own.
    const Factory made = std::exchange(factory(), before);
    for (const auto& o : scene.objects()) {
        if (o->isDestroyed()) continue;
        const TypeInfo* type = types.of(*o);
        bool own = type && type->module == m_types && m_types != 0;
        for (const auto& c : o->components())
            if (const TypeInfo* t = types.of(*c); t && t->module == m_types && m_types != 0) own = true;
        if (o->persistent || !o->hideInHierarchy || own) o->destroy();
    }
    for (int i = 0; i < 4; ++i) scene.flushDestroyed(); // (onDestroy may destroy more)
    stopModule();
    if (m_types) types.removeModule(m_types);
    m_types = newTypes;
    factory() = made;
    ++m_version;

    startModule();
    if (auto list = objects.find("objects"); list != objects.end())
        for (const Json& o : *list) SceneSerializer::createObject(scene, o);
    if (EditorHook* editor = m_engine.editor()) editor->sceneReplaced();
    if (playing) {
        sceneLoaded();
        call([&] { save::apply(scene, state); });
    }
    log::info("Game code loaded: {} ({:.0f} ms)", dll.parent_path().filename().string(),
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
    return true;
}

} // namespace ve
