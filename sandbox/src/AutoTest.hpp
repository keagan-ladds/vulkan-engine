#pragma once

// Scripted smoke test (SAVANNA_AUTOTEST=1): picks up a sunstone, throws rocks,
// streams the world, chops, picks, saves and loads, builds, picks up stones
// (a ProxySet: promotion, demotion, save / load), then walks the UI,
// logging what happened ("[autotest] ..."). Exercises gameplay code paths
// (deferred destroy, one-shot audio, weather transitions...) without input.

#include <ve/core/Event.hpp>
#include <ve/render/RendererSettings.hpp>
#include <ve/scene/GameObject.hpp>
#include <ve/scene/ObjectRef.hpp>
#include <ve/world/Foliage.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ve {
class Terrain;
class Shader;
struct ImagePixels;
}

namespace savanna {

class Villager;

// What the autotest saved (checked after the reload).
struct AutoTestSaveExpect {
    int collected = 0, wood = 0, berries = 0, stones = 0;
    glm::vec3 player{0.0f};
    uint64_t tree = 0;
    std::vector<std::pair<std::string, glm::vec3>> pieces; // building test: name, position
    uint64_t pickupGone = 0, pickupKept = 0; // pickups test: the entry picked up, the one marked
    int pickupStones = 0;
    size_t pickupEntries = 0;
};

/// A named part of the autotest (SAVANNA_AUTOTEST=<name>): the steps it runs, from a fresh start of the level,
/// before the run stops with its summary. Suites that read no pixels run without rendering (VE_NULL_GPU) at a
/// fixed frame time (VE_FIXED_DT), so they take seconds to minutes instead of hours.
struct AutoTestSuite {
    const char* name;         ///< what SAVANNA_AUTOTEST names it by, e.g. "physics"
    int start;                ///< the step it starts at
    int ranges[4][2];         ///< the steps it owns: inclusive [first, last] pairs, unused ones {-1, -1}; it ends when the run leaves them
    bool gpu;                 ///< needs real rendering (pictures, GPU timings): false runs it without a GPU at a fixed frame time
    const char* what;         ///< one line on what it covers, for tools/test.py --list
    /// True if `step` is one of this suite's steps.
    bool owns(int step) const;
};

class AutoTest : public ve::GameObject {
public:
    /// The named suites, in the order a full run (SAVANNA_AUTOTEST=1) goes through them.
    static const std::vector<AutoTestSuite>& suites();
    /// Reads SAVANNA_AUTOTEST before the engine starts: a suite name selects that suite (and, for one that needs no
    /// GPU, sets VE_NULL_GPU=1 and VE_FIXED_DT=1/30 unless they are set already); a number starts the full run at
    /// that step. Returns false if SAVANNA_AUTOTEST names no suite and is no number (it then lists the suites).
    static bool configure();
    /// Prints one autotest line ("[autotest] <line>") and counts its checks: each word "yes" passes and each "NO"
    /// (or "NONE") fails, unless the line is a known failure (kept apart in the summary). Every autotest log line
    /// goes through here.
    static void report(const std::string& line);
    /// Reports a single check as "<name>: yes" or "<name>: NO", with `detail` (measured values) after it.
    static void check(const std::string& name, bool ok, const std::string& detail = {});
    /// Prints the summary ("[autotest] summary: N checks, F failed, K known failures, <suite>") and returns the
    /// process exit code: 0 if nothing failed and the run reached its end, 1 otherwise.
    static int finish();
    /// Whether the autotest is running (SAVANNA_AUTOTEST is set and was understood).
    static bool active() { return s_active; }

    static void startAt(int step) { if (s_resume == 0) s_resume = step; } // (a reload resumes where it was)
    explicit AutoTest(const ve::Terrain& terrain) : GameObject("AutoTest"), m_terrainRef(&terrain), m_step(s_resume) { s_resume = 0; }
    void fixedUpdate(float dt) override { m_simT += dt; }
    void start() override;
    void update(float dt) override;

    // Engine hooks: load events seen, and a shader created mid-game compiling in the background.
    ve::Subscription m_loadSub, m_compileSub;
    int m_loadSteps = 0, m_loadEnded = 0, m_compileStarted = 0, m_compileFinished = 0;
    bool m_newShaderFinished = false;
    std::shared_ptr<ve::Shader> m_newShader;

