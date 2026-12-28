#include "EditorTest.hpp"

#include "Player.hpp"
#include "Props.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Log.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/nav/Navigation.hpp>
#include <ve/gameplay/Placement.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/MeshComponents.hpp>
#include <ve/scene/Prefab.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/world/Grass.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/Vegetation.hpp>
#include <ve/world/WaterBody.hpp>
#include <ve/world/WaterSurface.hpp>
#include <ve/world/WorldStreamer.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <fstream>
#include <string>

namespace savanna {

namespace {
size_t countPersistent(const ve::Scene& s)
{
    size_t n = 0;
    for (const auto& o : s.objects()) n += (o->persistent && !o->isDestroyed()) ? 1 : 0;
    return n;
}
void log(const std::string& m) { ve::log::info("[editortest] {}", m); }
// The T on the object named `name` under `root`.
template <typename T>
T* componentOn(ve::GameObject& root, const std::string& name)
{
    if (root.name() == name) return root.getComponent<T>();
    for (ve::Transform* c : root.transform().children())
        if (T* t = componentOn<T>(c->gameObject(), name)) return t;
    return nullptr;
}
} // namespace

// SAVANNA_EDITORTEST=start: opens scenes/outpost.json (or SAVANNA_EDITORTEST_SCENE)
// in the editor over the running level and plays it, with F2 and with Play:
// the player has to stand at the scene's PlayerStart both times. Then quits.
void EditorTest::playerStart()
{
    ve::Editor* ed = engine().editor();
    const std::string file(ve::env::get("SAVANNA_EDITORTEST_SCENE").value_or("scenes/outpost.json"));
    auto report = [&](const char* how) {
        const Player* player = localPlayer(scene());
        const auto* marker = scene().findFirst<PlayerStart>();
        const ve::Terrain* terrain = ve::Terrain::find(scene());
        if (!player || !marker || !terrain) {
            log(std::string("player start: ") + how + ": NO player, marker or terrain");
            return;
        }
        const glm::vec3 p = player->transform().position(), m = marker->feet(terrain);
        const float away = glm::distance(p, m);
        log(std::string("player start: ") + how + ": " + std::to_string(away) + " m from the marker of " + file + ", " +
            std::to_string(p.y - terrain->height(p.x, p.z)) + " m over the ground, health " + std::to_string(int(player->health)) + ": " +
            (away < 0.6f && player->health > 99.0f ? "yes" : "NO"));
    };
    if (m_startFrame == 0) { // (open, then wait for the load)
        if (m_frame == 20) ed->openScene(file);
        if (m_frame > 30 && !engine().loading()) m_startFrame = m_frame;
        return;
    }
    const int f = m_frame - m_startFrame;
    if (f == 9) {
        const Player* player = localPlayer(scene());
        const ve::Terrain* terrain = ve::Terrain::find(scene());
        const glm::vec3 p = player ? player->transform().position() : glm::vec3(0.0f);
        log("player start: opened, the player still where the last scene had them, " +
            std::to_string(terrain ? p.y - terrain->height(p.x, p.z) : 0.0f) + " m over this ground");
    }
    if (f == 10) ed->setMode(ve::Editor::Mode::Off);
    if (f == 100) report("back to the game");
    if (f == 101) ed->setMode(ve::Editor::Mode::Edit);
    if (f == 110) ed->setMode(ve::Editor::Mode::Play);
    if (f == 200) report("play");
    if (f == 201) engine().quit();
}

void EditorTest::update(float)
{
    ve::Editor* ed = engine().editor();
    if (!ed) return;
    ++m_frame;
    ve::Scene& s = scene();
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "ve_editortest_scene.json";

    if (m_frame == 5) ed->setMode(ve::Editor::Mode::Edit);
    if (ve::env::get("SAVANNA_EDITORTEST") == "bigworld") {
        if (m_frame >= 60) bigWorld();
        return;
    }
    if (ve::env::get("SAVANNA_EDITORTEST") == "start") {
        playerStart();
        return;
    }
    // SAVANNA_EDITORTEST=river: the swamp river selected with its profile
    // window open (with SAVANNA_EDITORTEST_SHOT, a screenshot), then quit.
    if (ve::env::get("SAVANNA_EDITORTEST") == "river") {
        if (m_frame == 20)
            if (auto* r = s.find("Swamp river")) {
                ed->select(r);
                ed->showRiverProfile(true);
            }
        if (m_frame == 120)
            if (const auto shot = ve::env::get("SAVANNA_EDITORTEST_SHOT")) renderer().requestCapture(std::string(*shot));
        if (m_frame == 130) engine().quit();
        return;
    }
    if (m_frame == 30) {
        const VkExtent2D e = renderer().graph().get(renderer().sceneColor()).extent;
        ed->requestPick(glm::ivec2(e.width / 2, e.height * 3 / 4)); // ground in front of the camera
        log("pick requested");
    }
    if (m_frame == 45) log(std::string("picked: ") + (ed->selected() ? ed->selected()->name() : "(nothing)"));
    if (m_frame == 50) {
        ve::Json cube{{"type", "GameObject"}, {"name", "Test cube"}, {"position", {20.0f, 4.0f, 14.0f}},
                      {"components", ve::Json::array({{{"type", "PrimitiveRenderer"}}, {{"type", "Rigidbody"}, {"fields", {{"type", 0}, {"shape", 1}}}}})}};
        ve::GameObject* c = ed->createObject(cube, nullptr, "Create cube");
        ve::GameObject* d = ed->duplicate(*c);
        ed->deleteObject(*d);
        log("created + duplicated + deleted, persistent=" + std::to_string(countPersistent(s)));
    }
    if (m_frame == 55) {
        ed->undo(); // restores the duplicate
        log("after undo, persistent=" + std::to_string(countPersistent(s)));
    }
    if (m_frame == 60) {
        ed->redo();
        log("after redo, persistent=" + std::to_string(countPersistent(s)));
    }
    if (m_frame == 65) log(ed->saveScene(file) ? "saved " + file.string() : "SAVE FAILED");
    if (m_frame == 70) {
        m_persistentAtPlay = countPersistent(s);
        ed->setMode(ve::Editor::Mode::Play);
        log("play");
    }
    if (m_frame == 100) {
        ed->setMode(ve::Editor::Mode::Edit);
        log("stop");
    }
    if (m_frame == 105) log("after stop, persistent=" + std::to_string(countPersistent(s)) + " (at play " + std::to_string(m_persistentAtPlay) + ")");
    if (m_frame == 110) ed->openScene(file);
    if (m_frame == 115) log("after reopen, persistent=" + std::to_string(countPersistent(s)));
    if (m_frame == 120) {
        if (auto* o = s.find("Test cube")) ed->select(o);
        log(std::string("selected for inspector: ") + (ed->selected() ? ed->selected()->name() : "(none)"));
    }
    // Rivers in the editor (docs/11-rivers.md, phase 5): drag the kopje
    // stream's mouth away from the river (no join), back onto it (snapped onto
    // its centre line, joinsInto set), undo / redo; then two locks, the lower
    // one upstream, so the profile view reports the second as clamped. All
    // put back before the stamp checks.
    if (m_frame == 121 && waterChecks()) m_frame = 120; // (again next frame until done)
    // Terrain: move the kopje stamp 40 m east; the terrain must rebuild there.
    auto boulders = [&](glm::vec2 p) -> size_t {
        auto* f = dynamic_cast<ve::Foliage*>(s.find("Foliage"));
        if (!f || !f->system() || f->layerIndex("Boulders") < 0) return 0;
        return f->system()->query(uint32_t(f->layerIndex("Boulders")), p, 25.0f).size();
    };
    if (m_frame == 125) {
        if (auto* f = dynamic_cast<ve::Foliage*>(s.find("Foliage"))) m_foliageSystem = f->system();
        if (auto* g = dynamic_cast<ve::GrassLayer*>(s.find("Grass")); g && g->pass()) m_grassPass = g->pass()->name();
        m_bouldersNew = boulders({160.0f, -80.0f});
        log("boulders near the kopje: " + std::to_string(boulders({120.0f, -80.0f})) + ", near the new spot " +
            std::to_string(m_bouldersNew));
        if (auto* t = ve::Terrain::find(s)) {
            m_terrainVersion = t->version();
            log("kopje height before: old " + std::to_string(t->height(120, -80)) + ", new spot " + std::to_string(t->height(160, -80)));
        }
        if (auto* k = s.find("Kopje")) {
            k->transform().setPosition(k->transform().position() + glm::vec3(40.0f, 0.0f, 0.0f));
            ed->select(k);
            if (ve::env::get("SAVANNA_EDITORTEST") == "hold") {
                // Look at it from above for a screenshot.
                if (auto* cam = s.find("Editor Camera")) {
                    cam->transform().setPosition({160.0f, 110.0f, 30.0f});
                }
            }
        }
    }
    // (The terrain looks for edits every quarter second: wait for its rebuild.)
    if (m_frame == 145)
        if (auto* t = ve::Terrain::find(s); t && t->version() <= m_terrainVersion && ++m_stampWait < 600) {
            m_frame = 144;
            return;
        }
    if (m_frame == 145) {
        // The reopened scene loads in the background: vegetation may only exist now.
        if (!m_foliageSystem)
            if (auto* f = dynamic_cast<ve::Foliage*>(s.find("Foliage"))) m_foliageSystem = f->system();
        if (m_grassPass.empty())
            if (auto* g = dynamic_cast<ve::GrassLayer*>(s.find("Grass")); g && g->pass()) m_grassPass = g->pass()->name();
        if (auto* t = ve::Terrain::find(s))
            log("terrain rebuilt: " + std::string(t->version() > m_terrainVersion ? "yes" : "NO") + ", old " +
                std::to_string(t->height(120, -80)) + ", new spot " + std::to_string(t->height(160, -80)));
    }
    // The scene reopened in Edit mode must finish loading: every load task
    // (e.g. "Streaming the world") has to settle without the game running.
    if (m_frame == 175 && engine().loading() && ++m_reopenWait < 3000) {
        m_frame = 174; // (again next frame)
        return;
    }
    if (m_frame == 175) log(std::string("reopened scene finished loading in Edit mode: ") + (engine().loading() ? "NO" : "yes"));
    // Vegetation follows (its own throttle): moving a stamp is a local change,
    // so foliage and grass refresh the area around it in place (no new system).
    if (m_frame == 175) {
        auto* f = dynamic_cast<ve::Foliage*>(s.find("Foliage"));
        auto* g = dynamic_cast<ve::GrassLayer*>(s.find("Grass"));
        log(std::string("vegetation followed the stamp in place: foliage ") + (f && m_foliageSystem && f->system() == m_foliageSystem ? "yes" : "NO") +
            ", grass " + (g && g->pass() && g->pass()->name() == m_grassPass ? "yes" : "NO") + "; boulders near the old spot " +
            std::to_string(boulders({120.0f, -80.0f})) + ", near the new spot " + std::to_string(boulders({160.0f, -80.0f})) +
            " (was " + std::to_string(m_bouldersNew) + ")");
        m_foliageSystem = nullptr;
        m_frame = 600;
    }
    // Terrain brushes: raise a hill and paint desert next to it (incremental
    // rebuild: foliage and grass must refresh, not be recreated), save, reload.
    const glm::vec2 hill(60.0f, 60.0f), sand(80.0f, 60.0f);
    if (m_frame == 605) {
        auto* t = ve::Terrain::find(s);
        auto* f = dynamic_cast<ve::Foliage*>(s.find("Foliage"));
        auto* g = dynamic_cast<ve::GrassLayer*>(s.find("Grass"));
        if (t && f && g && g->pass()) {
            m_foliageSystem = f->system();
            m_grassPass = g->pass()->name();
            m_terrainVersion = t->version();
            m_heightBefore = t->height(hill.x, hill.y);
            log("brush: height before " + std::to_string(m_heightBefore) + ", desert weight " +
                std::to_string(t->biomeWeight("Desert", sand.x, sand.y)));
            ve::Terrain::Brush raise;
            raise.radius = 8.0f;
            raise.strength = 1.0f;
            for (int i = 0; i < 30; ++i) t->applyBrush(raise, hill, 0.05f); // +12 m at the centre
            ve::Terrain::Brush paint;
            paint.mode = ve::Terrain::Brush::Mode::Paint;
            paint.radius = 6.0f;
            paint.strength = 1.0f;
            for (size_t b = 0; b < t->biomes.size(); ++b)
                if (t->biomes[b].name == "Desert") paint.biome = int(b);
            for (int i = 0; i < 10; ++i) t->applyBrush(paint, sand, 0.05f);
            ed->select(t);
            if (auto* cam = s.find("Editor Camera")) cam->transform().setPosition({hill.x, m_heightBefore + 25.0f, hill.y + 70.0f});
        }
    }
    if (m_frame == 636) {
        if (const auto shot = ve::env::get("SAVANNA_EDITORTEST_SHOT")) renderer().requestCapture(std::string(*shot)); // the brushed hill
    }
    if (m_frame == 640) {
        auto* t = ve::Terrain::find(s);
        auto* f = dynamic_cast<ve::Foliage*>(s.find("Foliage"));
        auto* g = dynamic_cast<ve::GrassLayer*>(s.find("Grass"));
        if (t && f && g) {
            m_editedTiles = t->editedTiles();
            log("brush: rebuilt " + std::string(t->version() > m_terrainVersion ? "yes" : "NO") + ", height after " +
                std::to_string(t->height(hill.x, hill.y)) + " (+" + std::to_string(t->height(hill.x, hill.y) - m_heightBefore) +
                "), desert weight " + std::to_string(t->biomeWeight("Desert", sand.x, sand.y)) + ", edited tiles " +
                std::to_string(m_editedTiles));
            log(std::string("brush: foliage kept its system (refreshed in place) ") + (f->system() == m_foliageSystem ? "yes" : "NO") +
                ", grass kept its pass " + (g->pass() && g->pass()->name() == m_grassPass ? "yes" : "NO") + ", collider tiles " +
                std::to_string(t->colliderTiles()));
        }
        m_foliageSystem = nullptr;
        log(ed->saveScene(file) ? "brush: saved" : "brush: SAVE FAILED");
    }
    if (m_frame == 645) ed->openScene(file);
    if (m_frame == 680) {
        if (auto* t = ve::Terrain::find(s))
            log("brush: after reopen, edited tiles " + std::to_string(t->editedTiles()) + " (saved " + std::to_string(m_editedTiles) +
                "), height " + std::to_string(t->height(hill.x, hill.y)) + ", desert weight " +
                std::to_string(t->biomeWeight("Desert", sand.x, sand.y)));
    }
    if (m_frame == 682) {
        // Prefabs: save a configured object, make a new one from the file.
        const std::string path = (std::filesystem::temp_directory_path() / "ve_editortest_torch.prefab").string();
        auto* torch = dynamic_cast<Torch*>(s.find("Torch"));
        if (torch) {
            torch->intensity = 9.25f;
            const bool saved = ve::prefab::save(*torch, path);
            ve::prefab::clearCache(); // read it back from the file
            ve::GameObject* copy = ve::prefab::instantiate(s, path, {5.0f, 3.0f, 5.0f});
            auto* t2 = dynamic_cast<Torch*>(copy);
            const auto* link = copy ? copy->getComponent<ve::PrefabInstance>() : nullptr;
            log(std::string("prefab: saved ") + (saved ? "yes" : "NO") + ", instance is a Torch " + (t2 ? "yes" : "NO") + ", intensity " +
                (t2 ? std::to_string(t2->intensity) : std::string("?")) + ", new id " + (copy && copy->id() != torch->id() ? "yes" : "NO") +
                ", linked to the file " + (link && link->prefab == path ? "yes" : "NO"));
            std::filesystem::remove(path);
        } else {
            log("prefab: no Torch in the scene");
        }
    }
    if (m_frame == 683) {
        // Model markers: SNAP / BOX / EXCL nodes in a glTF become components.
        const std::string path = (std::filesystem::temp_directory_path() / "ve_editortest_markers.gltf").string();
        ve::Json g{{"asset", {{"version", "2.0"}}}, {"scene", 0}, {"scenes", {{{"nodes", {0}}}}}};
        g["nodes"] = ve::Json::array({
            {{"name", "Piece"}, {"children", {1, 2, 3, 4, 5, 6, 7}}},
            {{"name", "SNAP"}, {"translation", {1, 0, 0}}},
            {{"name", "SNAP_fence_fence+grid.002"}, {"translation", {0, 1, 0}}},
            {{"name", "SNAP_door_door-opening_align"}, {"rotation", {0, 0.7071068, 0, 0.7071068}}, {"extras", {{"accepts", "*"}}}},
            {{"name", "BOX"}, {"translation", {0, 1, 0}}, {"scale", {2, 1, 0.5}}},
            {{"name", "EXCL_circle"}, {"scale", {3, 1, 3}}, {"extras", {{"grass", false}}}},
            {{"name", "BOX_mesh"}, {"mesh", 0}, {"scale", {2, 2, 2}}},
            {{"name", "SNAPSHOT"}},
        });
        // One triangle (0,0,0) (1,0,0) (0,2,1).
        g["buffers"] = {{{"byteLength", 36}, {"uri", "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAAEAAAIA/"}}};
        g["bufferViews"] = {{{"buffer", 0}, {"byteLength", 36}}};
        g["accessors"] = {{{"bufferView", 0}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {1, 2, 1}}}};
        g["meshes"] = {{{"primitives", {{{"attributes", {{"POSITION", 0}}}}}}}};
        std::ofstream(path) << g.dump();

        ve::GameObject& o = s.spawn("Markers test");
        o.transform().setPosition({30.0f, 0.0f, 30.0f});
        o.addComponent<ve::ModelInstance>().path = path;
        m_markers = &o;
    }
    if (m_frame == 686) {
        if (ve::GameObject* found = m_markers.get(s)) {
            ve::GameObject& o = *found;
            auto near = [](glm::vec3 a, glm::vec3 b) { return glm::length(a - b) < 1e-3f; };
            const auto* plain = componentOn<ve::SnapPoint>(o, "SNAP");
            const auto* fence = componentOn<ve::SnapPoint>(o, "SNAP_fence_fence+grid.002");
            const auto* door = componentOn<ve::SnapPoint>(o, "SNAP_door_door-opening_align");
            const auto* box = componentOn<ve::PlacementBox>(o, "BOX");
            const auto* excl = componentOn<ve::FoliageExclusion>(o, "EXCL_circle");
            const auto* meshBox = componentOn<ve::PlacementBox>(o, "BOX_mesh");
            const bool meshHidden = !componentOn<ve::MeshRenderer>(o, "BOX_mesh");
            const bool notMarker = !componentOn<ve::SnapPoint>(o, "SNAPSHOT");
            const bool ok = plain && plain->type == "grid" && plain->accepts == "grid" && near(plain->worldPosition(), {31, 0, 30}) &&
                            fence && fence->type == "fence" && fence->accepts == "fence, grid" && !fence->alignRotation && door &&
                            door->type == "door" && door->accepts == "*" && door->alignRotation && near(door->worldFacing(), {1, 0, 0}) &&
                            box && near(box->halfExtents, {2, 1, 0.5f}) && near(box->center, {0, 0, 0}) && excl && !excl->box &&
                            std::abs(excl->radius - 3.0f) < 1e-3f && !excl->grass && excl->foliage && meshBox &&
                            near(meshBox->center, {1, 2, 1}) && near(meshBox->halfExtents, {1, 2, 1}) && meshHidden && notMarker &&
                            ve::placement::snapPointsOf(o).size() == 3 && ve::placement::volumeOf(o).size() == 2;
            log(std::string("markers: ") + (ok ? "ok" : "WRONG") + " (snap points " + std::to_string(ve::placement::snapPointsOf(o).size()) +
                ", boxes " + std::to_string(ve::placement::volumeOf(o).size()) + ")");
            o.destroy();
        } else {
            log("markers: WRONG (the test object is gone)");
        }
        m_markers.reset();
        std::filesystem::remove(std::filesystem::temp_directory_path() / "ve_editortest_markers.gltf");
    }
    if (m_frame == 687) {
        // Prefab overrides and propagation: two instances, each changing something;
        // the prefab changes (Apply from a third); each keeps its own changes and
        // gets the rest. Then the compact scene form, Revert, and a legacy
        // full-copy instance adopting part ids.
        const std::string path = (std::filesystem::temp_directory_path() / "ve_editortest_lamp.prefab").string();
        ve::GameObject& src = s.spawn("Lamp post");
        src.persistent = true;
        auto addChild = [&](ve::GameObject& parent, const char* name, glm::vec3 at) -> ve::GameObject& {
            ve::GameObject& c = s.spawn(name);
            c.persistent = true;
            c.setParent(&parent, false);
            c.transform().setLocalPosition(at);
            return c;
        };
        ve::GameObject& lampSrc = addChild(src, "Lamp", {0, 3, 0});
        auto& light = lampSrc.addComponent<ve::PointLight>();
        light.persistent = true;
        light.intensity = 3.0f;
        addChild(src, "Post", {0, 1, 0});
        const bool saved = ve::prefab::save(src, path);
        src.destroy();
        ve::prefab::clearCache();
        ve::GameObject* a = ve::prefab::instantiate(s, path, {40, 0, 40});
        ve::GameObject* b = ve::prefab::instantiate(s, path, {44, 0, 40});
        ve::GameObject* c = ve::prefab::instantiate(s, path, {48, 0, 40});
        auto child = [](ve::GameObject* o, const char* name) -> ve::GameObject* {
            if (!o) return nullptr;
            for (ve::Transform* t : o->transform().children())
                if (t->gameObject().name() == name && !t->gameObject().isDestroyed()) return &t->gameObject();
            return nullptr;
        };
        auto lampOf = [&](ve::GameObject* o) { ve::GameObject* l = child(o, "Lamp"); return l ? l->getComponent<ve::PointLight>() : nullptr; };
        if (!a || !b || !c || !lampOf(a)) {
            log("prefab overrides: NO (instances: " + std::string(a && b && c ? "yes" : "NO") + ")");
        } else {
            const uint64_t aLampId = child(a, "Lamp")->id();
            lampOf(a)->intensity = 9.0f;                    // A: a field
            child(b, "Post")->destroy();                    // B: a child removed...
            addChild(*b, "Flag", {0, 4, 0});                // ...and one added
            const size_t ovA = ve::prefab::countOverrides(ve::prefab::overridesOf(*a));
            const size_t ovB = ve::prefab::countOverrides(ve::prefab::overridesOf(*b));
            // The prefab changes: the light turns red, a sign is added (Apply from C).
            lampOf(c)->color = {1, 0, 0};
            addChild(*c, "Sign", {1, 1, 0});
            const uint64_t aId = a->id(), bId = b->id();
            c = ve::prefab::applyToPrefab(*c);
            a = s.findById(aId);
            b = s.findById(bId);
            const bool aOk = a && lampOf(a) && std::abs(lampOf(a)->intensity - 9.0f) < 1e-4f && lampOf(a)->color.r > 0.99f &&
                             lampOf(a)->color.g < 0.01f && child(a, "Sign") && child(a, "Post");
            const bool bOk = b && lampOf(b) && std::abs(lampOf(b)->intensity - 3.0f) < 1e-4f && lampOf(b)->color.r > 0.99f &&
                             child(b, "Sign") && !child(b, "Post") && child(b, "Flag");
            const bool idsKept = a && child(a, "Lamp") && child(a, "Lamp")->id() == aLampId;
            log("prefab overrides: saved " + std::string(saved ? "yes" : "NO") + ", counted " + std::to_string(ovA) + " / " +
                std::to_string(ovB) + " " + (ovA == 1 && ovB == 2 ? "yes" : "NO") + "; after Apply: A kept its intensity and got the red light + sign " +
                (aOk ? "yes" : "NO") + ", B kept its removed post + flag and got the rest " + (bOk ? "yes" : "NO") + ", child ids kept " +
                (idsKept ? "yes" : "NO"));
            // Scene form: prefab + overrides; loading it rebuilds the same thing.
            if (a) {
                const ve::Json stored = ve::SceneSerializer::serializeObject(*a);
                const bool compact = stored.contains("prefab") && stored.contains("overrides") && !stored.contains("children");
                a->destroy();
                ve::GameObject* back = ve::SceneSerializer::createObject(s, stored);
                const bool same = back && back->id() == aId && lampOf(back) && std::abs(lampOf(back)->intensity - 9.0f) < 1e-4f && child(back, "Sign");
                // Revert: exactly the prefab again.
                ve::GameObject* reverted = back ? ve::prefab::revert(*back) : nullptr;
                const bool revertOk = reverted && lampOf(reverted) && std::abs(lampOf(reverted)->intensity - 3.0f) < 1e-4f &&
                                      ve::prefab::countOverrides(ve::prefab::overridesOf(*reverted)) == 0;
                log("prefab scene form: compact " + std::string(compact ? "yes" : "NO") + " (" + std::to_string(stored.dump().size()) +
                    " bytes), loads back the same " + (same ? "yes" : "NO") + ", revert " + (revertOk ? "yes" : "NO"));
                if (reverted) reverted->destroy();
            }
            // An instance saved whole by an older version (no part ids): it adopts them.
            std::function<void(ve::Json&)> strip = [&](ve::Json& j) {
                j.erase("pid");
                if (j.contains("children"))
                    for (ve::Json& k : j["children"]) strip(k);
            };
            ve::Json legacy = (*ve::prefab::load(path))["object"]; // (the prefab's tree, as an old scene stored copies)
            strip(legacy);
            legacy["components"].push_back({{"type", "PrefabInstance"}, {"fields", {{"prefab", path}}}});
            ve::GameObject* old = ve::SceneSerializer::createObject(s, legacy, nullptr, true);
            const size_t oldOv = old ? ve::prefab::countOverrides(ve::prefab::overridesOf(*old)) : 99;
            log(std::string("prefab legacy instance: adopted part ids, no overrides ") + (oldOv == 0 ? "yes" : "NO"));
            for (ve::GameObject* o : {old, b, c})
                if (o) o->destroy();
        }
        std::filesystem::remove(path);
        ve::prefab::clearCache();
    }
    if (m_frame == 688) {
        // Imported heightmaps: a raw 16-bit gradient over a small terrain (a
        // snapshot on its own: the level's terrain isn't touched).
        const std::filesystem::path heightFile = std::filesystem::temp_directory_path() / "ve_editortest_height.r16";
        {
            std::ofstream out(heightFile, std::ios::binary);
            for (int j = 0; j < 65; ++j)
                for (int i = 0; i < 65; ++i) {
                    const auto v = uint16_t(std::lround(double(i) / 64.0 * 65535.0)); // 0 at -x, white at +x
                    out.put(char(v & 0xff));
                    out.put(char(v >> 8));
                }
        }
        ve::TerrainShape shape;
        shape.size = 128.0f;
        shape.borderStart = shape.borderEnd = 1e6f; // (no border mountains)
        shape.heightmap = heightFile.string();
        shape.heightRange = {0.0f, 100.0f};
        bool loaded = false;
        try {
            shape.heightmapData = ve::TerrainHeightmap::load(shape.heightmap);
            loaded = shape.heightmapData && shape.heightmapData->width == 65;
        } catch (const std::exception& e) {
            log(std::string("heightmap: NOT loaded: ") + e.what());
        }
        const ve::TerrainData flat(shape, glm::vec3(0.0f), {ve::TerrainBiome{}}, {}, 8u << 20);
        const float a = flat.height(-32.0f, 0.0f), b = flat.height(32.0f, 10.0f);
        shape.proceduralOnHeightmap = 1.0f;
        shape.noiseAmplitude = 8.0f;
        const ve::TerrainData detailed(shape, glm::vec3(0.0f), {ve::TerrainBiome{}}, {}, 8u << 20);
        const float c = detailed.height(-32.0f, 0.0f);
        log("heightmap: loaded " + std::string(loaded ? "yes" : "NO") + ", heights " + std::to_string(a) + " / " + std::to_string(b) +
            " where 25 / 75 expected " + (std::abs(a - 25.0f) < 0.05f && std::abs(b - 75.0f) < 0.05f ? "yes" : "NO") +
            "; procedural detail on top moves it " + std::to_string(c - a) + " m " + (std::abs(c - a) > 0.01f && std::abs(c - a) < 8.0f ? "yes" : "NO"));
        std::filesystem::remove(heightFile);
    }
    if (m_frame == 689) {
        // Cooked terrain sectors: cook a small terrain (2 x 2 sectors), read it
        // back in a fresh snapshot (it must match live generation), then move a
        // stamp: only the sectors it left and reached go stale.
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "ve_editortest_world";
        std::filesystem::remove_all(dir);
        ve::TerrainShape shape;
        shape.size = 512.0f;
        shape.borderStart = 150.0f;
        shape.borderEnd = 240.0f;
        ve::TerrainBiome grass, rock;
        grass.name = "Grass";
        rock.name = "Rock";
        rock.maxSlope = 1.0f;
        rock.minHeight = 12.0f;
        ve::TerrainStampShape hillStamp;
        hillStamp.mode = ve::TerrainStampShape::Mode::Raise;
        hillStamp.radius = 20.0f;
        hillStamp.height = 25.0f;
        auto make = [&](glm::vec3 stampAt, std::shared_ptr<ve::TerrainSectorCache> cache) {
            auto d = std::make_shared<ve::TerrainData>(shape, glm::vec3(0.0f), std::vector<ve::TerrainBiome>{grass, rock},
                                                       std::vector<std::pair<glm::vec3, ve::TerrainStampShape>>{{stampAt, hillStamp}}, 8u << 20);
            ve::TerrainData::Cooking c;
            c.cache = std::move(cache);
            c.shapeHash = 1234;
            const float r = hillStamp.radius + hillStamp.falloff + 4.0f;
            c.sources.push_back({{stampAt.x - r, stampAt.z - r, stampAt.x + r, stampAt.z + r}, uint64_t(stampAt.x * 1000.0f) + 7u});
            d->setCooking(std::move(c));
            return d;
        };
        const glm::vec3 at(100.0f, 0.0f, 100.0f), moved(-100.0f, 0.0f, -100.0f);
        auto cooker = make(at, std::make_shared<ve::TerrainSectorCache>(dir));
        const glm::ivec2 n = cooker->sectorCount();
        bool wrote = n == glm::ivec2(2, 2);
        for (int z = 0; z < n.y; ++z)
            for (int x = 0; x < n.x; ++x) wrote = cooker->cookSector(x, z) && wrote;
        auto cooked = make(at, std::make_shared<ve::TerrainSectorCache>(dir)); // (files read afresh)
        auto live = make(at, nullptr);
        // First touch of every tile: reading sector files vs generating.
        auto touch = [](const ve::TerrainData& d) {
            const auto t0 = std::chrono::steady_clock::now();
            float sum = 0.0f;
            for (float z = -250.0f; z <= 250.0f; z += 64.0f)
                for (float x = -250.0f; x <= 250.0f; x += 64.0f) sum += d.height(x, z) + d.biomeWeight(1, x, z);
            (void)sum;
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        };
        const double readMs = touch(*cooked), liveMs = touch(*live);
        float dh = 0.0f, dw = 0.0f;
        for (float z = -250.0f; z <= 250.0f; z += 3.7f)
            for (float x = -250.0f; x <= 250.0f; x += 3.7f) {
                dh = std::max(dh, std::abs(cooked->height(x, z) - live->height(x, z)));
                dw = std::max(dw, std::abs(cooked->biomeWeight(1, x, z) - live->biomeWeight(1, x, z)));
            }
        const bool allCooked = cooked->tilesFromCooked() > 0 && cooked->tilesGenerated() == 0;
        auto after = make(moved, std::make_shared<ve::TerrainSectorCache>(dir));
        std::string stale;
        for (int z = 0; z < n.y; ++z)
            for (int x = 0; x < n.x; ++x)
                if (!after->sectorCurrent(x, z)) stale += "(" + std::to_string(x) + "," + std::to_string(z) + ")";
        log("cooked sectors: " + std::to_string(n.x) + "x" + std::to_string(n.y) + " written " + (wrote ? "yes" : "NO") +
            ", read back " + std::to_string(cooked->tilesFromCooked()) + " tiles, none generated " + (allCooked ? "yes" : "NO") +
            ", max height error " + std::to_string(dh) + " m, biome error " + std::to_string(dw) + " " +
            (dh < 0.01f && dw < 0.01f ? "yes" : "NO") + "; moving the stamp makes " + stale + " stale " +
            (stale == "(0,0)(1,1)" ? "yes" : "NO") + " (16 tiles: read " + std::to_string(int(readMs)) + " ms, generated " +
            std::to_string(int(liveMs)) + " ms)");
        std::filesystem::remove_all(dir);
        // Environmental maps on a made-up terrain: a 1 km plain at 50 m with a
        // hill in one corner (water runs off it) and a pit going below the water
        // level in the other (a lake, and a hollow the sky is partly hidden in).
        {
            const std::filesystem::path mapDir = std::filesystem::temp_directory_path() / "ve_editortest_maps";
            std::filesystem::remove_all(mapDir);
            ve::TerrainShape flat;
            flat.size = 1024.0f;
            flat.baseHeight = 50.0f;
            flat.noiseAmplitude = 0.0f;
            flat.waves = glm::vec3(0.0f);
            flat.borderStart = flat.borderEnd = 1e6f;
            ve::TerrainStampShape hillShape, pitShape;
            hillShape.mode = pitShape.mode = ve::TerrainStampShape::Mode::Raise;
            hillShape.radius = 40.0f;
            hillShape.falloff = 260.0f;
            hillShape.height = 150.0f;
            pitShape.radius = 50.0f;
            pitShape.falloff = 60.0f;
            pitShape.height = -70.0f;
            pitShape.exponent = 1.0f;
            const glm::vec3 hillAt(-250.0f, 0.0f, -250.0f), pitAt(250.0f, 0.0f, 250.0f);
            auto td = std::make_shared<ve::TerrainData>(flat, glm::vec3(0.0f), std::vector<ve::TerrainBiome>{ve::TerrainBiome{}},
                                                        std::vector<std::pair<glm::vec3, ve::TerrainStampShape>>{{hillAt, hillShape}, {pitAt, pitShape}},
                                                        8u << 20);
            ve::TerrainData::Cooking cooking;
            cooking.cache = std::make_shared<ve::TerrainSectorCache>(mapDir);
            cooking.shapeHash = 99;
            td->setCooking(std::move(cooking));
            const ve::TerrainMapSettings ms;
            const auto t0 = std::chrono::steady_clock::now();
            const ve::TerrainMaps maps(td, ms, 0.0f, mapDir / "maps");
            using M = ve::TerrainMap;
            const float slopeSide = maps.value(M::Slope, {-250.0f, -100.0f}), slopePlain = maps.value(M::Slope, {300.0f, -300.0f});
            const float shadePit = maps.value(M::Shade, {250.0f, 250.0f}), shadePlain = maps.value(M::Shade, {-300.0f, 300.0f});
            const float flowTop = maps.value(M::Flow, {-250.0f, -250.0f}), flowFoot = maps.value(M::Flow, {-60.0f, -60.0f});
            const float nearLake = maps.value(M::WaterDistance, {250.0f, 330.0f}), farLake = maps.value(M::WaterDistance, {-300.0f, 300.0f});
            const float wetLake = maps.value(M::Moisture, {250.0f, 320.0f}), wetFar = maps.value(M::Moisture, {-300.0f, 300.0f});
            const double ms0 = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            // Cooked: written, then read back by another snapshot the same.
            const glm::ivec2 sectors = maps.sectorCount();
            bool mapsWrote = sectors == glm::ivec2(4, 4);
            for (int z = 0; z < sectors.y; ++z)
                for (int x = 0; x < sectors.x; ++x) mapsWrote = maps.cookSector(x, z) && mapsWrote;
            const ve::TerrainMaps again(td, ms, 0.0f, mapDir / "maps");
            float diff = 0.0f;
            for (float z = -500.0f; z <= 500.0f; z += 37.0f)
                for (float x = -500.0f; x <= 500.0f; x += 37.0f)
                    for (int m = 0; m < int(M::Count); ++m) diff = std::max(diff, std::abs(again.value(M(m), {x, z}) - maps.value(M(m), {x, z})));
            const bool readBack = again.sectorsRead() > 0 && again.sectorsComputed() == 0 && again.globalCooked() && diff == 0.0f;
            std::string ruleError;
            const auto rules = ve::TerrainMapRule::parse("moisture:0.5..1~0.1, waterDistance:0..80, wetness:1..2", &ruleError);
            const bool rulesOk = rules.size() == 2 && !ruleError.empty() && rules[0].factor(0.7f) == 1.0f && rules[0].factor(0.3f) == 0.0f &&
                                 rules[1].map == M::WaterDistance && rules[1].factor(200.0f) == 0.0f;
            const bool ok = slopeSide > slopePlain + 0.1f && shadePit > shadePlain + 0.05f && flowFoot > flowTop + 0.1f &&
                            nearLake < 60.0f && farLake > 400.0f && wetLake > 0.8f && wetFar < 0.4f;
            log("environment maps: slope hill side " + std::to_string(slopeSide) + " / plain " + std::to_string(slopePlain) + ", shade pit " +
                std::to_string(shadePit) + " / plain " + std::to_string(shadePlain) + ", flow hill foot " + std::to_string(flowFoot) + " / top " +
                std::to_string(flowTop) + ", water distance " + std::to_string(int(nearLake)) + " / " + std::to_string(int(farLake)) +
                " m, moisture " + std::to_string(wetLake) + " / " + std::to_string(wetFar) + " " + (ok ? "yes" : "NO") + "; cooked " +
                (mapsWrote ? "yes" : "NO") + ", read back the same " + (readBack ? "yes" : "NO") + "; rules " + (rulesOk ? "yes" : "NO") + " (" +
                std::to_string(int(ms0)) + " ms)");
            std::filesystem::remove_all(mapDir);
        }
        // The level's terrain, through Terrain (its sector stamps hash the scene's stamps and roads).
        if (ve::Terrain* t = ve::Terrain::find(s)) {
            std::string error;
            const int cookedNow = t->cookSectors(false, &error);
            const ve::Terrain::CookStatus st = t->cookStatus();
            log("level terrain sectors: " + std::to_string(st.current) + " of " + std::to_string(st.sectors) + " current (cooked " +
                std::to_string(cookedNow) + " now" + (error.empty() ? "" : ": " + error) + "; tiles read " + std::to_string(st.tilesFromCooked) +
                ", generated " + std::to_string(st.tilesGenerated) + ") " +
                (st.sectors == 0 || (cookedNow >= 0 && st.current == st.sectors) ? "yes" : "NO"));
        }
    }
    if (m_frame == 690) {
        // Cooked foliage: once the level's foliage has streamed in, cook its
        // sectors and rebuild the system (it then loads cooked cells), compare
        // them with live placement, then clear a spot (an exclusion): only the
        // sectors around it go stale, and the background cook redoes them.
        if (auto* foliage = s.findFirst<ve::Foliage>()) {
            m_cookFoliage = foliage;
            m_cookStage = 1;
            m_cookFrame = m_frame;
        } else {
            log("foliage cook: NO (no Foliage in the level)");
        }
    }
    auto* cookFoliage = m_cookStage > 0 ? dynamic_cast<ve::Foliage*>(m_cookFoliage.get(s)) : nullptr;
    ve::FoliageSystem* cookSys = cookFoliage ? cookFoliage->system() : nullptr;
    auto streamed = [&] { return cookSys && cookSys->stats().pending == 0 && cookSys->stats().cells > 0; };
    if (m_cookStage > 0 && m_cookStage < 6 && !cookSys) {
        log("foliage cook: NO (the Foliage system is gone)");
        m_cookStage = 6;
    } else if (m_cookStage > 0 && m_cookStage < 5 && m_frame > m_cookFrame + 4000) {
        log("foliage cook: NO (timed out at stage " + std::to_string(m_cookStage) + ")");
        m_cookStage = 6;
    }
    if (m_cookStage == 1 && m_frame > m_cookFrame + 30 && streamed()) {
        const auto t0 = std::chrono::steady_clock::now();
        std::string error;
        const int cooked = cookSys->cookSectors(false, &error);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const glm::ivec4 r = cookSys->sectorRange();
        log("foliage cook: wrote " + std::to_string(cooked) + " of " + std::to_string((r.z - r.x + 1) * (r.w - r.y + 1)) + " sectors in " +
            std::to_string(int(ms)) + " ms" + (error.empty() ? "" : " (" + error + ")") + " " + (cooked >= 0 ? "yes" : "NO"));
        m_cookOldSystem = cookSys->id();
        cookFoliage->markDirty();
        m_cookStage = 2;
        m_cookFrame = m_frame;
    } else if (m_cookStage == 2 && cookSys->id() != m_cookOldSystem && streamed()) {
        const ve::FoliageStats st = cookSys->stats();
        std::vector<std::string> differLayers;
        const size_t differ = cookSys->cellsDifferingFromLive(&differLayers);
        std::string which;
        for (const std::string& l : differLayers) which += (which.empty() ? " (" : ", ") + l;
        if (!which.empty()) which += ")";
        log("foliage cooked cells: loaded " + std::to_string(st.cellsFromCooked) + " from sectors, placed " +
            std::to_string(st.cellsGenerated) + " live, " + std::to_string(differ) + " differ from live placement" + which + " " +
            (st.cellsFromCooked > 0 && st.cellsGenerated == 0 && differ == 0 ? "yes" : "NO"));
        // The fever trees follow moisture (their environment rule): wherever they stand it's wet.
        if (ve::Terrain* t = ve::Terrain::find(s); t && cookFoliage->layerIndex("Fever trees") >= 0) {
            const auto maps = t->maps();
            const auto layer = uint32_t(cookFoliage->layerIndex("Fever trees"));
            int trees = 0, dry = 0;
            for (float z = -1600.0f; z <= 1600.0f; z += 400.0f)
                for (float x = -1600.0f; x <= 1600.0f; x += 400.0f)
                    for (const glm::vec3& p : cookSys->query(layer, {x, z}, 200.0f)) {
                        ++trees;
                        dry += maps->value(ve::TerrainMap::Moisture, {p.x, p.z}) < 0.5f ? 1 : 0; // (0.6 with its fade: 0.54)
                    }
            log("fever trees follow moisture: " + std::to_string(trees) + " sampled, " + std::to_string(dry) + " on dry ground " +
                (trees > 0 && dry == 0 ? "yes" : "NO"));
        }
        ve::GameObject& clearing = s.spawn("Cook test clearing");
        clearing.transform().setPosition({300.0f, 0.0f, -300.0f});
        clearing.addComponent<ve::FoliageExclusion>().radius = 12.0f;
        m_cookClearing = &clearing;
        m_cookStage = 3;
        m_cookFrame = m_frame;
    } else if (m_cookStage == 3) {
        // Caught before the background cook redoes them.
        const glm::ivec4 r = cookSys->sectorRange();
        std::string stale;
        int count = 0;
        for (int z = r.y; z <= r.w; ++z)
            for (int x = r.x; x <= r.z; ++x)
                if (!cookSys->sectorCurrent(x, z)) {
                    stale += "(" + std::to_string(x) + "," + std::to_string(z) + ")";
                    ++count;
                }
        if (count > 0) {
            // (300, -300) with a 12 m clearing: sector (1, -2), plus neighbours within placement reach.
            log("foliage clearing at (300, -300) makes " + stale + " stale " +
                (stale.find("(1,-2)") != std::string::npos && count <= 4 ? "yes" : "NO"));
            if (ve::GameObject* c = m_cookClearing.get(s)) c->destroy();
            m_cookStage = 4;
            m_cookFrame = m_frame;
        }
    } else if (m_cookStage == 4 && m_frame > m_cookFrame + 30 && m_frame % 30 == 0) {
        const glm::ivec4 r = cookSys->sectorRange();
        int stale = 0;
        for (int z = r.y; z <= r.w; ++z)
            for (int x = r.x; x <= r.z; ++x) stale += cookSys->sectorCurrent(x, z) ? 0 : 1;
        if (stale == 0) {
            log("foliage background cook: every sector current again after the clearing went, " +
                std::to_string(cookSys->stats().sectorsCooked) + " sectors rewritten in the background yes");
            m_cookStage = 5;
        }
    }
    // Hand edits (phase 7), once the cook checks are over: take out a placed
    // acacia, add one by hand, thin an area to nothing; they show at once, the
    // added one can be chopped, the area makes its sector stale, and all of it
    // survives the background recook and a rebuild that reads cooked cells.
    const int acacias = cookFoliage ? cookFoliage->layerIndex("Acacias") : -1;
    if (m_cookStage == 5 && m_editStage == 0) {
        m_editStage = 1;
        m_editFrame = m_frame;
        if (acacias < 0) {
            log("foliage hand edits: NO (no Acacias layer)");
            m_editStage = 9;
        } else {
            const auto layer = uint32_t(acacias);
            // A loaded acacia near the camp, and another 150+ m away for the area.
            std::optional<ve::FoliageInstanceInfo> a, b;
            for (float r = 20.0f; r <= 600.0f && (!a || !b); r += 20.0f)
                for (const auto& i : cookSys->instancesNear(layer, {0.0f, 0.0f}, r)) {
                    if (!cookSys->isLoaded(i.id) || i.state != 0) continue;
                    if (!a) a = i;
                    else if (!b && glm::length(glm::vec2(i.position.x - a->position.x, i.position.z - a->position.z)) > 150.0f) b = i;
                }
            if (!a || !b) {
                log("foliage hand edits: NO (no loaded acacias near the camp)");
                m_editStage = 9;
            } else {
                auto& edits = cookFoliage->getComponent<ve::FoliageEdits>() ? *cookFoliage->getComponent<ve::FoliageEdits>()
                                                                             : cookFoliage->addComponent<ve::FoliageEdits>();
                edits.removed = {ve::FoliageEdits::removedKey("Acacias", a->id)};
                ve::FoliageEdits::Added added;
                added.layer = "Acacias";
                added.position = glm::vec2(a->position.x, a->position.z) + glm::vec2(7.0f, 5.0f);
                added.yaw = 0.5f;
                added.scale = 1.2f;
                edits.added = {added};
                m_editRemoved = a->id.packed();
                m_editAdded = cookSys->additionId({layer, added.position, added.yaw, added.scale, 0}).packed();
                m_editArea = {b->position.x, b->position.z};
                ve::GameObject& area = s.spawn("Edit test grove");
                area.transform().setPosition({m_editArea.x, 0.0f, m_editArea.y});
                auto& fa = area.addComponent<ve::FoliageArea>();
                fa.radius = 25.0f;
                fa.falloff = 5.0f;
                fa.layers = "Acacias:0";
                m_editAreaObject = &area;
                const size_t before = cookSys->instancesNear(layer, m_editArea, 20.0f).size();
                cookFoliage->applyEditsNow();
                const int sx = int(std::floor(m_editArea.x / 256.0f)), sz = int(std::floor(m_editArea.y / 256.0f));
                log("foliage area at (" + std::to_string(int(m_editArea.x)) + ", " + std::to_string(int(m_editArea.y)) + "): " +
                    std::to_string(before) + " acacias within 20 m before, its sector stale " + (!cookSys->sectorCurrent(sx, sz) ? "yes" : "NO"));
                m_editStage = 2;
            }
        }
    } else if (m_editStage >= 2 && m_editStage < 9 && (!cookSys || m_frame > m_editFrame + 4000)) {
        log("foliage hand edits: NO (timed out at stage " + std::to_string(m_editStage) + ")");
        m_editStage = 9;
    } else if (m_editStage == 2 && m_frame > m_editFrame + 10 && streamed()) {
        const auto layer = uint32_t(acacias);
        const ve::FoliageInstanceId removed = ve::FoliageInstanceId::unpack(m_editRemoved), added = ve::FoliageInstanceId::unpack(m_editAdded);
        const bool gone = !cookSys->isLoaded(removed) && !cookSys->instance(removed);
        const bool shown = cookSys->isLoaded(added) && cookSys->instance(added).has_value();
        cookSys->remove(added);
        const bool chopped = cookSys->state(added) == ve::kFoliageRemoved;
        cookSys->setState(added, 0);
        const size_t inArea = cookSys->instancesNear(layer, m_editArea, 20.0f).size();
        log(std::string("foliage hand edits: removed acacia gone ") + (gone ? "yes" : "NO") + ", added one loaded " + (shown ? "yes" : "NO") +
            ", choppable " + (chopped ? "yes" : "NO") + ", area thinned to " + std::to_string(inArea) + " " + (inArea == 0 ? "yes" : "NO"));
        m_editStage = 3;
    } else if (m_editStage == 3 && m_frame % 30 == 0) {
        // The background cook brings the area's sectors up to date; then rebuild from cooked cells.
        const glm::ivec4 r = cookSys->sectorRange();
        int stale = 0;
        for (int z = r.y; z <= r.w; ++z)
            for (int x = r.x; x <= r.z; ++x) stale += cookSys->sectorCurrent(x, z) ? 0 : 1;
        if (stale == 0) {
            m_editOldSystem = cookSys->id();
            cookFoliage->markDirty();
            m_editStage = 4;
        }
    } else if (m_editStage == 4 && cookSys->id() != m_editOldSystem && streamed()) {
        const ve::FoliageInstanceId removed = ve::FoliageInstanceId::unpack(m_editRemoved), added = ve::FoliageInstanceId::unpack(m_editAdded);
        const ve::FoliageStats st = cookSys->stats();
        const size_t differ = cookSys->cellsDifferingFromLive();
        const bool ok = !cookSys->isLoaded(removed) && cookSys->isLoaded(added) && st.cellsFromCooked > 0 && differ == 0 &&
                        cookSys->instancesNear(uint32_t(acacias), m_editArea, 20.0f).empty();
        log("foliage hand edits after the recook: " + std::to_string(st.cellsFromCooked) + " cells read cooked, " + std::to_string(differ) +
            " differ from live, removed still gone, added still there, area still clear " + (ok ? "yes" : "NO"));
        // Put the level back.
        if (auto* e = cookFoliage->getComponent<ve::FoliageEdits>()) cookFoliage->removeComponent(e);
        if (ve::GameObject* o = m_editAreaObject.get(s)) o->destroy();
        m_editStage = 5;
        m_editFrame = m_frame;
    } else if (m_editStage == 5 && m_frame > m_editFrame + 20 && streamed()) {
        m_editStage = 9; // (the cells around the edits placed again: the nav checks gather settled input)
    }

