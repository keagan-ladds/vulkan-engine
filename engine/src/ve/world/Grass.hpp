#pragma once

// =============================================================================
// GrassPass - dense grass around the camera, placed entirely on the GPU.
//
//   ve::GrassDesc g;
//   g.boundsMin = {-320, -320}; g.boundsMax = {320, 320};
//   g.resolution = 321;                                        // height samples per side
//   g.height = [&](glm::vec2 p) { return terrain.height(p.x, p.y); };
//   g.mask = [&](glm::vec2 p) { return glm::vec4(density, colourMix, heightScale, 0); };
//   g.colorA = {0.78f, 0.63f, 0.32f}; g.colorB = {0.55f, 0.55f, 0.26f};
//   renderer.graph().addPass<ve::GrassPass>(g);
//
// Nothing is stored per blade. The height and mask functions are sampled once
// into textures. Each frame the pass walks square tiles around the camera,
// frustum-culls them on the CPU, and draws a small clump mesh instanced per
// tile. The vertex shader (ve_grass.glsl) turns gl_InstanceIndex into a
// position from a low-discrepancy (R2) sequence. A clump survives if its index
// fraction is below mask density × distance falloff, so grass thins smoothly
// with distance and never flickers. Wind comes from
// frame.globalParams[windSlot] (xy direction, z strength; the vfx convention).
//
// Runs in RenderStage::Opaque after OpaquePass (writes colour, the thin
// G-buffer and depth). It is also a ShadowCaster: with castShadows, clumps
// within shadowDistance go into the sun's cascades. For a custom look, keep
// grass_field.vert and write your own fragment shader with the same inputs
// (see grass_field.frag), or start your vertex shader from ve_grass.glsl.
// Beyond its shadows a field can shade itself (GrassDesc::selfShade).
// Alpha-clipped grass cards: set GrassDesc::cardMesh + cardTexture.
//
// LOD chain (e.g. a detailed modelled clump near the camera, a simpler one
// further out, cards beyond): fill GrassDesc::lods, nearest first, each with
// its own mesh (empty = procedural blades), texture and switch distance.
// Every clump picks its LOD from its own jittered distance, so the switch is
// dithered over lodBlend metres. ve::GrassLayer builds this from a glTF file
// with *_LOD0, *_LOD1... nodes.
// =============================================================================

#include "ve/core/Jobs.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/RenderGraph.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/GameObject.hpp"

#include <glm/glm.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ve {

class Material;
class Mesh;
class Shader;
class Texture;

/// One level of detail of a grass field, or of one of its variants.
struct GrassLod {
    MeshData mesh;                     ///< empty = procedural blades; else root at origin, height 1 (like cardMesh)
    std::shared_ptr<Texture> texture;  ///< RGBA (alpha = coverage); null = white
    float maxDistance = FLT_MAX;       ///< camera distance up to which this LOD is drawn
    std::string fragmentShader;        ///< empty = grass_field.frag (blades) / grass_card.frag (meshes)
    uint32_t variant = 0;              ///< Which of the field's looks it is a level of (GrassDesc::lods).
};