    // Loading a save rebuilds the level (and this test object): the new one resumes here.
    static inline int s_resume = 0;
    // The run's tally (static: a save's reload builds a new AutoTest that carries on counting).
    static inline const AutoTestSuite* s_suite = nullptr; // SAVANNA_AUTOTEST=<name>: the suite being run
    static inline bool s_active = false, s_reachedEnd = false;
    static inline int s_checks = 0, s_failed = 0, s_known = 0;
    static inline std::vector<std::string> s_failures; // the failed lines, repeated in the summary
    static inline AutoTestSaveExpect s_expect;
    // Building test helpers.
    void buildStep(int piece, const glm::vec3& aim, float yawDegrees);
    int foliageAt(const glm::vec3& p, float radius) const;
    int m_foliageOnSite = 0, m_foliageDuring = 0;
    glm::vec3 m_exclusionAt{0.0f};
    // Power checks (build step 42).
    int m_power = 0;
    glm::vec3 m_powerSite{0.0f};
    ve::ObjectRef<> m_generator, m_lamp;
    bool m_lampFarBlocked = false, m_lampLitBefore = true, m_barrelPoured = false;
    uint64_t m_roadTerrainVersion = 0; // terrain version before the footpath point moved
    bool m_roadMoved = false;
    ve::ObjectRef<> m_exclusionObject;
    ve::ObjectRef<> m_lodModel; ///< steps 83-86: a kit model placed to check its LOD chain, then one for its ambient probe
    uint32_t m_frames = 0, m_stepFrame = 0; // frames: steps that need the preview to settle
    glm::vec4 m_groundLight{0.0f};  ///< step 86: Environment::ambientGround (rgb) and groundSunFraction (w) before the bounce is changed
    float m_groundBounce = -1.0f;   ///< step 86: the AtmospherePass::groundBounce to put back (below 0: not changed yet)
    int m_frameCheck = 0;           ///< step 86: which picture check is running (0 contact shadows, 1 software anisotropy, 2 micro shadows, 3 bounce by albedo, 4 ground bounce under cover, 5 occlusion and direct light, 6 view LUT, 7 sky light under a roof, 8 glass, 9 vertex occlusion, 10 grass self shade, 11 bounce in front only, 12 ray thickness)
    /// Step 86: what the picture checks found, to put back when they are done. They run in clear, dry weather
    /// under a low sun and from the level's player start, whatever the steps before left behind (a full run
    /// arrives in rain at noon, looking down at the ground).
    struct PictureStage {
        bool set = false;               ///< the checks' conditions are in force
        uint32_t frame = 0;             ///< the frame they were set at (the checks start some frames later)
        int weather = 0;                ///< the vfx::Weather::Type before
        float wetness = 0.0f;           ///< vfx::Weather::wetness() before
        float timeOfDay = 0.0f;         ///< vfx::DayNightCycle::timeOfDay before
        glm::vec3 feet{0.0f};           ///< where the player stood
        float yaw = 0.0f, pitch = 0.0f; ///< where the player looked (degrees)
    } m_stage;
    /// Sets (true) or puts back (false) the picture checks' conditions (m_stage). Leaves the player in fly mode,
    /// as Player::setPose does.
    void pictureStage(bool enter);
    int m_pairStage = 0;            ///< framePair: where it is (0 = not started)
    uint32_t m_pairFrame = 0;       ///< framePair: the frame its current stage began at
    std::vector<float> m_pairSaved; ///< framePair: the values the running check changed, to put back
    float m_pairTimeScale = 1.0f;   ///< framePair: the Time::timeScale to put back (time stands still while it takes its frames)
    /// Two frames of the same view, for a check of what a setting does to the picture (headless runs: only there
    /// does the renderer read frames back). Call it every frame until it returns true: it captures the frame as
    /// it is, calls `change(true)`, captures again, calls `change(false)` and captures a third time, each time
    /// after `settle` frames (temporal AA forgets the frame before). Time stands still meanwhile (Time::timeScale
    /// 0: no wind, no drifting light). `second` is then the changed frame and `first` the mean of the two
    /// unchanged ones; both are empty if the frames could not be written or read. SAVANNA_AUTOTEST_KEEP=<folder>
    /// keeps the three frames there (check<n>_a.png, _b.png: changed, _c.png), to see what a check measured.
    bool framePair(const std::function<void(bool changed)>& change, uint32_t settle, ve::ImagePixels& first, ve::ImagePixels& second);
    /// Step 86: the frame with the sun's contact shadows (vfx::ContactShadowsPass) against the frame without. False while still at it.
    bool contactShadowsCheck(const std::function<void(const std::string&)>& log);
    /// Step 86, on a software rasteriser: the frame with RendererSettings::softwareAnisotropy against the frame without. False while still at it.
    bool softwareAnisotropyCheck(const std::function<void(const std::string&)>& log);
    /// Step 86: the frame with TerrainMaterial::microShadow 1 on every ground layer against the frame as it is. False while still at it.
    bool microShadowCheck(const std::function<void(const std::string&)>& log);
    /// Step 86: a dark and a white cube on a glowing panel in front of the camera, with vfx::ScreenSpaceGIPass's
    /// bounce against without: the bounce must add the same share of light to both (it lights a surface by its
    /// albedo). False while still at it.
    bool bounceAlbedoCheck(const std::function<void(const std::string&)>& log);
    /// Step 86: the light the sunlit ground's bounce (AtmospherePass::groundBounce) adds to cubes in front of the
    /// camera, each from a frame with it against one without. Two cubes with a baked occlusion of 0.5, one in the
    /// open and one under a slab with sunlit ground in front of it: the bounce must reach both alike. Then a cube
    /// without an occlusion map in a closed shed, and one in the open whose ground lies in the shadow of a wall
    /// that the cube itself stands clear of (tried with the sun under 20 degrees up): the bounce must reach
    /// neither (veGroundBounceVisibility). False while still at it.
    bool groundBounceCoverCheck(const std::function<void(const std::string&)>& log);
    /// Step 86: what vfx::ScreenSpaceGIPass's occlusion takes off a wall hemmed in by a niche, once lit by the fill
    /// light alone and once under a lamp as well (the sun light off): frames with the occlusion against frames
    /// without. It counts against fill light only, so the lamp-lit wall loses far less. False while still at it.
    bool occlusionFillOnlyCheck(const std::function<void(const std::string&)>& log);
    /// Step 86: the frame through a view LUT (ColorGradingSettings::viewLut) that has no curve and hands the colour
    /// channels on by one, against the frame without a tone curve: every pixel must show the plain frame's colour
    /// with its channels handed on. False while still at it.
    bool viewLutCheck(const std::function<void(const std::string&)>& log);
    /// Step 86: a wall in front of the camera under a wide roof just above it against the same wall with the roof
    /// away, lit by the sky alone (the sun light and the ground's bounce off): under the roof it must lose most of
    /// the sky's light (veSkyVisibility: a point under cover does not look for sky above its roof). False while
    /// still at it.
    bool skyUnderRoofCheck(const std::function<void(const std::string&)>& log);
    /// Step 86: two black panes in front of the camera that mirror the low sky behind it, lit by the sky alone.
    /// One is opaque and one clear (alpha 0.1); they change places between the two frames, and the clear one is
    /// a plain transparent surface in the first and glass (StandardMaterial::setGlass) in the second. Fading, a
    /// clear pane shows a tenth of what the same pane mirrors when opaque; as glass all of it and its far face's.
    /// Then the glass under a wide roof against the roof away: the mirrored sky passes below the roof's edge, so
    /// the reflection must stay (veSkyVisibility's `mirrored`). False while still at it.
    bool glassReflectionCheck(const std::function<void(const std::string&)>& log);
    /// Step 86: two panels whose vertex colours carry an alpha of 0.25, one in the fill light alone and one under a
    /// lamp as well (the sun light off), and a wall in a niche with an alpha of 1: frames with the materials reading
    /// that alpha as occlusion (StandardMaterial::setVertexOcclusion) against frames without. The fill light must
    /// drop to a quarter and the lamp's stay, and the niche's wall must be brighter, because the screen-space
    /// occlusion leaves such a surface alone. False while still at it.
    bool vertexOcclusionCheck(const std::function<void(const std::string&)>& log);
    /// Step 86: the frame with every grass layer's own shade (GrassLayer::selfShade) at 1.5 against the frame with
    /// it at 0, under the picture checks' low sun. Grass beyond its shadows (a band past the camp: a few pixels in
    /// a thousand) must be darker and next to nothing brighter, and the ground at the camera's feet, inside the
    /// grass's real shadows, must stay as it is. False while still at it.
    bool grassSelfShadeCheck(const std::function<void(const std::string&)>& log);
    /// Step 86: an upright board a forearm above a floor in front of the camera, its face to the camera glowing
    /// and its back black, with vfx::ScreenSpaceGIPass's bounce against without. The floor in front of the glowing
    /// face must gain light, and the floor behind the board, seen under it, next to none of it: a surface lights
    /// only what lies in front of it, though on the screen the rays from behind pass behind it too. False while
    /// still at it.
    bool bounceFrontCheck(const std::function<void(const std::string&)>& log);
    /// Step 86: a wall behind a row of upright bars (a railing 1.4 m in front of it), lit by the fill light alone
    /// (the sun light off): the frame as it is against one with vfx::ScreenSpaceGIPass::thickness as long as the
    /// rays, so that a ray stops behind whatever it passes behind. Seen between the bars, the wall must be
    /// clearly brighter as it is: thin things in front of it do not take its fill light. False while still at it.
    bool rayThicknessCheck(const std::function<void(const std::string&)>& log);
    std::vector<ve::ObjectRef<>> m_bounceRig; ///< the rig checks of step 86 (bounce by albedo and after): the objects of the one under way, removed when it is done
    std::shared_ptr<void> m_bounceSaved;      ///< the rig checks of step 86: the settings the one under way changed, to put back
    glm::vec3 m_site{0.0f};
    std::vector<ve::ObjectRef<>> m_built;
    bool m_buildShot = false;
    void uiSteps(const std::function<void(const std::string&)>& log);
    void physicsSteps(const std::function<void(const std::string&)>& log);
    void menuSteps(const std::function<void(const std::string&)>& log);
    void pickupSteps(const std::function<void(const std::string&)>& log);
    // Stands the player next to a point on the ground, looking at it.
    void faceGround(const glm::vec3& target, float distance);
    bool m_pickupLogged = false;
    ve::ObjectRef<> m_physGhost, m_physSolid, m_physPlatform, m_physProbe;
    bool m_physOnStone = false;
    ve::ObjectRef<Villager> m_animVillager;
    std::vector<ve::ObjectRef<>> m_jointObjects;
    ve::ObjectRef<> m_ropeEnd;
    glm::vec3 m_ropeTop{0.0f};
    float m_weldBroke = 0.0f;
    bool m_jointsLogged = false;
    // The drivable jeep (steps 90-91): the prefab, where it started, its heading then, the drive's phase.
    ve::ObjectRef<> m_jeep;
    glm::vec3 m_jeepStart{0.0f};
    float m_jeepHeading = 0.0f, m_brakeFrom = 0.0f;
    float m_simT = 0.0f; // physics time (fixed steps) since the drive's phase began: slow frames step less than they last
    int m_drivePhase = 0;
    glm::vec3 m_lookAt{0.0f}, m_pointAt{0.0f};
    // Factions and perception (step 92, AutoTestAi.cpp): the objects it spawned (ids), its phase, when the
    // watched raider left view and where it was then.
    void aiStep();
    std::vector<uint64_t> m_aiObjects;
    int m_aiPhase = 0;
    float m_aiMark = 0.0f;
    glm::vec3 m_aiLastSeen{0.0f};
    // NPCs (step 93): where the player was, the noise and how close the NPC came, flags along the way.
    void npcStep();
    glm::vec3 m_aiPlayerWas{0.0f}, m_aiNoise{0.0f}, m_aiSearchFrom{0.0f};
    float m_aiClosest = 0.0f;
    bool m_aiEngaged = false, m_aiSearching = false, m_aiPlayerShot = false;
    int m_aiShotsBefore = 0;
    // Squads (step 94): when the leader spotted the raider, shots per member, the most tokens held, the search's spread.
    void squadStep();
    float m_aiSpotted = -1.0f, m_aiSpread = 0.0f;
    int m_aiShots[3] = {0, 0, 0};
    int m_aiMaxTokens = 0;
    // NPCs and vehicles (step 95): someone got in, the convoy split up, where the jeep started.
    void vehicleNpcStep();
    bool m_aiMounted = false, m_aiApart = false;
    glm::vec3 m_aiJeepFrom{0.0f};
    // Sites (step 96): how far the far reserve (or the gang leader) was, Alert seen, the post's reports before.
    void siteStep();
    glm::vec3 m_aiCoverAt{0.0f};  ///< ai: the centre of the low wall (npcStep)
    bool m_aiNavAsked = false;    ///< ai: the navmesh was asked to take in the wall (npcStep)
    glm::vec3 m_aiFacing{0.0f};   ///< ai: the way the militiaman faced when the wall went up (npcStep)
    glm::vec3 m_aiRoadFrom{0.0f}, m_aiRoadTo{0.0f}, m_aiAcross{0.0f}; ///< ai: the road trip's start, end, and a point away from the road (vehicleNpcStep)
    uint64_t m_aiHitchhiker = 0; ///< ai: the NPC of no squad beside the convoy's jeep (vehicleNpcStep)
    // Off-screen squads (step 97, AutoTestAi.cpp).
    void offscreenStep();
    // Squad tactics (step 98, AutoTestAi.cpp).
    void tacticsStep();
    /// ai step 99: the road network, turning round in three points, sites changing hands, waypoint actions.
    void roadsStep();
    glm::vec3 m_aiTokenFrom{0.0f};   ///< ai: where the far patrol's token started (offscreenStep)
    float m_aiDistances[3] = {};     ///< ai: members' distances to a target when it ducked out of sight (tacticsStep)
    float m_aiDirectorWas[8] = {};   ///< ai: the Director's sleep, wake and meet ranges, walk and drive speeds, quiet time, unload and load ranges, to restore (offscreenStep)
    std::string m_aiSeenRoad;        ///< ai: the road a riding token's path followed (offscreenStep)
    float m_aiOffRoad = 0.0f;        ///< ai: the furthest a riding token got from the road's centre line (offscreenStep)
    float m_aiFarFrom = 0.0f;
    bool m_aiSawAlert = false;
    int m_aiReports = 0;
    int m_animSteps = 0;

private:
    glm::vec3 groundAt(glm::vec2 p) const;
    /// Step 46: the PlayerStart marker decides where the player stands after the editor. Call it every frame
    /// until it returns true; the marker and the player are then back where they were.
    bool playerStartCheck();
    int m_startStage = 0;         ///< playerStartCheck: where it is
    uint32_t m_startFrame = 0;    ///< playerStartCheck: the frame its stage began at
    glm::vec3 m_startMarker{0.0f}, m_startPlayer{0.0f}; ///< playerStartCheck: positions to put back
    void shot(const char* name);
    std::set<std::string> m_shotTaken;
    // The level's terrain (if something deleted it, the test fails loudly).
    ve::ObjectRef<const ve::Terrain> m_terrainRef;
    const ve::Terrain& terrain() const;
    ve::FoliageInstanceId m_tree, m_bush; // interactive foliage checks
    ve::RendererSettings m_savedRenderer; // restored after the upscaling check
    std::vector<glm::vec3> m_crateStart;
    bool m_throwPending = false;
    uint64_t m_briefDecal = 0; // a spawned decal with a 0.3 s lifetime
    bool m_inTrigger = false;
    glm::vec3 m_triggerCenter{0.0f}, m_triggerFeet{0.0f};
    ve::ObjectRef<> m_destroyProbe; // (it destroys itself into something else)
    glm::vec3 m_padStart{0.0f};
    float m_followStart = 0.0f;
    ve::ObjectRef<Villager> m_follower;
    float m_t = 0.0f;
    uint32_t m_roomBeforeRebuild = 0;              // instance buffer room before a forced foliage rebuild
    const ve::FoliageSystem* m_systemBeforeRebuild = nullptr; // ...and the system it replaces
    std::shared_ptr<ve::InstanceGroup> m_emptyGroup; // a group of capacity 0, drawn for a step
    int m_step;
};

} // namespace savanna