    // Cooked grass masks and navmesh tiles (phase 5), once the foliage checks are over.
    if (m_frame >= 690 && (m_cookStage == 0 || m_cookStage == 6 || m_editStage >= 9) && m_navStage == 0) {
        m_navStage = 1;
        if (auto* grass = dynamic_cast<ve::GrassLayer*>(s.find("Grass"))) {
            std::string error;
            const auto t0 = std::chrono::steady_clock::now();
            const int cooked = grass->cookSectors(false, &error);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            const auto cook = grass->maskCook();
            // Texel centres around the camp: cooked bytes vs the rules evaluated now.
            int compared = 0, differ = 0;
            if (cook) {
                const glm::vec2 o = cook->origin();
                const float tx = cook->texel();
                const uint64_t before = cook->texelsCooked();
                for (int iz = 0; iz < 200; ++iz)
                    for (int ix = 0; ix < 200; ++ix) {
                        const glm::vec2 p = glm::vec2(-200.0f, -200.0f) + glm::vec2(float(ix), float(iz)) * 2.0f;
                        const glm::vec2 c = o + (glm::floor((p - o) / tx) + 0.5f) * tx;
                        const glm::vec4 a = glm::clamp(cook->mask(c), 0.0f, 1.0f), b = glm::clamp(cook->liveMask(c), 0.0f, 1.0f);
                        ++compared;
                        for (int k = 0; k < 4; ++k) differ += std::lround(a[k] * 255.0f) != std::lround(b[k] * 255.0f) ? 1 : 0;
                    }
                log("grass mask cook: wrote " + std::to_string(cooked) + " sectors in " + std::to_string(int(ms)) + " ms, " +
                    std::to_string(compared) + " texels compared, " + std::to_string(cook->texelsCooked() - before) + " read cooked, " +
                    std::to_string(differ) + " bytes differ from live " +
                    (cooked >= 0 && cook->texelsCooked() - before == uint64_t(compared) && differ == 0 ? "yes" : "NO") +
                    (error.empty() ? "" : " (" + error + ")"));
            } else {
                log("grass mask cook: NO (no cooked mask" + (error.empty() ? "" : ": " + error) + ")");
            }
        }
        // Rebuild an area around the camp twice: the first brings it up to date
        // (the foliage above changed under it), the second has the same input
        // and must come back from the cooked tiles, with the same path.
        if (auto* nav = ve::NavMeshSurface::find(s); nav && nav->ready()) {
            nav->rebuild({-40.0f, -40.0f, 60.0f, 60.0f});
            m_navStage = 2;
            m_navFrame = m_frame;
        } else {
            m_navStage = 4;
        }
    } else if (m_navStage == 2 || m_navStage == 3) {
        auto* nav = ve::NavMeshSurface::find(s);
        const glm::vec3 from{0.0f, 0.0f, 0.0f}, to{40.0f, 0.0f, 30.0f};
        if (!nav || m_frame > m_navFrame + 1200) {
            log("nav tile cache: NO (timed out)");
            m_navStage = 4;
        } else if (m_frame > m_navFrame + 5 && nav->stats().pending == 0) {
            if (m_navStage == 2) {
                m_navPathBefore = nav->findPath(from, to).length();
                m_navCookedBefore = nav->stats().tilesCooked;
                m_navBuiltBefore = nav->stats().tilesBuiltNow;
                nav->rebuild({-40.0f, -40.0f, 60.0f, 60.0f});
                m_navStage = 3;
                m_navFrame = m_frame;
            } else {
                const uint32_t cooked = nav->stats().tilesCooked - m_navCookedBefore;
                const uint32_t built = nav->stats().tilesBuiltNow - m_navBuiltBefore;
                const float after = nav->findPath(from, to).length();
                char line[256];
                std::snprintf(line, sizeof(line), "nav tile cache: rebuilt area came back %u cooked, %u built; path %.2f m before, %.2f m after %s",
                              cooked, built, m_navPathBefore, after,
                              cooked > 0 && built == 0 && std::abs(after - m_navPathBefore) < 0.001f ? "yes" : "NO");
                log(line);
                m_navStage = 4;
            }
        }
    }
    if (m_frame >= 690 && m_navStage >= 4 && !m_doneLogged && ve::env::get("SAVANNA_EDITORTEST") != "hold") {
        m_doneLogged = true;
        log("done");
        engine().quit();
    }
    // SAVANNA_EDITORTEST=prefabs: only the prefab overrides checks (quick): on to them.
    if (m_frame == 10 && ve::env::get("SAVANNA_EDITORTEST") == "prefabs") m_frame = 686;
    // SAVANNA_EDITORTEST=cook: the terrain brush, save and reopen, then the cooking checks.
    if (m_frame == 10 && ve::env::get("SAVANNA_EDITORTEST") == "cook") m_frame = 600;
}