/// Everything a GrassPass needs: where (bounds, height, mask), what (blades,
/// cards or LOD meshes) and how it looks. GrassLayer builds one from its fields.
struct GrassDesc {
    std::string name = "Grass";      ///< The pass's name (F1 overlay, timings).
    glm::vec2 boundsMin{-256.0f};    ///< World x, z of the grass area's minimum corner.
    glm::vec2 boundsMax{256.0f};     ///< ...maximum corner.
    uint32_t resolution = 513; ///< height samples per side (include both edges)
    uint32_t maskResolution = 512;   ///< Mask texels per side.
    /// > 0: the height / mask textures cover only a window this wide around
    /// the camera, re-baked on a worker thread as it moves (any world size).
    /// Keep it >= 4 x radius. 0 = the whole bounds, baked once.
    float window = 0.0f;
    /// Sampled into the textures (whole bounds: once in setup(), then released
    /// with whatever they capture; windowed: on a worker thread whenever the
    /// window moves, so they must be thread-safe, and own what they capture
    /// (by value / shared_ptr): a bake in flight when the pass is destroyed
    /// isn't waited for, it stops at its next row).
    std::function<float(glm::vec2)> height;   ///< required; must match the rendered ground
    /// x density 0..1, y colour mix A->B (with `tinted`: grassColorMix()), z height scale, w how much of the
    /// texel fine shapes clear (wheel tracks, averaged over it: what `detail`
    /// draws sharply near the camera); null = full
    std::function<glm::vec4(glm::vec2)> mask;
    /// Fine shapes (wheel tracks: narrower than mask texels), drawn sharply
    /// near the camera: fills `res` x `res` bytes (rows along x, then z) with
    /// how much grass is cleared (0..255) at texel centres lo + (i + 0.5) *
    /// texel. Baked on a worker like the window (same rules: thread-safe, owns
    /// what it captures). Within detailWindow it replaces the mask's w. Null = none.
    std::function<void(glm::vec2 lo, float texel, uint32_t res, uint8_t* out)> detail;
    float detailResolution = 8.0f; ///< detail texels per metre
    float detailWindow = 96.0f;    ///< detail covers this square around the camera (m); fades to the mask's w at its edge
    glm::vec3 colorA{0.55f, 0.6f, 0.25f};  ///< First tint (linear RGB), mask.y = 0.
    glm::vec3 colorB{0.75f, 0.65f, 0.35f}; ///< Second tint, mask.y = 1 (0.5 with `tinted`).
    /// A third tint that follows the ground instead of the noise (greener grass
    /// along a river): with `tinted`, mask.y carries both mixes as
    /// grassColorMix() packs them, 0..0.5 for colorA -> colorB and 0.5..1 for
    /// colorB -> tintColor. Off (the default), mask.y is the plain A -> B mix.
    bool tinted = false;
    glm::vec3 tintColor{0.45f, 0.6f, 0.25f}; ///< The tint (linear RGB, multiplies the texture like colorA) where mask.y = 1.

    float spacing = 0.8f;      ///< clump spacing at full density (m)
    float radius = 110.0f;     ///< drawn within this distance of the camera
    float fadeStart = 30.0f;   ///< density starts thinning here...
    float farDensity = 0.3f;   ///< ...down to this fraction at the radius
    float minHeight = 0.45f;   ///< Shortest clump (m), before the mask's height scale.
    float maxHeight = 1.0f;    ///< Tallest clump (m).
    float bladeWidth = 0.05f;  ///< Procedural blades: width at the base (m).
    uint32_t bladesPerClump = 4; ///< Procedural blades per clump.
    uint32_t bladeSegments = 3;  ///< Procedural blades: pieces along each blade (1 = a straight triangle; 2-4 lets it arc). 1..6.
    float bladeCurve = 0.35f;    ///< Procedural blades: how far a blade arcs over, as a fraction of its height (0 = straight; varies per blade).
    float clumpRadius = 0.25f; ///< Procedural blades: spread of a clump's roots (m).
    /// Per-clump random rotation: always a full random yaw (around up), plus a
    /// tilt of up to maxTilt radians around a random horizontal axis, so clumps
    /// don't all look the same from the side.
    float maxTilt = 0.2f;
    float tileSize = 16.0f;    ///< Culling tile size (m): clumps are culled and drawn per tile.

