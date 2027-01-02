#pragma once

// =============================================================================
// RendererSettings - the renderer's options as plain data (EngineConfig holds
// one, the F1 overlay edits them live). Kept apart from Renderer.hpp so code
// that only configures the renderer (e.g. the Engine header) needs no GPU types.
// =============================================================================

#include <glm/glm.hpp>

#include <cstdint>
#include <string>

namespace ve {

/// How the scene gets from its render resolution to the output (window /
/// photo) resolution (RendererSettings::upscaler).
enum class Upscaler : uint8_t {
    None,     ///< The scene renders at the output size (temporalAA decides about TAA).
    Temporal, ///< Renders at renderScale; temporal AA upscales (always on in this mode).
    Dlss,     ///< NVIDIA DLSS Super Resolution at upscaleQuality (falls back to Temporal where it's unavailable).
    Fsr,      ///< AMD FSR 3.1+ upscaling at upscaleQuality (any GPU; falls back to Temporal without its runtime).
    Xess,     ///< Intel XeSS 2 Super Resolution at upscaleQuality (any GPU; falls back to Temporal without its runtime).
    Auto,     ///< The best of the above that runs on this computer, at upscaleQuality: DLSS on an NVIDIA RTX GPU, else FSR or XeSS (its maker's first), else Temporal.
};

/// Quality modes of the vendor upscalers (DLSS, FSR, XeSS): how much smaller
/// than the output the scene is rendered. Each vendor may round its own way.
enum class UpscaleQuality : uint8_t {
    Native,           ///< 1x: anti-aliasing only, no upscaling (DLAA, FSR Native AA, XeSS AA).
    Quality,          ///< about 0.67x per axis.
    Balanced,         ///< about 0.58x per axis.
    Performance,      ///< 0.5x per axis.
    UltraPerformance, ///< about 0.33x per axis.
};
/// How much effects may cost (RendererSettings::effectsQuality).
enum class EffectsQuality : uint8_t {
    Low,    ///< About 1.5 ms of GPU time a frame at most. Smoke comes from recordings only.
    Medium, ///< 2.5 ms.
    High,   ///< 4 ms.
    Ultra,  ///< 8 ms, and smoke is looked through in finer steps.
};
/// How far the CPU may run ahead of the GPU (RendererSettings::lowLatency).
enum class LowLatency : uint8_t {
    Off,   ///< Frames queue up: the highest frame rate, the most input delay.
    On,    ///< Each frame starts (reads the input) just in time for the GPU: NVIDIA Reflex where the driver has it, elsewhere the engine waits for the GPU to finish the frame before.
    Boost, ///< On, and Reflex keeps the GPU's clocks up when the CPU is what limits the frame rate (more power).
};

/// The old name of UpscaleQuality (DLSS was the only vendor upscaler).
using DlssQuality = UpscaleQuality;

/// The water ripple and foam simulation (docs/11-rivers.md section 9; the
/// effects module's WaterSimPass runs it, rivers and lakes show it). Nested
/// square windows ("cascades") around the camera, each twice the size of the
/// one inside it at the same texel count. Changeable at runtime: a change
/// re-creates the textures, which start flat.
struct WaterSimSettings {
    bool enabled = true;     ///< Off: no simulation (disturbers are still tracked: events, buoyancy).
    int cascades = 3;        ///< Nested windows (1..4).
    int resolution = 512;    ///< Texels across each window (64..1024): 512 over 32 m = 6 cm texels.
    float innerSize = 32.0f; ///< Size of the finest window (m, 4..512); each next one is twice the size.
    /// How far the windows sit ahead of the camera along its view (fraction
    /// of each window's size, 0..0.45): more detail where the player looks.
    float lookAhead = 0.25f;
    bool foam = true;        ///< Foam that disturbers leave and the flow carries (off: ripples only).
    int maxDisturbers = 64;  ///< Disturbers fed per frame, nearest the camera first (0..256).
    bool operator==(const WaterSimSettings&) const = default; ///< Field-wise equality.
};

/// Reflection probes (ve::ReflectionProbe, ReflectionProbes.hpp): cube maps
/// of the scene around the nearest probes, lit again as the day goes on.
/// Changeable at runtime.
struct ReflectionProbeSettings {
    bool enabled = true;  ///< Off: nothing is captured or reflected from probes (surfaces reflect the sky and AmbientProbes only).
    /// Texels across a cube face: 32, 64 or 128. What a mirror or a chrome
    /// fitting shows gets sharper with it; rougher surfaces look the same.
    /// Four times the memory and relight cost per step (about 13 MB at 64).
    /// Changing it loads or captures every probe again.
    int resolution = 64;
    /// Probes light the rooms they stand in (ReflectionProbe::diffuse): the
    /// fill light in their boxes is what the walls, sun patches and lamps
    /// shed. Off: they are for reflections only, and rooms have the sky's
    /// ambient light or an AmbientProbe's.
    bool diffuse = true;
    int maxActive = 16;   ///< Probes kept captured and lit: the nearest to the camera (1..kMaxReflectionProbes).
    /// Cube faces lit again each frame, going round the kept probes (0..6):
    /// how fast their cubes follow the sun and the weather. 0 = each cube is
    /// lit once, when it is captured.
    int relightFaces = 1;
    /// A probe that follows the camera: outside every ReflectionProbe box,
    /// surfaces near the camera reflect what is around it (the tree line, a
    /// wall, the hillside) instead of sky alone, and water its far shore. It
    /// costs one small view of the scene per frame while the camera moves.
    bool cameraProbe = true;
    float cameraProbeRange = 40.0f;   ///< Metres from the camera over which surfaces reflect it (it fades out over the last half; water uses it at any distance).
    float cameraProbeStep = 2.0f;     ///< It is captured again once the camera has moved this far (m).
    /// Nothing nearer the camera than this is in it (m): the player's own
    /// vehicle cabin or held things would otherwise fill the cube. Raise it
    /// for a first-person view from inside something larger.
    float cameraProbeNear = 1.0f;
    float cameraProbeInterval = 1.0f; ///< ...and at least this often (s), so it follows the light and what changed around a camera that stands still.
};

/// Tessellation of the rivers' and lakes' surface near the camera
/// (ve::WaterSurface; docs/11-rivers.md section 14): triangles are split by
/// distance until their edges are about `edgePixels` long on screen, and the
/// new vertices are raised and lowered by the ripple simulation and the
/// wind's waves, so wakes and ripples are real shapes against whatever
/// stands in the water. Needs DeviceFeatures::tessellation; changeable at
/// runtime.
struct WaterTessellationSettings {
    bool enabled = true;        ///< Off: the plain mesh (ripples are shading only).
    float edgePixels = 12.0f;   ///< Target length of a triangle edge on screen (pixels, 4..64): smaller = more triangles.
    float minEdge = 0.08f;      ///< Never split finer than this (m, 0.02..1): about the ripple simulation's texel.
    /// Tessellation and displacement fade out towards this distance from the
    /// camera (m, 8..400; keep it below WaterSurface::nearDistance).
    float distance = 80.0f;
    int maxLevel = 48;          ///< Most pieces one edge of the mesh is split into (1..64).
    bool operator==(const WaterTessellationSettings&) const = default; ///< Field-wise equality.
};

/// The renderer's options (EngineConfig::renderer; renderer().settings() at runtime).
struct RendererSettings {
    bool vsync = true;       ///< Wait for the display's refresh (no tearing).
    /// Render into an offscreen image instead of presenting (window hidden):
    /// automated tests that shouldn't take over the screen. Env: VE_HEADLESS=1.
    bool headless = false;
    /// Build mesh pipelines (a shader's first use per pass) on the job pool:
    /// no frame hitch, but an object with a new shader isn't drawn for the few
    /// frames its pipeline takes (Renderer::compileEvents() to show that).
    /// Pipelines start compiling when a shader is created, so loading screens
    /// cover most of them. Env: VE_ASYNC_PIPELINES=0 builds them in the frame.
    bool asyncPipelines = true;
    // --- Directional (sun/moon) shadows: cascaded shadow maps ---
    uint32_t maxShadowedDirectionalLights = 2; ///< 0..kMaxDirectionalLights
    uint32_t cascadeCount = 4;                 ///< 1..kMaxCascades
    uint32_t directionalShadowResolution = 2048; ///< Pixels per cascade side.
    float cascadeSplitLambda = 0.8f; ///< 0 = uniform splits, 1 = logarithmic
    float maxShadowDistance = 200.0f; ///< Shadows end this far from the camera (m): the cascades cover it.
    // --- Sky visibility: ambient light blocked by what is overhead ---
    /// Render a depth map looking straight down around the camera (one more
    /// layer of the directional shadow maps, same resolution) and dim the sky's
    /// ambient light and reflection where something is overhead: under a
    /// roof without walls, a vehicle, an overhang, a tree. No ray tracing
    /// involved; rooms still want an AmbientProbe (their own light level).
    bool skyVisibility = true;
    float skyVisibilityRange = 64.0f;    ///< Half the side of the square it covers around the camera (m); beyond it nothing is dimmed.
    float skyVisibilityStrength = 0.8f;  ///< 0..1: how much of the sky's light a fully covered spot loses (0 = off).
    float skyVisibilityRadius = 3.0f;    ///< How far to the sides a point looks for cover (m): larger = softer, wider falloff at edges.
    /// Tallest instanced geometry (trees) above the highest regular mesh: bounds
    /// how far towards the sun directional shadow casters are gathered.
    float shadowInstanceHeight = 40.0f;
    /// Directional shadows: casters are gathered at most this far towards the
    /// sun beyond each cascade (distant mountains at sunset within it still
    /// shadow the scene). Larger = longer sunset shadows, more overdraw.
    float shadowCasterReach = 600.0f;
    /// > 0: directional shadows are rendered from the light direction snapped
    /// to steps of this many degrees, so a moving sun doesn't make shadow edges
    /// crawl every frame; they jump in visible steps instead. 0 = continuous
    /// (TAA hides most of the crawl).
    float shadowDirectionStep = 0.0f;
    // --- Point light shadows: cube maps ---
    uint32_t maxShadowedPointLights = 4;  ///< Point / spot lights with cube shadows at once (the closest).
    uint32_t pointShadowResolution = 512; ///< Pixels per cube face side.
    /// Re-render a point light's cube face only when something it depends on
    /// changed (light position/range, or any caster in range moved, appeared or
    /// changed material). Static lights over a static camp then cost nothing;
    /// intensity flicker doesn't affect the depth cubes.
    bool cachePointShadows = true;
    // --- Bias (tweak in the F1 overlay) ---
    float shadowNormalBias = 1.5f;   ///< in shadow texels
    float shadowDepthBiasConstant = 1.0f; ///< Constant depth bias when rendering shadow maps.
    float shadowDepthBiasSlope = 2.0f;    ///< Slope-scaled depth bias when rendering shadow maps.
    float shadowPcfRadius = 1.0f;    ///< in texels
    /// The far shadow cascades (the third and on) are drawn every this many
    /// frames, in turn, and kept in between; the sky visibility map every
    /// twice as many. Drawn at once when what is kept no longer covers the
    /// view (fast turns, teleports). 1 = everything every frame.
    uint32_t shadowFarInterval = 2;
    /// The near shadow cascades (those drawn every frame, but never the last
    /// one) hold only the shadows that can fall into the view (and a few metres
    /// around it), not all around the camera: most of such a map lies outside,
    /// and a forest's crowns fill it many times over. Without ray tracing only
    /// (rays hit surfaces anywhere). Off for shaders that look the sun's shadow
    /// up far outside the view. Env: VE_SHADOW_VIEW_ONLY=0: off.
    bool shadowViewOnly = true;
    bool debugCascades = false;      ///< Tints the scene by shadow cascade (debugging).
    /// Debug: draw every opaque mesh's triangle edges over the textured scene
    /// (needs the fillModeNonSolid GPU feature). Lines are coloured by what
    /// drew them: instance LOD 0 green, 1 yellow, 2 orange, 3 red, impostors
    /// magenta, other meshes white. Grass is not included. Env: VE_WIREFRAME=1.
    bool wireframe = false;
    // --- GPU instancing (InstanceGroup) ---
    float shadowMinCasterTexels = 2.0f;           ///< instances smaller than this (in cascade texels) cast no shadow there
    // --- Instance LOD ---
    float lodBias = 1.0f;          ///< > 1 = higher detail further away (quality slider)
    uint32_t shadowLodBias = 1;    ///< shadows use this many LODs coarser than the camera
    bool lodCrossfade = true;      ///< dithered transitions instead of popping
    float lodFadeBand = 0.15f;     ///< transition width, fraction of the LOD threshold
    /// Point lights are binned into screen/depth clusters so each pixel only
    /// evaluates the lights that reach it (off = every pixel loops over all).
    bool clusteredLights = true;
    /// Decals (DecalProjector, Renderer::decals()): off = none are drawn.
    bool decals = true;
    /// Translucency (StandardMaterial::setTranslucency, e.g. backlit leaves):
    /// off = every material is lit as if it had none (a quality / speed option, in
    /// VideoSettings as "Light through leaves"). Env: VE_TRANSLUCENCY=0: off.
    bool translucency = true;
    /// Instances (trees, rocks...) hidden behind what was drawn last frame are
    /// skipped (Hi-Z occlusion culling of the camera view; HiZPass). Something
    /// that comes into view from behind cover can appear a frame late.
    bool occlusionCulling = true;
    /// Draw the depth of opaque meshes first, then shade only what is visible:
    /// worth it wherever shading costs more than geometry (grass tufts, tree
    /// crowns, furnished buildings), because a shader that can discard loses
    /// the GPU's early depth test otherwise. The picture is the same either
    /// way; every such mesh's vertices are processed twice. For shaders with
    /// ShaderDesc::depthFragment (the standard ones). Env: VE_DEPTH_PREPASS=0: off.
    bool depthPrepass = true;
    /// Light transparent surfaces that ask for it (ShaderDesc::surfaceFragment:
    /// rivers and lakes) once per pixel instead of once per triangle that
    /// touches the pixel. The picture is the same either way. Takes 16 bytes a
    /// pixel of GPU memory once such a surface has been in view.
    /// Env: VE_SURFACE_PASS=0: off.
    bool surfacePass = true;
    /// Static MeshRenderers (MeshRenderer::isStatic) go into GPU instance groups
    /// once (StaticBatcher) instead of being gathered, culled and drawn one by
    /// one every frame. Off = every MeshRenderer takes the per-frame path
    /// (A/B comparisons; F1 > Instance culling).
    bool staticBatching = true;
    /// Record heavy passes (shadow views) on worker threads into secondary
    /// command buffers when there's enough to draw (env VE_PARALLEL_RECORDING=0: off).
    bool parallelRecording = true;
    // --- Texture filtering ---
    /// On a software rasteriser (DeviceFeatures::softwareRasterizer), filter
    /// lookups with explicit gradients (veSampleGrad: terrain layers, painted
    /// materials, decals, impostors) anisotropically in the shader, up to 8
    /// taps along the longer gradient. Lavapipe ignores the sampler's
    /// anisotropy for those lookups, which blurs ground and walls seen at a
    /// low angle by up to three mip levels; with this a headless capture shows
    /// the sharpness a GPU's sampler gives. No effect (and no cost) on a GPU.
    /// Env: VE_SOFTWARE_ANISOTROPY=0 turns it off.
    bool softwareAnisotropy = true;
    // --- Anti-aliasing ---
    /// Temporal AA: the camera jitters by a sub-pixel offset every frame and
    /// TemporalAAPass blends each frame into a reprojected history. Smooths
    /// edges, foliage cutouts and dithering; moving objects can smear slightly.
    bool temporalAA = false;
    // --- Upscaling (docs/01-architecture.md, "Upscaling") ---
    /// Render the scene smaller than the output and upscale it before post-
    /// processing (bloom, DOF, grading and the UI run at the output size).
    /// Env: VE_UPSCALER=none|temporal|dlss|fsr|xess|auto.
    Upscaler upscaler = Upscaler::None;
    /// Upscaler::Temporal: the scene's size per axis as a fraction of the
    /// output, 0.33..1 (1 = TAA at native resolution). Env: VE_RENDER_SCALE.
    float renderScale = 0.75f;
    /// Upscaler::Dlss / Fsr / Xess: the quality mode (sets the render size).
    /// Also the render scale of the Temporal fallback when the vendor
    /// upscaler is unavailable. Env: VE_UPSCALE_QUALITY=native|quality|
    /// balanced|performance|ultra (VE_DLSS_QUALITY: the old name, dlaa = native).
    UpscaleQuality upscaleQuality = UpscaleQuality::Quality;
    /// Upscaler::Fsr: strength of FSR's own sharpening (RCAS), 0 = off .. 1 = most.
    float upscaleSharpness = 0.0f;
    /// Upscaler::Dlss: the DLSS model preset (NGX render preset hint), 0 =
    /// NVIDIA's default for the quality mode; 10..13 = presets J, K, L, M.
    uint32_t dlssPreset = 0;
    /// Upscaler::Dlss / Fsr: how much sharper textures are sampled than the
    /// output size asks for, in mip levels (-1.5..0). These upscalers gather
    /// detail over several frames and their makers ask for -1; nearer 0 calms
    /// textures that flicker. Env VE_UPSCALE_TEXTURE_BIAS.
    float upscaleTextureBias = -1.0f;
    /// Upscaler::Dlss with hardware ray tracing: DLSS Ray Reconstruction
    /// denoises the ray-traced effects (reflections, GI, soft shadows) as it
    /// upscales, instead of their own temporal accumulation. Needs an RTX GPU
    /// and driver with it (Dlss::supportsRayReconstruction()); otherwise
    /// DLSS Super Resolution runs as usual. Env VE_DLSS_RR=1.
    bool dlssRayReconstruction = false;
    /// Ray Reconstruction's model preset (NGX hint), 0 = NVIDIA's default; 4..6 = presets D, E, F.
    uint32_t dlssRayReconstructionPreset = 0;
    /// Frames DLSS Frame Generation makes up between every two rendered ones:
    /// 0 = off, 1 = twice the frames shown, up to Dlss::maxGeneratedFrames()
    /// (more than one needs a GeForce RTX 50; higher values are cut to what the GPU can).
    /// Needs an RTX 40 or newer; ignored elsewhere. Motion looks smoother but
    /// input isn't answered sooner, so it runs with lowLatency On at least, and
    /// wants 50 rendered frames a second or more. Works with any upscaler, or none.
    /// Not while loading or in photos. Env VE_FRAME_GENERATION=0..5.
    uint32_t frameGeneration = 0;
    /// Smoke, fire and particles of effects: how fine they are and how much GPU time they
    /// may take. When there is more going on than that, the smallest give way first
    /// (vfx::EffectBudgetPass). Env VE_EFFECTS_QUALITY=0..3.
    EffectsQuality effectsQuality = EffectsQuality::High;
    /// Keeps the delay from input to picture short. Env VE_LOW_LATENCY=0|1|2.
    LowLatency lowLatency = LowLatency::Off;
    // --- High dynamic range (HDR displays) ---
    /// Shows the picture in HDR when the display does: lamps, fire, the sun and
    /// their reflections go past white, up to the display's peak, instead of
    /// being pressed together below it. The rest stays as bright as in SDR.
    /// Takes effect at the next frame. Where it can't (the display isn't in HDR
    /// mode, the editor's view) the picture is the SDR one: see
    /// Renderer::hdrActive() and hdrStatus(). Photos and captures are always
    /// SDR pictures. Env VE_HDR=0|1.
    bool hdrOutput = false;
    /// The brightest the display gets, in cd/m² (200..10000); 0 = what the
    /// system says of it, or 1000 where it doesn't. Env VE_HDR_PEAK.
    float hdrPeak = 0.0f;
    /// HDR: how bright the scene's white is, in cd/m² (80..500): what an SDR
    /// display shows at its brightest. Raises or lowers the whole scene.
    float hdrSceneWhite = 200.0f;
    /// HDR: how bright the interface's white is, in cd/m² (80..500).
    float hdrInterfaceWhite = 200.0f;
    /// NGX project id the application registers DLSS under (a GUID-like
    /// string; NVIDIA hands out one per shipping title). Empty = the engine's.
    std::string dlssProjectId;
    uint32_t maxInstances = 262144;               ///< total across all groups (64 B each)
    uint32_t maxVisibleInstancesPerView = 1u << 20; ///< sum over batches of group capacity (4 B each, per cull view)
    // --- GPU skinning (SkinnedMeshRenderer) ---
    uint32_t maxSkinnedVertices = 262144; ///< rest + output vertices of all skinned meshes (64 B each, twice)
    uint32_t maxSkinJoints = 8192;        ///< joint matrices per frame (64 B each, per frame in flight)
    // --- Hardware ray tracing (RayTracingSystem; needs DeviceFeatures::rayTracing) ---
    /// Keep the scene's acceleration structures up to date every frame so
    /// shaders can trace rays against it (ray-traced shadows here; RT
    /// reflections and GI in the effects module). Ignored on GPUs without
    /// ray tracing (everything falls back to the rasterised techniques).
    /// False when the Renderer starts (or env VE_RAY_TRACING=0): ray tracing
    /// isn't even enabled on the device, so it can't be switched on later.
    /// VE_RAY_TRACING=1 turns it on regardless of this.
    bool rayTracing = true;
    /// Directional (sun / moon) shadows traced against the scene instead of
    /// read from the cascades: exact at any distance, no acne or peter-panning,
    /// soft with distance (sunAngularDiameter). The cascades then only hold
    /// what isn't in the acceleration structure (grass, ShadowCasters).
    bool rayTracedShadows = true;
    /// Apparent size of the sun in degrees (0.53 = the real one): ray-traced
    /// shadows get penumbrae that grow with distance from the caster. Jittered
    /// per frame, so wider values need temporal AA to look smooth; 0 = hard.
    float sunAngularDiameter = 0.53f;
    /// Instances (InstanceGroup) further than this from the camera (m) are left
    /// out of the acceleration structure; MeshRenderers and terrain always go in.
    float rayTracingDistance = 800.0f;
    /// Instances use this many LODs coarser than the camera sees in the
    /// acceleration structure (secondary rays don't need full detail).
    uint32_t rayTracingLodBias = 1;
    /// Triangles of new meshes built into BLASes per frame at most (spreads the
    /// cost of streaming; loading screens build everything at once).
    uint32_t rayTracingBuildBudget = 2000000;
    /// Rays pass the holes in cutout materials (leaves, fences) without asking
    /// a shader (DeviceFeatures::opacityMicromaps; ignored without). Shadows
    /// and reflections stay the same; bounce light takes the nearest answer at
    /// the edges of leaves. Much faster in vegetation. Meshes that rays first see while
    /// it is off stay without.
    bool rayTracingMicromaps = true;
    // --- Water ---
    WaterSimSettings waterSim; ///< The ripple and foam simulation (see WaterSimSettings).
    WaterTessellationSettings waterTessellation; ///< Tessellation of rivers and lakes near the camera (see WaterTessellationSettings).
    ReflectionProbeSettings reflectionProbes;    ///< Reflection probes (see ReflectionProbeSettings).
};

} // namespace ve