bool EditorTest::waterChecks()
{
    ve::Editor* ed = engine().editor();
    ve::Scene& s = scene();
    auto* river = dynamic_cast<ve::River*>(s.find("Swamp river"));
    auto* stream = dynamic_cast<ve::River*>(s.find("Kopje stream"));
    auto* terrain = ve::Terrain::find(s);
    ve::Spline* sp = stream ? stream->spline() : nullptr;
    if (!river || !stream || !terrain || !sp || sp->points().size() < 4) {
        log("water: the swamp river or the kopje stream missing NO");
        return false;
    }
    const size_t last = sp->points().size() - 1;
    if (m_waterStage == 0) {
        m_waterPoints = sp->points();
        const glm::vec3 mouth = sp->toWorld(sp->points()[last].position);
        const glm::vec3 before = sp->toWorld(sp->points()[last - 1].position);
        const glm::vec3 into = glm::normalize(glm::vec3(mouth.x - before.x, 0.0f, mouth.z - before.z));
        // Away from the water: back along the stream, past the river's banks.
        const glm::vec3 away = mouth - into * (0.5f * river->width + river->bankFalloff + 15.0f);
        ed->moveSplinePoint(*sp, last, away);
        const bool clearedAway = stream->joinsInto.id() == 0;
        // Back: a couple of metres off the river's centre line.
        const auto c = river->spline()->path()->closest(mouth, 1e4f, true);
        const glm::vec3 target = c.position + glm::vec3(1.5f, 0.0f, -1.0f);
        ed->moveSplinePoint(*sp, last, target);
        const glm::vec3 snapped = sp->toWorld(sp->points()[last].position);
        const auto on = river->spline()->path()->closest(snapped, 1e4f, true);
        const bool joined = stream->joinsInto.id() == river->id();
        ed->undo();
        const bool undone = stream->joinsInto.id() == 0;
        ed->redo();
        const bool redone = stream->joinsInto.id() == river->id();
        log("water: dragging the stream's mouth away from the river unjoins it: " + std::string(clearedAway ? "yes" : "NO") +
            "; dropped " + std::to_string(glm::length(glm::vec2(target.x - c.position.x, target.z - c.position.z))) +
            " m off the river's centre line it snaps onto it (" + std::to_string(on.separation) + " m off) and joins it: " +
            (joined && on.separation < 0.05f ? "yes" : "NO") + "; undo unjoins " + (undone ? "yes" : "NO") + ", redo joins " +
            (redone ? "yes" : "NO"));
        // Locks on points 1 and 2: point 1 lower than the water there, point 2 higher than point 1.
        const auto td = terrain->data();
        const int si = td->riverIndex(stream->id());
        const auto path = sp->path();
        const float y1 = si >= 0 ? td->riverSurface(size_t(si), path->pointDistance(1)) - 0.5f : 0.0f;
        const int lock = sp->channelIndex("lock");
        auto setY = [&](size_t i, float y) {
            ve::SplinePoint p = sp->points()[i];
            glm::vec3 w = sp->toWorld(p.position);
            w.y = y;
            p.position = sp->toLocal(w);
            sp->setPoint(i, p);
            sp->setPointChannel(i, lock, 1.0f);
        };
        setY(1, y1);
        setY(2, y1 + 2.0f);
        m_waterData = td.get();
        m_waterVersion = terrain->version();
        m_waterFrame = 0;
        m_waterStage = 1;
        return true;
    }
    if (m_waterStage == 1) {
        // Wait for the terrain to take the edits (a new snapshot with both locks).
        const auto td = terrain->data();
        const ve::RiverProfileView v = td.get() != m_waterData ? ve::riverProfileView(*td, stream->id()) : ve::RiverProfileView{};
        if (v.locks.size() < 2 && ++m_waterFrame < 1500) return true;
        const int si = td->riverIndex(stream->id()), ri = td->riverIndex(river->id());
        const bool linked = si >= 0 && td->riverLinks(size_t(si)).mouthRiver == ri && ri >= 0;
        const bool sizes = v.ground.size() == v.surface.size() && v.bed.size() == v.surface.size() && v.surface.size() > 10;
        const bool clamped = v.locks.size() == 2 && !v.locks[0].clamped() && v.locks[1].clamped() &&
                             std::abs(v.locks[1].held - v.locks[0].wanted) < 0.05f;
        log("water: the terrain links the stream into the river by its joinsInto: " + std::string(linked ? "yes" : "NO") +
            "; profile view " + std::to_string(v.surface.size()) + " entries every " + std::to_string(v.step) + " m (" + (sizes ? "yes" : "NO") +
            "); locks " + std::to_string(v.locks.size()) + ", the first held at " + (v.locks.empty() ? "-" : std::to_string(v.locks[0].held)) +
            " m, the second (asks for " + (v.locks.size() < 2 ? "-" : std::to_string(v.locks[1].wanted)) + " m) clamped to it: " +
            (clamped ? "yes" : "NO") + "; deep cuts " + std::to_string(v.cuts.size()));
        if (const auto* ws = s.findFirst<ve::WaterSurface>()) {
            const ve::WaterSurface::Stats st = ws->stats();
            uint32_t drawn = 0;
            for (const auto& c : ws->chunks()) drawn += c.level >= 0;
            const uint32_t counted = st.chunks[0] + st.chunks[1] + st.chunks[2];
            log("water: F1 stats - " + std::to_string(counted) + " chunks (" + std::to_string(st.chunks[0]) + " near, " +
                std::to_string(st.triangles[0]) + " triangles), " + std::to_string(st.bodies) + " bodies in " + std::to_string(st.sectors) +
                " sectors, solve " + std::to_string(st.solveMs) + " ms, build " + std::to_string(st.buildMs) + " ms: " +
                (counted == drawn && counted > 0 && st.bodies >= 3 && st.triangles[0] > 0 ? "yes" : "NO"));
        }
        // Editing the stream re-shapes only the land around it (and the roads
        // across it): not the river it joins, the pool or the swamp.
        glm::vec4 area(0.0f);
        const bool local = terrain->changedOnlyIn(m_waterVersion, area);
        auto in = [&](glm::vec2 p) { return p.x >= area.x && p.x <= area.z && p.y >= area.y && p.y <= area.w; };
        const bool small = local && !in({-330.0f, 40.0f}) && !in({-130.0f, 110.0f}) && !in({-470.0f, -420.0f});
        log("water: editing the stream rebuilt " + std::to_string(int(area.z - area.x)) + " x " + std::to_string(int(area.w - area.y)) +
            " m of land (x " + std::to_string(int(area.x)) + ".." + std::to_string(int(area.z)) + ", z " + std::to_string(int(area.y)) + ".." +
            std::to_string(int(area.w)) + "), not the pool, the swamp or the river's source: " + (small ? "yes" : "NO"));
        // Put the stream back as it was.
        sp->setPoints(m_waterPoints);
        stream->joinsInto = ve::ObjectRef<>();
        m_waterVersion = terrain->version();
        m_waterFrame = 0;
        m_waterStage = 2;
        return true;
    }
    if (m_waterStage == 2) {
        // Wait for the terrain to take that back (so the stamp checks that
        // follow see only their own rebuild).
        if (terrain->version() <= m_waterVersion && ++m_waterFrame < 1500) return true;
        m_waterStage = 3;
    }
    return false;
}