    // ---- Grass cards (alpha-clipped textured quads, Valheim-style) ----
    /// Set cardMesh to draw it instead of the procedural blades: authored with
    /// the root at the origin and height 1 (scaled per clump to min..maxHeight,
    /// width scales with it). uv goes to the card texture; vertex y (0..1) is
    /// the sway weight. cardMeshCrossed() builds the usual crossed quads.
    /// colorA/colorB multiply the texture (use white for the texture's own colours).
    MeshData cardMesh;
    std::shared_ptr<Texture> cardTexture; ///< RGBA, alpha = blade coverage
    float alphaCutoff = 0.5f;  ///< Card / texture alpha below this is cut out.
    /// `quads` crossed vertical quads (a star seen from above), root at the
    /// origin, height 1, `width` wide: the usual grass card mesh.
    static MeshData cardMeshCrossed(uint32_t quads = 3, float width = 1.0f);
    int windSlot = 0;          ///< frame.globalParams index with wind; -1 = no wind
    /// Shadows: clumps within shadowDistance of the camera are drawn into the
    /// sun's shadow cascades (cards alpha-tested), so grass shadows the ground,
    /// itself and anything under it. Cascades whose texels are coarser than
    /// shadowMaxTexel (m) are skipped: blades would be sub-texel there anyway.
    bool castShadows = true;
    float shadowDistance = 30.0f; ///< See above (m).
    float shadowMaxTexel = 0.12f; ///< See above (m).
    /// Casts its shadows from this many levels further down the LOD chain than the one that is seen (0 = the same, and
    /// where the chain ends its last). A low sun draws every clump near the camera into several cascades: 1 or 2 makes
    /// tufts of thousands of triangles affordable there. Only between levels with the same texture (or none).
    int shadowLod = 0;
    /// The field's own shade where it casts no shadows (beyond shadowDistance,
    /// in a cascade coarser than shadowMaxTexel, or with castShadows off):
    /// there every clump would stand in full sun from foot to tip and a field
    /// reads as a flat, bright sheet. 0 = lit like that (as before). Above 0 a
    /// clump's foot is taken to stand in a pit between its neighbours: at 1 in
    /// a field of full density it keeps the sun's light times the square of
    /// the sine of the sun's height (a fifth at 27 degrees, all of it at
    /// noon), at 2 half of that. The shade thins out towards the tip, which
    /// is always in the sun, and with the field's density. That is for a
    /// viewer with the sun to one side or ahead; with the sun behind them
    /// they see the clumps' lit sides, and the shade fades to none. 0..2.
    float selfShade = 0.0f;
    /// How strongly the blades glow with the sun behind them, looking towards it: 1 = a faint sheen, 0 = none. The
    /// field is lit as if it faced the sky, so a sun near the horizon hardly reaches it: 6 to 10 gives dry grass at
    /// sunset its bright tips. 0 or more.
    float backlight = 1.0f;
    /// How the sun lights the field. 0: as if it all faced the sky, like the ground (soft and even; nearly dark under a
    /// low sun). 1: as upright blades, which a low sun strikes square: each reflects it on its lit side and lets it
    /// through to the other, and it dies away on its way down through the field (with selfShade). Blades and meshes
    /// without a texture near the camera use their own sides, cards and far ones the mean over all directions. 0..1.
    float bladeLight = 0.0f;
    float sway = 1.0f;            ///< Wind sway strength (0 = still).

    std::string vertexShader = "grass_field.vert"; ///< Vertex program (SPIR-V name).
    /// Fragment program: empty = grass_field.frag (blades) or grass_card.frag (cards). Mark your own with
    /// `// @ve-light-visibility` (and drop only the pixels grass_card.frag drops): the field then goes through the
    /// depth pre-pass and each pixel is lit once, not once per blade.
    std::string fragmentShader;

    /// LOD chain, nearest first. Empty = one LOD from cardMesh / cardTexture /
    /// fragmentShader above (procedural blades if cardMesh is empty).
    /// Several variants mix in one field: each one's chain after the other, with their own GrassLod::variant. Every
    /// clump has one of them, all equally often. Each costs its own draws, not more clumps.
    /// GrassPass uploads the meshes in setup() and then frees these CPU copies.
    std::vector<GrassLod> lods;
    float lodBlend = 4.0f; ///< m over which neighbouring LODs are dithered
};

/// mask.y of a GrassDesc with `tinted`: `noiseMix` (0..1, the colorA -> colorB
/// mix) and `tint` (0..1, how far towards tintColor) in one value. With no tint
/// it is half the noise mix (0..0.5); as the tint grows it runs up to 1 whatever
/// the noise was, so a tufts' colour goes from its own A/B mix through colorB
/// to tintColor. One filterable channel holds it, which is why the two mixes
/// share a path instead of being independent.
inline float grassColorMix(float noiseMix, float tint)
{
    const float n = noiseMix < 0.0f ? 0.0f : noiseMix > 1.0f ? 1.0f : noiseMix;
    const float t = tint < 0.0f ? 0.0f : tint > 1.0f ? 1.0f : tint;
    return 0.5f * n + (1.0f - 0.5f * n) * t;
}

