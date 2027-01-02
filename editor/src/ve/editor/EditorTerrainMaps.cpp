// The Editor's baked terrain maps (TerrainMaps.hpp): baking them on a worker,
// and noticing when the ground or the water changed since.

#include "ve/editor/Editor.hpp"

#include "ve/assets/DataAsset.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/Log.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/world/TerrainMaps.hpp"

#include <chrono>
#include <format>

namespace ve {

namespace fs = std::filesystem;

// What a worker does for a terrain, and what it found.
struct Editor::TerrainMapsWork {
    jobs::Handle job;
    bool bake = false;           // else: only looks whether the maps are current
    uint64_t terrain = 0;        // GameObject::id()
    uint64_t version = 0;        // Terrain::version() it is about
    std::atomic<bool> current{false};
    TerrainMapBake result;
    double seconds = 0.0;
};

namespace {

// Where a terrain's maps go: beside the heightmap a World Builder world baked, else a folder named after the scene.
std::string mapsFolderFor(const Terrain& terrain, const std::string& scene)
{
    if (!terrain.mapsFolder.empty()) return terrain.mapsFolder;
    const fs::path baked = fs::path(terrain.heightmap).parent_path();
    if (baked.filename() == "baked") return (baked / "maps").generic_string();
    return "terrain/" + (scene.empty() ? std::string("scene") : fs::path(scene).stem().string()) + "_maps";
}

fs::path onDisk(const std::string& folder)
{
    return DataAssets::writablePath(TerrainMaps::indexFile(folder).generic_string()).parent_path();
}

} // namespace

TerrainMapSettings Editor::terrainMapSettings(const Terrain& terrain) const
{
    return TerrainMapSettings::load(onDisk(mapsFolderFor(terrain, m_scenePath)));
}

bool Editor::setTerrainMapSettings(const Terrain& terrain, const TerrainMapSettings& settings)
{
    std::string error;
    const bool ok = settings.save(onDisk(mapsFolderFor(terrain, m_scenePath)), &error);
    if (!ok) showStatus(failureText("save the settings of the terrain maps", error));
    m_mapsChecked = 0; // (they may be out of date now)
    if (m_mapsWork && !m_mapsWork->bake) m_mapsWork.reset();
    return ok;
}

bool Editor::bakeTerrainMaps(Terrain& terrain, bool whenSettled)
{
    if (m_mode != Mode::Edit || bakingTerrainMaps()) return false;
    m_mapsWanted = terrain.id();
    m_mapsSettled = whenSettled ? 0.0f : 1e9f;
    m_mapsError.clear();
    return true;
}

bool Editor::bakingTerrainMaps() const { return m_mapsWanted != 0 || (m_mapsWork && m_mapsWork->bake); }

Editor::TerrainMapsState Editor::terrainMapsState(const Terrain& terrain) const
{
    using State = TerrainMapsState;
    if (bakingTerrainMaps()) return State::Baking;
    if (!m_mapsError.empty()) return State::Failed;
    if (!terrain.maps()) return State::None;
    if (m_mapsChecked != terrain.id()) return State::Checking;
    return m_mapsCurrent ? State::Current : State::OutOfDate;
}

void Editor::updateTerrainMaps(float dt)
{
    Terrain* terrain = m_mode == Mode::Edit ? Terrain::find(m_engine->scene()) : nullptr;
    if (m_mapsWork && m_mapsWork->job.done()) {
        const auto work = std::exchange(m_mapsWork, nullptr);
        if (work->bake) {
            m_mapsError = work->result.error;
            if (m_mapsError.empty() && terrain && terrain->id() == work->terrain) {
                m_mapsCurrent = true; // (looked at again if the ground changed meanwhile)
                m_mapsChecked = work->terrain;
            }
            if (!m_mapsError.empty()) log::error("Terrain maps: {}", m_mapsError);
            else log::info("Terrain maps: baked in {:.1f} s, {} of {} chunks changed", work->seconds, work->result.written, work->result.chunks);
            showStatus(m_mapsError.empty() ? std::format("Baked the terrain maps in {:.1f} s", work->seconds) : failureText("bake the terrain maps", m_mapsError));
        } else if (terrain && terrain->id() == work->terrain && terrain->version() == work->version) {
            if (!work->current && (m_mapsCurrent || m_mapsChecked != work->terrain)) log::warn("The terrain's maps (moisture, water...) are out of date: Bake maps on the Terrain");
            m_mapsCurrent = work->current;
            m_mapsChecked = work->terrain;
        }
    }
    if (!terrain) {
        m_mapsWanted = 0;
        return;
    }
    // Rivers follow new ground, and that changes it again: wait until it is quiet.
    if (terrain->version() != m_mapsVersion || m_engine->worldEditsHeld()) {
        m_mapsVersion = terrain->version();
        m_mapsLooked = false;
        if (m_mapsSettled < 1e8f) m_mapsSettled = 0.0f;
    }
    m_mapsSettled += dt;
    if (m_mapsWork) return;
    const bool bake = m_mapsWanted == terrain->id();
    if (m_mapsWanted != 0 && !bake) m_mapsWanted = 0;
    if (m_mapsSettled < 1.5f || m_engine->worldEditsHeld()) return;
    if (!bake && (m_mapsLooked && m_mapsChecked == terrain->id())) return;
    const auto maps = terrain->maps();
    if (!bake && !maps) return;

    const std::string folder = mapsFolderFor(*terrain, m_scenePath);
    if (bake && terrain->mapsFolder != folder) { // (saved with the scene; undoing it would leave files nobody reads)
        terrain->mapsFolder = folder;
        m_dirty = true;
    }
    auto work = std::make_shared<TerrainMapsWork>();
    work->bake = bake;
    work->terrain = terrain->id();
    work->version = terrain->version();
    work->job = jobs::submit(
        [w = std::weak_ptr(work), maps, data = terrain->data(), settings = terrainMapSettings(*terrain), level = terrain->waterLevel, to = onDisk(folder)](const std::atomic<bool>& cancelled) {
            const auto now = w.lock();
            if (!now) return;
            const auto start = std::chrono::steady_clock::now();
            if (now->bake) now->result = ve::bakeTerrainMaps(*data, settings, level, to, [&] { return cancelled.load(); });
            else now->current = maps->current(*data, settings, level);
            now->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        },
        jobs::Lane::Background);
    m_mapsWork = std::move(work);
    m_mapsWanted = 0;
    m_mapsLooked = true;
    m_mapsSettled = 0.0f;
}

} // namespace ve