// Big worlds in the editor (docs/08-world-streaming.md, phase 8): switch the
// level to sector files, check Edit mode streams around the editor camera and
// cooks only around it, save (the outposts leave the scene file for their
// sectors' files), edit an outpost, save again (only its file changes), reopen
// far away (no sector read) and come back (the edit is there).
void EditorTest::bigWorld()
{
    ve::Editor* ed = engine().editor();
    ve::Scene& s = scene();
    if (engine().loading()) return;
    const auto tmp = std::filesystem::temp_directory_path();
    const std::filesystem::path dir = tmp / "ve_editortest_sectors", file = tmp / "ve_editortest_big.json";
    ve::GameObject* cam = s.find("Editor Camera");
    auto* w = ve::WorldStreamer::find(s);
    auto at = [&](glm::vec3 p) {
        if (cam) cam->transform().setPosition(p);
    };
    auto fileText = [](const std::filesystem::path& p) {
        std::ifstream in(p);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    auto sectorFiles = [&] {
        std::vector<std::filesystem::path> files;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec)) files.push_back(e.path());
        std::sort(files.begin(), files.end());
        return files;
    };
    auto finish = [&](const std::string& why) {
        if (!why.empty()) log("big world: NO (" + why + ")");
        log("done");
        m_bigStage = 99;
        engine().quit();
    };
    if (m_bigStage == 99) return;
    if (!cam || !w) return finish("no editor camera or WorldStreamer");
    const int since = m_frame - m_bigFrame;
    auto next = [&] {
        ++m_bigStage;
        m_bigFrame = m_frame;
    };
    switch (m_bigStage) {
    case 0: {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        for (const char* id : {"5a1e00000f010000", "5a1e00000f020000", "5a1e00000f030000"}) // (north-east, south-west, south)
            if (const uint64_t i = ve::SceneSerializer::idFromString(id); s.findById(i) || w->isUnloaded(i)) m_outposts.push_back(i);
        if (m_outposts.size() != 3)
            return finish("the three outposts aren't in the level: " + std::to_string(m_outposts.size()) + " loaded, " +
                          std::to_string(w->stats().unloaded) + " records, " + std::to_string(w->stats().loaded) + " loaded streamed");
        w->sectorFolder = dir.string();
        at({0.0f, 60.0f, 0.0f});
        next();
        break;
    }
    case 1:
        if (since < 40) break;
        {
            int out = 0;
            for (uint64_t id : m_outposts) out += w->isUnloaded(id) ? 1 : 0;
            const ve::WorldCookScope scope = ve::WorldStreamer::cookScope(s);
            log("big world: Edit mode streams around the camera: " + std::to_string(out) + " of 3 outposts streamed out " +
                (out == 3 ? "yes" : "NO") + "; background cooks within " + std::to_string(int(scope.radius)) + " m of it " +
                (scope.limited && scope.contains({-10.0f, -10.0f, 10.0f, 10.0f}) && !scope.contains({1900.0f, 1900.0f, 2000.0f, 2000.0f}) ? "yes" : "NO"));
            const bool saved = ed->saveScene(file);
            const std::string scene = fileText(file);
            bool inScene = false, inSectors = true;
            const auto files = sectorFiles();
            std::string all;
            for (const auto& f : files) all += fileText(f);
            for (uint64_t id : m_outposts) {
                const std::string sid = ve::SceneSerializer::idToString(id);
                inScene |= scene.find(sid) != std::string::npos;
                inSectors &= all.find(sid) != std::string::npos;
            }
            log("big world: saved " + std::string(saved ? "yes" : "NO") + "; " + std::to_string(files.size()) +
                " sector files, the outposts in them and not in the scene file " + (files.size() == 3 && inSectors && !inScene ? "yes" : "NO"));
        }
        at({300.0f, 40.0f, -960.0f}); // the south outpost
        next();
        break;
    case 2:
        if (since < 40) break;
        if (ve::GameObject* o = s.findById(m_outposts[2])) {
            o->transform().setPosition(o->transform().position() + glm::vec3(0.0f, 0.0f, 5.0f)); // (an edit)
            at({0.0f, 60.0f, 0.0f});
            next();
        } else {
            return finish("the south outpost didn't load near the camera");
        }
        break;
    case 3:
        if (since < 40) break;
        {
            std::vector<std::string> before;
            for (const auto& f : sectorFiles()) before.push_back(fileText(f));
            const int written = w->writeSectorFiles();
            const auto files = sectorFiles();
            int changed = 0;
            for (size_t i = 0; i < files.size() && i < before.size(); ++i) changed += fileText(files[i]) != before[i] ? 1 : 0;
            log("big world: after moving the south outpost (now streamed out) " + std::to_string(written) + " file written, " +
                std::to_string(changed) + " changed " + (written == 1 && changed == 1 && w->isUnloaded(m_outposts[2]) ? "yes" : "NO"));
            ed->saveScene(file);
        }
        at({1800.0f, 80.0f, 1800.0f}); // far from every outpost
        ed->openScene(file);
        next();
        break;
    case 4:
        if (since < 60 || !(w = ve::WorldStreamer::find(s))) break;
        {
            int here = 0;
            for (uint64_t id : m_outposts) here += s.findById(id) ? 1 : 0;
            const auto& st = w->stats();
            log("big world: reopened far away: " + std::to_string(st.sectorsRead) + " of " + std::to_string(st.sectorFiles) +
                " sector files read, " + std::to_string(here) + " outposts in the scene " + (st.sectorFiles == 3 && st.sectorsRead == 0 && here == 0 ? "yes" : "NO"));
        }
        at({300.0f, 40.0f, -960.0f});
        next();
        break;
    case 5:
        if (since < 60) break;
        {
            ve::GameObject* o = s.findById(m_outposts[2]);
            const float z = o ? o->transform().position().z : 0.0f;
            log("big world: back at the south outpost: loaded " + std::string(o ? "yes" : "NO") + ", the edit kept (z " + std::to_string(z) + ") " +
                (o && std::abs(z - -995.0f) < 0.01f ? "yes" : "NO") + "; read " + std::to_string(w->stats().sectorsRead) + " sector file(s)");
        }
        finish("");
        break;
    default: break;
    }
}

} // namespace savanna