/// The tint a clump gets for mask value `maskY`, as ve_grass.glsl computes it
/// (before the per-clump brightness variation): colorA -> colorB over 0..1, or
/// with `tinted` colorA -> colorB over 0..0.5 and colorB -> tintColor over 0.5..1.
inline glm::vec3 grassTint(const GrassDesc& d, float maskY)
{
    if (!d.tinted) return d.colorA + (d.colorB - d.colorA) * maskY;
    if (maskY <= 0.5f) return d.colorA + (d.colorB - d.colorA) * (maskY * 2.0f);
    return d.colorB + (d.tintColor - d.colorB) * (maskY * 2.0f - 1.0f);
}

/// Pushes grass aside around its object (players, animals, rolling rocks).
/// Each frame the kMaxGrassBenders benders nearest the camera go to every
/// grass pass (frame.grassBenders); blades within `radius` of the object's
/// position (its feet) lean away, more the closer they are.
class GrassBender : public Component {
public:
    float radius = 0.8f;   ///< m
    float strength = 1.0f; ///< 0..1: how far blades lean over
};

/// GPU grass: clumps generated in the vertex shader from baked height / mask
/// textures, culled per tile and then per clump on the GPU, drawn with LODs, casting into the sun's cascades.
/// GrassLayer creates one; add it to the render graph yourself otherwise.
class GrassPass : public RenderPass, public ShadowCaster {
public:
    /// A pass for `desc` (textures are baked in setup()).
    explicit GrassPass(GrassDesc desc);
    ~GrassPass() override;

    void setup(RenderGraph& graph) override;
    void prepare(FrameData& frame) override; ///< window streaming + material, before the shadow and colour draws
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    void onGui() override;
    void drawShadow(RenderContext& ctx, const ShadowView& view) override;
    void drawDepthPrepass(RenderContext& ctx) override;

    /// Parameters are live: change them any time (LOD meshes / shaders excepted).
    GrassDesc& desc() { return m_desc; }
    /// The ground changed (e.g. terrain brush edits): new height / mask
    /// functions; the baked area is re-baked on a worker thread and swapped in
    /// when ready (the old textures stay meanwhile).
    /// `detail` replaces GrassDesc::detail (null: none).
    void refresh(std::function<float(glm::vec2)> height, std::function<glm::vec4(glm::vec2)> mask,
                 std::function<void(glm::vec2, float, uint32_t, uint8_t*)> detail = nullptr);
    /// An LOD's material (set extra parameters for a custom shader). @param lod in the order of GrassDesc::lods
    Material& material(size_t lod = 0) { return *m_lods.at(lod).material; }
    /// Number of LODs, of all variants together.
    size_t lodCount() const { return m_lods.size(); }
    /// Number of variants that mix in the field (1: all clumps have the same mesh).
    size_t variantCount() const { return m_variants.size(); }

private:
    bool m_refresh = false; ///< re-bake the current area (refresh())
    /// Height + mask samples and per-tile height ranges for one area.
    struct Baked {
        glm::vec2 lo{0.0f}, size{0.0f}; ///< world area covered
        uint32_t res = 0, maskRes = 0;
        std::vector<float> heights;
        std::vector<uint8_t> mask;
        std::vector<glm::vec2> tileHeights; ///< min/max ground height per tile
        int tilesX = 0, tilesZ = 0;
    };
    /// What a bake reads: only this is copied to the worker (not the whole
    /// GrassDesc with its LOD meshes).
    struct BakeInput {
        std::function<float(glm::vec2)> height;
        std::function<glm::vec4(glm::vec2)> mask;
        float tileSize;
    };
    BakeInput bakeInput() const { return {m_desc.height, m_desc.mask, m_desc.tileSize}; }
    /// `cancel` (optional) is polled per row: an abandoned bake returns early.
    static Baked bake(const BakeInput& in, glm::vec2 lo, glm::vec2 size, uint32_t res, uint32_t maskRes,
                      const std::atomic<bool>* cancel = nullptr);
    void startBake(glm::vec2 lo); ///< m_pending = bake of `lo` (m_area's size and resolutions) as a pool job
    void bakeFinished(); ///< if m_pending is done: applies it (unless cancelled) and clears it
    void apply(Baked&& baked); ///< upload the textures, switch to the new area
    glm::vec2 windowFor(glm::vec2 eye) const; ///< window origin for a camera position

