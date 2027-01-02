#pragma once

// =============================================================================
// Shader & Material
//
// Shader   = which GLSL programs to run + fixed pipeline state (blending,
//            culling, depth, render queue, shadow casting). Create once,
//            share between many materials. Pipelines are built per pass kind
//            (forward / directional shadow / point shadow), on the job pool
//            from when the shader is created (RendererSettings::asyncPipelines):
//            pipeline() is null until then, and draws using it are skipped.
//
// Material = a Shader + its parameters (16 vec4s + 16 texture indices) that
//            live in the global MaterialBuffer (set 0, binding 2). A shader
//            reads its material with `veMaterial()` (see ve.glsl).
//
// Custom material example:
//     ShaderDesc d;
//     d.name = "water"; d.vertex = "water.vert"; d.fragment = "water.frag";
//     d.blend = BlendMode::AlphaBlend; d.queue = RenderQueue::Transparent;
//     auto shader = renderer.createShader(d);
//     auto mat = renderer.createMaterial(shader);
//     mat->setVector(0, {0.1, 0.3, 0.35, 0.8});   // whatever water.frag expects in params[0]
// =============================================================================

#include "ve/gfx/Device.hpp"
#include "ve/gfx/Pipeline.hpp"
#include "ve/render/GpuTypes.hpp"

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ve {

class Renderer;
class Texture;
struct PipelineJob;

/// Draw order buckets: lower queues draw first.
enum class RenderQueue : int {
    Background = 1000,
    Opaque = 2000,
    AlphaTest = 2450,
    /// Blended surfaces lying on the ground (roads, wheel tracks): drawn with
    /// the opaque things, after them, so effects that read the opaque scene
    /// (water refraction, ...) see them under the water instead of on top.
    Ground = 2500,
    Transparent = 3000, ///< >= Transparent: drawn by TransparentPass, sorted back to front
    Overlay = 4000,
};

/// The kinds of pass a mesh shader has a pipeline for.
enum class PassKind : uint32_t {
    Forward,           ///< The lit camera view (SceneColor + G-buffer).
    ShadowDirectional, ///< Directional shadow cascades (depth only, or a cutout fragment).
    ShadowPoint,       ///< Point / spot light cube faces (distance as depth).
    /// The wireframe overlay (RendererSettings::wireframe): the shader's own
    /// vertex program with wireframe.frag, drawn as lines over the lit scene.
    Wireframe,
    /// A reflection probe's cube face (ReflectionProbes.hpp): the shader's own
    /// programs drawn from the probe's view, writing what the probe is lit
    /// from later (emitted light + distance, normal + roughness, base colour).
    /// Only for shaders with ShaderDesc::probeCapture.
    Capture,
    /// The depth pre-pass (RendererSettings::depthPrepass): the shader's own
    /// vertex program with ShaderDesc::depthFragment, into SceneDepth and
    /// SceneNormal (the geometric normal, for LightVisibilityPass).
    DepthPrepass,
    /// Forward over the pre-pass's depth: the same programs (the fragment
    /// program's `.lv` variant, which reads LightVisibilityPass), writing no
    /// depth, so hidden surfaces are rejected before they are shaded even though the
    /// fragment program can discard.
    ForwardAfterPrepass,
    /// Transparent surfaces lit once per pixel, first step (TransparentPass):
    /// the shader's own vertex programs with ShaderDesc::surfaceFragment, into
    /// the surface targets.
    Surface,
    /// The second step: ShaderDesc::surfaceShade over the whole screen,
    /// blended into the scene as the forward pass would.
    SurfaceShade,
    Count,
};

/// True for the shadow map passes (ShadowDirectional, ShadowPoint).
constexpr bool isShadowPass(PassKind kind) { return kind == PassKind::ShadowDirectional || kind == PassKind::ShadowPoint; }

/// How geometry drawn with a shader appears to hardware ray tracing (shadow,
/// reflection and GI rays; see render/RayTracing.hpp).
enum class RayTracedSurface : uint32_t {
    /// In the acceleration structure; hit shading reads the material with the
    /// StandardMaterial parameter layout (base colour x albedo texture, alpha
    /// cutoff, emissive). Right for standard.frag and shaders that keep its layout.
    Standard,
    /// In the acceleration structure, opaque, with ShaderDesc::rayTracingAlbedo
    /// as its colour (shaders with a parameter layout of their own).
    Constant,
    /// In the acceleration structure, opaque, coloured from ve::Terrain's
    /// splat layers (its material and vertex layout: terrain.frag). Only for that shader.
    Terrain,
    /// Left out: never hit by rays (impostors, water, swaying grass cards).
    /// Its directional shadows still come from the cascades.
    None,
};

/// What a Shader is made of: its GLSL programs (SPIR-V names) and fixed pipeline state.
struct ShaderDesc {
    std::string name = "unnamed";  ///< Shown in logs and compile events ("water").
    std::string vertex = "standard.vert";   ///< SPIR-V file names without .spv, from the shader folder
    std::string fragment = "standard.frag";  ///< Fragment program (SPIR-V name without .spv).
    /// Tessellation programs (SPIR-V names without .spv; both or neither).
    /// Set: the mesh's triangles are drawn as 3-point patches, which the
    /// control program subdivides (by distance, say) and the evaluation
    /// program places (it writes gl_Position and the fragment program's
    /// inputs; the vertex program's outputs arrive per control point). Used
    /// for the colour and wireframe passes only: shadows are drawn from the
    /// plain mesh. On a device without DeviceFeatures::tessellation the two
    /// are ignored, so the vertex program must also write gl_Position and
    /// the fragment inputs itself (see effects/shaders/river.vert).
    std::string tessControl;
    std::string tessEvaluation;              ///< See tessControl.
    /// Shadow pass programs. The defaults handle any opaque mesh; override the
    /// vertex shader if your vertex shader moves vertices (e.g. wind sway), so
    /// shadows move too. Contract: see engine/shaders/shadow.vert (with the
    /// cutout shadow fragments it also writes veShadowLayerSeed to location 2).
    std::string shadowVertex = "shadow.vert";
    std::string shadowFragment;                             ///< directional shadows: empty = depth only (fastest)
    std::string shadowPointFragment = "shadow_point.frag";  ///< Point-light shadow fragment program (writes distance).
    /// Depth pre-pass fragment program (SPIR-V name without .spv; empty = the
    /// shader takes no part in the pre-pass and is drawn as usual). It must
    /// discard exactly the pixels `fragment` discards, and `vertex` must
    /// declare `invariant gl_Position`. It writes the geometric normal to
    /// location 0, w = 1 (2 for a translucent surface), and `fragment` has a
    /// `.lv` variant (`// @ve-light-visibility`). See engine/shaders/depth_prepass.frag.
    std::string depthFragment;
    /// Transparent shaders whose shading is expensive (water): light each
    /// pixel once, however many small triangles touch it
    /// (RendererSettings::surfacePass). Both or neither. `surfaceFragment`
    /// stores what the shading needs for the parts that cover their pixels
    /// fully, `surfaceShade` lights them from that in one full-screen draw,
    /// and `fragment` draws the rest (everything while the setting is off).
    /// See engine/shaders/include/ve_surface.glsl for what each must do.
    std::string surfaceFragment;
    std::string surfaceShade;                ///< See surfaceFragment.
    BlendMode blend = BlendMode::Opaque;  ///< Colour blending (Opaque, AlphaBlend, Additive...).
    CullMode cull = CullMode::Back;  ///< Which faces are culled (None = double sided).
    bool depthTest = true;  ///< Test against the scene depth.
    bool depthWrite = true;  ///< Write the scene depth (off for most transparent shaders).
    /// Draw the surface a little nearer than it is, so that one which lies
    /// exactly on another covers it instead of flickering (roads, mesh decals:
    /// StandardMaterial::Mode::Ground): 1 is a fraction of a millimetre ten
    /// metres away, growing with the distance and at grazing angles. 0 = off.
    float depthBias = 0.0f;
    bool castShadows = true;  ///< Draw into shadow maps.
    /// Reflection probes capture what this shader draws (PassKind::Capture).
    /// Set it only for an opaque shader whose programs follow the contract:
    /// the vertex program uses veViewProj() for gl_Position, and the fragment
    /// program writes the three forward outputs, with location 0 from
    /// veCaptureColor() when veIsCapture() (see engine/shaders/standard.frag).
    bool probeCapture = false;
    bool wireframe = false;  ///< Draw as lines (debug; needs fillModeNonSolid).
    RenderQueue queue = RenderQueue::Opaque;  ///< When it's drawn (see RenderQueue).
    /// How rays see this geometry (transparent shaders are always left out).
    RayTracedSurface rayTracing = RayTracedSurface::Standard;
    /// RayTracedSurface::Constant: the surface's linear albedo at ray hits.
    glm::vec3 rayTracingAlbedo{0.5f};
};

/// Whether reflection probes capture what a shader draws: it opted in (ShaderDesc::probeCapture) and is opaque.
inline bool capturable(const ShaderDesc& desc)
{
    return desc.probeCapture && desc.blend == BlendMode::Opaque && desc.queue < RenderQueue::Transparent;
}

/// Whether a shader can go through the depth pre-pass: it has a program for it
/// (ShaderDesc::depthFragment) and is an opaque, depth-writing, untessellated surface.
inline bool prepassable(const ShaderDesc& desc)
{
    return !desc.depthFragment.empty() && desc.blend == BlendMode::Opaque && desc.queue < RenderQueue::Transparent && desc.depthTest &&
           desc.depthWrite && !desc.wireframe && desc.tessControl.empty();
}

/// Whether a shader's surfaces can be lit once per pixel (ShaderDesc::surfaceFragment): it has both programs and is a
/// blended surface that leaves the scene's depth alone.
inline bool surfaceShaded(const ShaderDesc& desc)
{
    return !desc.surfaceFragment.empty() && !desc.surfaceShade.empty() && desc.queue >= RenderQueue::Transparent && desc.depthTest &&
           !desc.depthWrite && !desc.wireframe;
}

/// A shader: programs + pipeline state (ShaderDesc), shared by many materials.
/// Create with Renderer::createShader; its pipelines are built per pass kind.
class Shader {
public:
    /// Use Renderer::createShader (which also starts compiling its pipelines).
    Shader(Renderer& renderer, ShaderDesc desc);
    ~Shader();

    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;

    /// The description it was made from.
    const ShaderDesc& desc() const { return m_desc; }
    /// Whether it's drawn in the transparent queue (sorted, after opaque).
    bool transparent() const { return m_desc.queue >= RenderQueue::Transparent; }
    /// Built on first use (or from creation, async) and cached; VK_NULL_HANDLE
    /// while it compiles in the background or if it failed: skip the draw.
    VkPipeline pipeline(PassKind kind);
    /// The pipeline if it's built, without requesting it: safe on worker
    /// threads recording in parallel (the main thread asked for it first).
    VkPipeline readyPipeline(PassKind kind) const { return m_pipelines[static_cast<size_t>(kind)]; }
    /// Starts compiling the pipelines this shader will need (forward, and
    /// shadows if it casts them). Renderer::createShader does it already.
    void prewarm();
    /// Whether any of its pipelines is still compiling.
    bool compiling() const;
    /// Forces pipelines to be rebuilt (e.g. after changing desc or shader hot-reload).
    void invalidate();

private:
    friend class Renderer;
    Renderer* m_renderer;
    ShaderDesc m_desc;
    std::array<VkPipeline, static_cast<size_t>(PassKind::Count)> m_pipelines{};
    std::array<std::shared_ptr<PipelineJob>, static_cast<size_t>(PassKind::Count)> m_jobs{}; ///< compiling
    std::array<bool, static_cast<size_t>(PassKind::Count)> m_failed{}; ///< (not retried until invalidate())
};

/// A Shader plus its parameters (16 vec4s + 16 texture indices) in the
/// global material buffer; shaders read it with veMaterial(). Shared by
/// every renderer that uses it.
class Material {
public:
    /// Use Renderer::createMaterial (or createStandardMaterial).
    Material(Renderer& renderer, std::shared_ptr<Shader> shader);
    virtual ~Material();

    Material(const Material&) = delete;
    Material& operator=(const Material&) = delete;

    /// The shader it draws with.
    Shader& shader() const { return *m_shader; }
    /// The shader, shared.
    const std::shared_ptr<Shader>& shaderPtr() const { return m_shader; }
    /// Switches the shader (the parameters stay; they must mean the same to the new one).
    void setShader(std::shared_ptr<Shader> shader);

    /// Raw parameter access (slots 0..11 = vec4 params, 0..15 = texture indices).
    void setVector(uint32_t slot, const glm::vec4& value);
    /// A vec4 parameter slot's value.
    glm::vec4 vector(uint32_t slot) const;
    /// Keeps the texture alive for as long as the material references it.
    void setTexture(uint32_t slot, std::shared_ptr<Texture> texture);
    /// Sets a texture slot to a bindless index directly (no ownership kept).
    void setTextureIndex(uint32_t slot, uint32_t bindlessIndex);
    /// A texture slot's bindless index (kInvalidIndex = none).
    uint32_t textureIndex(uint32_t slot) const;
    /// The texture set in a slot with setTexture (null otherwise).
    const std::shared_ptr<Texture>& texture(uint32_t slot) const { return m_textures[slot]; }

    /// Index of its data in the global material buffer (what draws push).
    uint32_t gpuIndex() const { return m_index; }

    /// Free-form user tag (e.g. for gameplay: "wood", "stone").
    std::string name;

protected:
    /// Its GPU data, marked for upload (write parameters through this).
    GpuMaterial& data();
    /// Its GPU data (read only).
    const GpuMaterial& data() const;

    Renderer* m_renderer;  ///< The renderer that owns its slot.
    std::shared_ptr<Shader> m_shader;  ///< The shader it draws with.
    uint32_t m_index = kInvalidIndex;  ///< Its slot in the material buffer.
    std::array<std::shared_ptr<Texture>, kMaterialTextureCount> m_textures;  ///< Textures kept alive per slot.
    /// Makes `copy` the same as this material now, and keeps it so: every later
    /// change of this one's shader, parameters and textures reaches it too.
    /// @param ownParams bit s = parameter slot s stays the copy's own
    void addFollower(const std::shared_ptr<Material>& copy, uint32_t ownParams);
    /// The live materials that follow this one (addFollower).
    std::vector<std::shared_ptr<Material>> followers() const;

private:
    struct Follower {
        std::weak_ptr<Material> material;
        uint32_t ownParams = 0; ///< bit s = parameter slot s isn't passed on
    };
    std::vector<Follower> m_followers;
};

/// Engine internal: which GpuMaterial slots changed and which per-frame material
/// buffers haven't received them yet. The Renderer keeps one buffer per frame
/// slot, so a change is copied once into each of them (on that slot's next
/// frame) instead of every material into every frame.
class MaterialDirtySet {
public:
    /// Slot `index` changed (Material::data() written, or a material created).
    void mark(uint32_t index);
    /// Runs {first, count} of slots that frame slot `frameSlot` hasn't received
    /// yet, in ascending order; they count as received afterwards.
    void take(uint32_t frameSlot, std::vector<std::pair<uint32_t, uint32_t>>& runs);

private:
    static constexpr uint8_t kAllFrameSlots = (1u << Device::kFramesInFlight) - 1u;
    std::vector<uint8_t> m_pending; ///< per material slot: bit s = frame slot s still needs it
    std::vector<uint32_t> m_dirty;  ///< slots with any bit set (unsorted, no duplicates)
};

/// The built-in PBR material (standard.vert/frag). Parameter layout:
///   params[0] = base colour (rgba)
///   params[1] = roughness, metallic, normal strength, alpha cutoff (0 = off)
///   params[2] = emissive rgb, emissive intensity
///   params[3] = uv scale xy, vertex colour weight (0..1),
///               w = decal layers it does NOT receive (uint bits; 0 = receives every decal)
///   params[10] = wind sway: sway, flutter, height, wind slot (setWind; 0 = still)
///   params[11] = translucency: rgb = colour of the light passing through
///               (times the albedo), w = amount 0..1 (0 = off)
///   params[12] = x: glass (1 = alpha thins the body, not the reflection: setGlass);
///               y: vertex occlusion (0..1: the vertex colours' alpha dims the fill
///               light: setVertexOcclusion);
///               z: parallax depth in metres (0 = off), w: parallax self-shadow 0..1 (setParallax)
///   params[13] = retro-reflection: x gain (0 = off), y lobe width in degrees, z rainbow 0..1,
///               w mask tiling (setRetroReflection, setRetroReflectionMask)
///   params[14] = x: branch sway (setWindBranch; 0 = off); yzw kept, 0
///   params[15] = iridescence: x strength 0..1 (0 = off), y film thickness in nm (setIridescence)
///   textures  = 0 albedo, 1 normal, 2 metallic-roughness (glTF: G=rough, B=metal),
///               3 emissive, 4 occlusion (R), 13 retro-reflection mask (R strength, G hue offset),
///               14 height (R: setParallax), 15 translucency map (R)
/// Custom shaders may use params 4-9 and textures 5-12 for their own inputs
/// (params[10] too if their vertex shader isn't standard.vert / shadow.vert).
class StandardMaterial : public Material {
public:
    /// Opaque; Cutout (alpha-tested, double sided); Transparent (blended,
    /// sorted); Ground (blended onto the surface it lies on, drawn with the
    /// opaque scene and a little nearer than it is: roads, tracks and mesh
    /// decals, which may lie exactly in the surface; no shadows, not seen by
    /// rays).
    enum class Mode { Opaque, Cutout, Transparent, Ground };

    /// A standard material in `mode` (normally via Renderer::createStandardMaterial).
    explicit StandardMaterial(Renderer& renderer, Mode mode = Mode::Opaque);

    /// Base colour (linear RGBA; alpha: cutout / transparency). Multiplies the albedo texture.
    StandardMaterial& setBaseColor(const glm::vec4& c) { setVector(0, c); return *this; }
    /// Roughness 0..1 (multiplies the metallic-roughness texture's G).
    StandardMaterial& setRoughness(float r);
    /// Metallic 0..1 (multiplies the texture's B).
    StandardMaterial& setMetallic(float m);
    /// Normal-map strength (0 = flat, 1 = as authored).
    StandardMaterial& setNormalStrength(float s);
    /// Cutout: alpha below this is discarded (0 = no alpha test).
    StandardMaterial& setAlphaCutoff(float c);
    /// Emitted light: colour (linear RGB) times intensity (HDR: > 1 blooms).
    StandardMaterial& setEmissive(const glm::vec3& color, float intensity = 1.0f);
    /// Texture repeats across the mesh's UVs.
    StandardMaterial& setUvScale(const glm::vec2& scale);
    StandardMaterial& setVertexColorWeight(float w); ///< 1 = multiply albedo by vertex colour
    /// Which decals land on it: those whose layers overlap `receive` (Decals.hpp;
    /// default kDecalLayerAll, 0 = none). E.g. characters: ~kDecalLayerWorld.
    StandardMaterial& setDecalLayers(uint32_t receive);
    /// The decal layers it receives.
    uint32_t decalLayers() const;
    /// Colour texture (sRGB), slot 0.
    StandardMaterial& setAlbedoTexture(std::shared_ptr<Texture> t) { setTexture(0, std::move(t)); return *this; }
    /// Normal map, slot 1 (use veUnpackNormal in custom shaders).
    StandardMaterial& setNormalTexture(std::shared_ptr<Texture> t) { setTexture(1, std::move(t)); return *this; }
    /// Metallic-roughness texture (glTF: G = roughness, B = metallic), slot 2.
    StandardMaterial& setMetallicRoughnessTexture(std::shared_ptr<Texture> t) { setTexture(2, std::move(t)); return *this; }
    /// Emissive colour texture, slot 3.
    StandardMaterial& setEmissiveTexture(std::shared_ptr<Texture> t) { setTexture(3, std::move(t)); return *this; }
    /// Ambient-occlusion texture (R), slot 4.
    StandardMaterial& setOcclusionTexture(std::shared_ptr<Texture> t) { setTexture(4, std::move(t)); return *this; }

    /// Glass and other clear sheets (window panes, bottles, a lamp's chimney;
    /// Mode::Transparent only). Off, alpha fades the whole surface: a pane with
    /// alpha 0.1 also keeps a tenth of its reflections, which is how a ghost
    /// or a fading object should look, and why such a pane looks like a hole.
    /// On, alpha (the base colour's times the albedo texture's) is how opaque
    /// the sheet's body is (its tint, the dust on it): it thins the diffuse
    /// colour and what shows through, while the sky, the sun and the lamps
    /// mirror in it at full strength, more so at a grazing angle. A perfectly
    /// clear pane (alpha 0) is then seen by its reflection alone. The
    /// reflection counts both faces of a thin sheet, so model a pane as one
    /// face or as a thin closed box, not as two faces drawn double sided.
    /// Emission is not thinned either. Costs nothing where it is off.
    StandardMaterial& setGlass(bool on);
    /// Whether setGlass is on (params[12].x).
    bool glass() const { return vector(kGlassParam).x > 0.5f; }

    /// Occlusion baked into the mesh's vertex colours (foliage: the inside of
    /// a tuft, a bush or a crown, where the blades and leaves around a vertex
    /// keep the sky's light and the ground's bounce away). `amount` 0..1: how
    /// far the vertex colour's alpha (1 = in the open, 0 = shut in) dims the
    /// fill light at a vertex: the sky, the ground's bounce, ambient probes
    /// and the same light passing through a translucent leaf. It multiplies
    /// the occlusion texture's; the sun and the lamps are not dimmed (they
    /// have shadows). 0 (default): off, and alpha is opacity, as the vertex
    /// colour weight has it. Above 0:
    /// - alpha is no longer opacity, whatever the vertex colour weight (which
    ///   still decides how far the colours' rgb tints the surface);
    /// - the passes that add bounce light and occlusion after the forward
    ///   pass (vfx::ScreenSpaceGIPass, screen space or ray traced) leave the
    ///   surface alone: its occlusion would count twice, and among thin blades
    ///   those passes take lit blades far in front for neighbours and a
    ///   back-lit leaf for a white surface.
    /// standard.frag only (not standard_painted.frag).
    StandardMaterial& setVertexOcclusion(float amount);
    /// What setVertexOcclusion set (params[12].y).
    float vertexOcclusion() const { return vector(kGlassParam).y; }

    static constexpr uint32_t kGlassParam = 12;          ///< params slot of the glass switch (x: setGlass), the vertex occlusion (y: setVertexOcclusion) and the parallax (zw: setParallax)
    static constexpr uint32_t kHeightTexture = 14;       ///< texture slot of the parallax height map (setHeightTexture)

    /// Parallax occlusion mapping: depth faked in a flat surface from a height
    /// map (setHeightTexture), for bricks and their mortar, cobbles, cracks,
    /// holes, rutted ground. Each pixel follows the view ray down into the
    /// height field under the surface and shows the texture where the ray meets
    /// it, so a hole's near rim hides part of its floor and the far wall shows.
    /// Every texture of the material is read there, with the normal map; with
    /// no normal map the relief's own slopes light it. The relief can shade
    /// itself from the sun. Silhouettes, depth, shadow maps and collisions stay
    /// those of the flat surface: keep it to dents a flat surface could hold.
    /// Costs 8-32 height lookups per pixel (more at low angles), 8 more for the
    /// self-shadow. standard.frag only (not standard_painted.frag); the mesh
    /// needs texture coordinates that change across it.
    /// @param depth metres between the height map's 1 (white: the surface) and 0
    ///        (black: deepest); 0 = off (no cost). Measured along the surface, so
    ///        the same whatever the UV scale. Typical: 0.01-0.03 bricks, 0.1-0.2 a pothole.
    /// @param selfShadow 0..1: how much the relief shades itself from the sun
    ///        (directional light 0); 0 = no shadow lookups.
    StandardMaterial& setParallax(float depth, float selfShadow = 1.0f);
    /// The parallax depth in metres (params[12].z; 0 = off).
    float parallaxDepth() const { return vector(kGlassParam).z; }
    /// The parallax height map (R, linear: 1 = the surface, 0 = setParallax's depth below), slot 14.
    /// Name it *_height / *_disp or add a .texture file, so it loads as data (not sRGB).
    StandardMaterial& setHeightTexture(std::shared_ptr<Texture> t) { setTexture(kHeightTexture, std::move(t)); return *this; }
    static constexpr uint32_t kRetroParam = 13;          ///< params slot of the retro-reflection (setRetroReflection)
    static constexpr uint32_t kRetroMaskTexture = 13;    ///< texture slot of the retro-reflection mask (setRetroReflectionMask)

    /// Retro-reflection, as on road signs, number plates and safety tape: light
    /// sent straight back towards where it came from, so the surface blazes when
    /// a light is next to the eye (a torch, headlights, the sun behind the
    /// viewer) and looks ordinary from anywhere else. Every light counts, its
    /// shadow and fall-off included; the returned light takes the albedo's
    /// colour. Cheap: a few instructions per light, none while the gain is 0.
    /// standard.frag only (not standard_painted.frag).
    /// @param gain the peak, as a multiple of what a white matte surface sends
    ///        back (0 = off). Sheeting: 50-150 engineering grade, 300-1000
    ///        prismatic; lower it for a stylised look.
    /// @param spreadDegrees the lobe's width: the angle between the light and
    ///        the eye (seen from the surface) at which it is down to 1/e.
    ///        0.5-2 for sheeting (a torch held at the eye catches it a few
    ///        metres away), wider for worn or cheap tape.
    /// @param rainbow 0..1: colour splitting in the lobe's halo, as prismatic
    ///        sheeting shows it (the core stays white); its hue turns with the
    ///        angles and with the mask's G per cell.
    StandardMaterial& setRetroReflection(float gain, float spreadDegrees = 1.0f, float rainbow = 0.0f);
    /// The retro-reflection gain (params[13].x; 0 = off).
    float retroReflection() const { return vector(kRetroParam).x; }
    /// Masks the retro-reflection (slot 13; linear: name it *_mask or add a
    /// .texture file): R = strength 0..1 (prism cells 1, the seams between them
    /// 0: the hexagon pattern of prismatic sheeting), G = a hue offset per cell
    /// for the rainbow (turns). Null = all of it, one hue.
    /// @param tiling how many times it repeats across the material's UV 0..1
    ///        (after setUvScale): cells are millimetres on a sign a metre wide.
    StandardMaterial& setRetroReflectionMask(std::shared_ptr<Texture> t, float tiling = 1.0f);
    static constexpr uint32_t kWindParam = 10; ///< params slot of the wind sway (see setWind)

    /// Sways the mesh in the wind (frame.globalParams[windSlot]: xy direction,
    /// z strength in m/s, w gustiness; the effects module's Weather sets slot
    /// 0). The base (object y <= 0) stays put and the bend grows with the
    /// square of the height, so put the origin at the foot of the tree.
    /// Shadows and motion vectors sway too (shadow.vert, velocity_wind.vert);
    /// ray-traced shadows use the still mesh. Painted weights (Vertex::wind)
    /// say where the flutter goes; without them it grows with height.
    /// @param sway metres the mesh moves at `height` per m/s of wind (0 = off;
    ///        ~0.02-0.05 for trees: a 10 m tree moves 0.2-0.5 m in 10 m/s)
    /// @param flutter metres of quick small shaking per m/s at `height` (leaves; ~0.002-0.01)
    /// @param height metres above the origin where the sway is `sway` (<= 0: 10)
    /// @param windSlot frame.globalParams index holding the wind (0..15)
    StandardMaterial& setWind(float sway, float flutter = 0.0f, float height = 10.0f, uint32_t windSlot = 0);
    /// This material with a wind of its own, for one use of a material that
    /// others share (a plant whose neighbours are taller, or sway less). The
    /// copy follows this one: whatever is changed here later (a material file
    /// edited while it is in use, setBaseColor...) shows on it too, except the
    /// wind (setWind, setWindBranch), which is each one's own. Asking again
    /// for the same wind gives the same copy while someone still holds it.
    /// @param sway,flutter,height as setWind's (wind slot 0)
    /// @param branch as setWindBranch's
    std::shared_ptr<StandardMaterial> windCopy(float sway, float flutter, float height, float branch);
    /// The wind sway amount (params[10].x; 0 = still).
    float windSway() const { return vector(kWindParam).x; }
    static constexpr uint32_t kWindBranchParam = 14; ///< params slot of the branch sway (x: setWindBranch)
    /// Lets branches, fronds and leaves swing on their own, on top of setWind's
    /// whole-plant bend, where the mesh says so: a vertex moves by its painted
    /// branch weight (Vertex::wind.x) times this, each branch out of step with
    /// the next (Vertex::wind.z). Meshes without painted weights don't move.
    /// Shadows and motion vectors follow.
    /// @param sway metres a vertex of branch weight 1 moves per m/s of wind
    ///        (0 = off; ~0.02-0.06 for tree branches and palm fronds)
    StandardMaterial& setWindBranch(float sway);
    /// The branch sway amount (params[14].x; 0 = off).
    float windBranch() const { return vector(kWindBranchParam).x; }

    static constexpr uint32_t kIridescenceParam = 15; ///< params slot of the iridescence (see setIridescence)
    /// Interference colours in a metal's reflection that shift with the angle
    /// it is seen at: fish scales, beetles, starlings, tempered steel. Works on
    /// the metallic part only; a normal map gives each scale its own colour.
    /// @param strength 0..1 (0 = off: no cost; 0.2-0.4 is a silvery fish, 1 a beetle)
    /// @param thickness of the film in nanometres, which sets the colours
    ///        (150 bluish .. 250 golden .. 400 green and pink)
    StandardMaterial& setIridescence(float strength, float thickness = 250.0f)
    {
        setVector(kIridescenceParam, glm::vec4(glm::clamp(strength, 0.0f, 1.0f), std::max(thickness, 0.0f), 0.0f, 0.0f));
        return *this;
    }
    /// The iridescence strength (params[15].x; 0 = off).
    float iridescence() const { return vector(kIridescenceParam).x; }

    static constexpr uint32_t kTranslucencyParam = 11;   ///< params slot of the translucency (see setTranslucency)
    static constexpr uint32_t kTranslucencyTexture = 15; ///< texture slot of the translucency map

    /// Thin translucent surfaces (leaves, paper, cloth, lampshades): light
    /// reaching the back passes through, spread evenly (like Blender's
    /// Translucent BSDF). That share is no longer reflected at the front:
    /// the front's diffuse colour becomes albedo * (1 - amount), and the back
    /// lets albedo * color * amount through. Metals don't transmit. In Cutout
    /// mode its shadow lets the same share of the light through (rasterised
    /// shadow maps: luminance only, not tinted; ray-traced shadows stay solid).
    /// @param amount 0..1 (0 = off: no cost), times the translucency map's R.
    /// @param color Linear tint of the transmitted light (white = the albedo's colour).
    StandardMaterial& setTranslucency(float amount, const glm::vec3& color = glm::vec3(1.0f));
    /// The translucency amount (params[11].w).
    float translucency() const { return vector(kTranslucencyParam).w; }
    /// Where light gets through (R, linear: 1 = thin leaf, 0 = veins / stem), slot 15.
    StandardMaterial& setTranslucencyTexture(std::shared_ptr<Texture> t) { setTexture(kTranslucencyTexture, std::move(t)); return *this; }
};

} // namespace ve
