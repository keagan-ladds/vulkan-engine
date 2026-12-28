#pragma once
// Scripted editor exercise (SAVANNA_EDITORTEST=1): picking, create/duplicate/
// delete, undo/redo, save, Play/Stop and reload - without mouse input.
#include <ve/scene/GameObject.hpp>
#include <ve/scene/ObjectRef.hpp>
#include <ve/scene/Spline.hpp>

#include <vector>

namespace savanna {

class EditorTest : public ve::GameObject {
public:
    EditorTest() : GameObject("EditorTest") { runInEditor = true; hideInHierarchy = true; }
    void update(float dt) override;

private:
    int m_frame = 0;
    size_t m_persistentAtPlay = 0;
    uint64_t m_terrainVersion = 0;
    const void* m_foliageSystem = nullptr; // W4: vegetation must regenerate after a terrain edit
    std::string m_grassPass; // pass name (a new pass may reuse the old one's address)
    size_t m_bouldersNew = 0;
    int m_stampWait = 0; // frames spent waiting for the terrain to take the moved stamp
    int m_reopenWait = 0; // frames spent waiting for the scene reopened in Edit mode to finish loading
    float m_heightBefore = 0.0f; // terrain brush checks
    size_t m_editedTiles = 0;
    ve::ObjectRef<> m_markers; // model marker nodes check
    // Cooked foliage check (frames 690+): the level's Foliage, its system before the rebuild, the test exclusion.
    ve::ObjectRef<> m_cookFoliage, m_cookClearing;
    uint64_t m_cookOldSystem = 0;
    int m_cookStage = 0, m_cookFrame = 0;
    // Big worlds in the editor (SAVANNA_EDITORTEST=bigworld, phase 8).
    void bigWorld();
    void playerStart(); // SAVANNA_EDITORTEST=start
    int m_startFrame = 0; // ... the frame its scene was in at
    /// The river editing checks (true: not done, call again next frame).
    bool waterChecks();
    int m_waterStage = 0, m_waterFrame = 0;
    const void* m_waterData = nullptr;
    uint64_t m_waterVersion = 0;               // the terrain's version before the lock edits        // the terrain snapshot before the lock edits
    std::vector<ve::SplinePoint> m_waterPoints; // the stream's points, put back after
    int m_bigStage = 0, m_bigFrame = 0;
    std::vector<uint64_t> m_outposts;
    // Hand edits on the foliage (docs/08-world-streaming.md, phase 7).
    int m_editStage = 0, m_editFrame = 0;
    uint64_t m_editRemoved = 0, m_editAdded = 0, m_editOldSystem = 0;
    glm::vec2 m_editArea{0.0f};
    ve::ObjectRef<> m_editAreaObject;
    int m_navStage = 0, m_navFrame = 0;
    uint32_t m_navCookedBefore = 0, m_navBuiltBefore = 0;
    float m_navPathBefore = 0.0f;
    bool m_doneLogged = false;
};

} // namespace savanna