    struct Lod {
        std::shared_ptr<Mesh> mesh;
        std::shared_ptr<Texture> texture; ///< the cards' (null: none)
        std::shared_ptr<Shader> shader;
        std::shared_ptr<Material> material;
        bool cards = false;
        float minDistance = 0.0f, maxDistance = FLT_MAX;
        float reach = 1.0f;      ///< a clump's radius around its root, in clump heights...
        float reachExtra = 0.0f; ///< ...plus this (m)
    };
    /// One variant's levels: [first, first + count) of m_lods.
    struct Chain {
        size_t first = 0, count = 0;
    };
    const Chain& chainOf(size_t lod) const; ///< the variant level `lod` belongs to
    void updateMaterial();
    MeshData bladeClump() const;
    /// The draws of one view this frame: one indirect draw per LOD, whose clumps grass_cull.comp picks.
    struct ViewDraws {
        uint32_t viewIndex = 0;         ///< ShadowView::viewIndex (the camera: unused)
        std::vector<uint32_t> commands; ///< per LOD (kInvalidIndex: nothing to draw)
    };
    /// Finds the tiles `view` (null = the camera) may see, and hands them to the GPU culling. Returns {tiles, clumps to test}.
    void cull(const FrameData& frame); ///< fills m_views
    glm::uvec2 cullTiles(const FrameData& frame, const ShadowView* view, ViewDraws& out);
    void drawView(RenderContext& ctx, const ViewDraws& draws, PassKind kind);
    size_t shapeLod(size_t lod) const; ///< the level whose mesh `lod` casts its shadow with (GrassDesc::shadowLod)

    GrassDesc m_desc;
    std::shared_ptr<Texture> m_height, m_mask;
    std::vector<Lod> m_lods;           ///< variant after variant, each nearest first
    std::vector<Chain> m_variants;     ///< at least one once set up
    Baked m_area;                      ///< what the textures hold now (samples freed after upload)
    float m_windowSize = 0.0f;         ///< 0 = whole bounds
    /// A window being re-baked. The job owns its inputs (a copy of the
    /// callbacks) and its output, so the pass can go away without waiting:
    /// it cancels the job (which stops at its next row) and drops it.
    struct PendingBake {
        jobs::Handle job;
        std::shared_ptr<Baked> result;
    };
    PendingBake m_pending;
    /// The detail texture (GrassDesc::detail) around the camera.
    struct DetailBake {
        glm::vec2 lo{0.0f};
        float texel = 0.125f;
        uint32_t res = 0;
        std::vector<uint8_t> cleared;
    };
    std::shared_ptr<Texture> m_detailTexture;
    glm::vec2 m_detailLo{0.0f}, m_detailSize{0.0f};
    bool m_detailStale = false; ///< refresh() changed it: bake again where it is
    jobs::Handle m_detailJob;
    std::shared_ptr<DetailBake> m_detailResult;
    void updateDetail(glm::vec2 eye); ///< bakes / swaps in the detail texture
    PipelineHandle m_cull;
    std::vector<ViewDraws> m_views; ///< [0] = the camera, then the cascades it casts into; [0, m_viewCount)
    size_t m_viewCount = 0;
    bool m_prepass = false;         ///< this frame's grass goes through the depth pre-pass
    uint64_t m_culledFrame = ~0ull; ///< the frame m_views is for
    uint32_t m_lastTiles = 0, m_lastClumps = 0, m_shadowClumps = 0; ///< tested this frame
    bool m_registered = false;
};

} // namespace ve
