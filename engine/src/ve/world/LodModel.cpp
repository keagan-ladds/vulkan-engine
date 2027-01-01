#include "ve/world/LodModel.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/assets/Cook.hpp"
#include "ve/assets/Model.hpp"
#include "ve/assets/ModelCook.hpp"
#include "ve/assets/ModelData.hpp"
#include "ve/core/BinaryIO.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/FileSystem.hpp"
#include "ve/core/Log.hpp"
#include "ve/render/Texture.hpp"
#include "ve/core/Strings.hpp"
#include "ve/render/Impostor.hpp"
#include "ve/render/Material.hpp"
#include "ve/render/Renderer.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <functional>
#include <optional>
#include <stdexcept>

namespace ve {

namespace {

std::string lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Drops Blender's duplicate suffix (".001").
std::string stripDuplicate(const std::string& name)
{
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot + 1 == name.size()) return name;
    for (size_t i = dot + 1; i < name.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(name[i]))) return name;
    return name.substr(0, dot);
}

bool isCollider(const std::string& nodeName, std::string* base)
{
    return modelNodeIsCollider(nodeName, base);
}

struct Piece {
    int mesh;
    glm::mat4 transform;
};

void appendPiece(const Model& model, const Piece& piece, LodGeometry& out)
{
    const MeshData& src = model.meshData[size_t(piece.mesh)];
    const auto& mesh = model.meshes[size_t(piece.mesh)];
    const auto& mats = model.meshMaterials[size_t(piece.mesh)];
    const auto firstIndex = static_cast<uint32_t>(out.data.indices.size());
    out.data.append(src, piece.transform);
    auto slotFor = [&](uint32_t slot) {
        const std::shared_ptr<Material> m = slot < mats.size() ? mats[slot] : nullptr;
        const auto it = std::find(out.materials.begin(), out.materials.end(), m);
        if (it != out.materials.end()) return static_cast<uint32_t>(it - out.materials.begin());
        out.materials.push_back(m);
        return static_cast<uint32_t>(out.materials.size() - 1);
    };
    for (const Submesh& sm : mesh->submeshes()) {
        Submesh s = sm;
        s.firstIndex += firstIndex;
        s.materialSlot = slotFor(sm.materialSlot);
        out.submeshes.push_back(s);
    }
}

// --- Impostor cache --------------------------------------------------------

/// Bump when the bake itself changes (shaders, framing, outline): every cached
/// impostor is baked again.
constexpr uint32_t kImpostorCacheVersion = 1;
constexpr uint32_t kImpostorCacheMagic = 0x504d4956; // "VIMP"
std::atomic<uint32_t> g_impostorCacheHits{0};

struct Fnv {
    uint64_t h = 1469598103934665603ull;
    void bytes(const void* data, size_t size)
    {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 1099511628211ull;
    }
    template <typename T>
    void value(const T& v)
    {
        bytes(&v, sizeof(T));
    }
    void text(const std::string& s)
    {
        value(uint64_t(s.size()));
        bytes(s.data(), s.size());
    }
};

/// What a `.model` file says about baking impostors.
ImpostorSettings impostorSettingsOf(const ModelSettings& settings)
{
    ImpostorSettings is;
    is.frames = settings.impostorFrames;
    is.frameResolution = settings.impostorResolution;
    is.alphaCutoff = settings.impostorAlphaCutoff;
    is.backgroundAlbedo = settings.impostorBackground;
    return is;
}

/// The atlases of a bake read back as ModelImpostorData (uncompressed RGBA8).
ModelImpostorData impostorData(Renderer& renderer, const Impostor& imp)
{
    Impostor::Pixels px = imp.readPixels(renderer);
    ModelImpostorData d;
    d.albedoFormat = VK_FORMAT_R8G8B8A8_SRGB; // (block-compressed when written: compressModelImpostors)
    d.normalFormat = VK_FORMAT_R8G8B8A8_UNORM;
    d.size = px.size;
    d.levelOffsets.assign(px.levelOffsets.begin(), px.levelOffsets.end());
    d.albedo = std::move(px.albedo);
    d.normal = std::move(px.normal);
    d.centre = imp.framing().centre;
    d.radius = imp.framing().radius;
    d.frames = imp.framing().frames;
    d.alphaCutoff = imp.framing().alphaCutoff;
    d.translucencyColor = imp.framing().translucencyColor;
    d.outline = imp.outline();
    return d;
}

/// The atlas textures of cooked impostor data (null if the GPU can't sample them).
std::pair<std::shared_ptr<Texture>, std::shared_ptr<Texture>> atlasesFromCooked(Renderer& renderer, const ModelImpostorData& data,
                                                                                const char* what)
{
    if (!data.valid()) return {};
    const auto albedoFormat = VkFormat(data.albedoFormat), normalFormat = VkFormat(data.normalFormat);
    const bool compressed = albedoFormat == VK_FORMAT_BC7_SRGB_BLOCK || normalFormat == VK_FORMAT_BC7_UNORM_BLOCK;
    if (compressed && !renderer.device().features().textureCompressionBC) return {}; // (baked instead)
    std::vector<VkDeviceSize> offsets(data.levelOffsets.begin(), data.levelOffsets.end());
    // Each atlas has its own level layout when compressed; levelOffsets
    // describe both (compressModelImpostors encodes them alike).
    auto albedo = Texture::createWithLevels(renderer, data.size, data.size, albedoFormat, data.albedo.data(), data.albedo.size(), offsets,
                                            SamplerType::LinearClamp, {}, std::string("impostor albedo (") + what + ")");
    auto normal = Texture::createWithLevels(renderer, data.size, data.size, normalFormat, data.normal.data(), data.normal.size(), offsets,
                                            SamplerType::LinearClamp, {}, std::string("impostor normal (") + what + ")");
    return {std::move(albedo), std::move(normal)};
}

/// Compresses `data` (BC7) and writes it to the cache file `file` (worker thread).
bool writeImpostorCache(const std::filesystem::path& file, ModelImpostorData& data, const std::atomic<bool>* cancelled, std::string* error)
{
    ModelData wrap;
    wrap.lods.resize(1);
    wrap.lods[0].impostor = std::move(data);
    const bool compressed = compressModelImpostors(wrap, cancelled);
    data = std::move(wrap.lods[0].impostor);
    if (!compressed) {
        if (error) *error = "cancelled";
        return false;
    }
    BinaryWriter w;
    w.put(kImpostorCacheMagic);
    w.put(kImpostorCacheVersion);
    writeImpostorData(w, data);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    return writeFileReplacing(file, w.data().data(), w.data().size(), error);
}

/// Reads a cache file (nullopt: missing, damaged or another version).
std::optional<ModelImpostorData> readImpostorCache(const std::filesystem::path& file)
{
    const auto bytes = vfs::read(file);
    if (!bytes) return std::nullopt;
    BinaryReader r(*bytes);
    if (r.get<uint32_t>() != kImpostorCacheMagic || r.get<uint32_t>() != kImpostorCacheVersion) return std::nullopt;
    ModelImpostorData d;
    if (!readImpostorData(r, d) || !d.valid()) return std::nullopt;
    return d;
}

} // namespace

std::filesystem::path impostorCachePath(const MeshData& data, const std::vector<Submesh>& submeshes,
                                        const std::vector<std::shared_ptr<Material>>& materials, const ImpostorSettings& settings)
{
    if (!Engine::exists()) return {};
    AssetManager& assets = Engine::get().assets();
    if (assets.cooking().cacheDir.empty()) return {};
    Fnv k;
    k.value(kImpostorCacheVersion);
    k.value(kModelCookerVersion);
    k.value(uint64_t(data.vertices.size()));
    k.bytes(data.vertices.data(), data.vertices.size() * sizeof(Vertex));
    k.value(uint64_t(data.indices.size()));
    k.bytes(data.indices.data(), data.indices.size() * sizeof(data.indices[0]));
    for (const Submesh& s : submeshes) {
        k.value(s.firstIndex);
        k.value(s.indexCount);
        k.value(s.materialSlot);
    }
    for (const auto& m : materials) {
        k.value(uint8_t(m ? 1 : 0));
        if (!m) continue;
        const ShaderDesc& sd = m->shader().desc();
        k.text(sd.name);
        k.text(sd.vertex);
        k.text(sd.fragment);
        for (uint32_t slot = 0; slot < kMaterialParamCount; ++slot) k.value(m->vector(slot));
        for (uint32_t slot = 0; slot < kMaterialTextureCount; ++slot) {
            const std::shared_ptr<Texture>& t = m->texture(slot);
            k.value(uint8_t(t ? 1 : 0));
            if (!t) continue;
            k.text(t->name());
            k.value(t->width());
            k.value(t->height());
            // The source file, when it is one: an edited texture bakes again.
            std::error_code ec;
            std::filesystem::path file;
            try {
                if (!t->name().empty()) file = assets.resolve(t->name());
            } catch (const std::exception&) {
            }
            if (!file.empty() && std::filesystem::is_regular_file(file, ec)) {
                k.value(uint64_t(std::filesystem::file_size(file, ec)));
                k.value(int64_t(std::filesystem::last_write_time(file, ec).time_since_epoch().count()));
            }
        }
    }
    k.value(settings.frames);
    k.value(settings.frameResolution);
    k.value(settings.alphaCutoff);
    k.value(settings.backgroundAlbedo);
    return assets.cooking().cacheDir / "generated" / "impostors" / (cookHex(k.h) + ".veimpostor");
}

uint32_t impostorCacheHits()
{
    return g_impostorCacheHits.load();
}

std::shared_ptr<Impostor> bakeImpostorCached(Renderer& renderer, const Mesh& mesh, const MeshData& data, const std::vector<Submesh>& submeshes,
                                             const std::vector<std::shared_ptr<Material>>& materials, const ImpostorSettings& settings)
{
    const std::filesystem::path file = impostorCachePath(data, submeshes, materials, settings);
    if (file.empty()) return Impostor::bake(renderer, mesh, materials, settings);
    AssetManager& assets = Engine::get().assets();
    const AssetManager::CookOptions& cook = assets.cooking();
    if (cook.useCooked) {
        if (auto cached = readImpostorCache(file)) {
            if (auto imp = impostorFromCooked(renderer, *cached)) {
                ++g_impostorCacheHits;
                return imp;
            }
        }
    }
    auto imp = Impostor::bake(renderer, mesh, materials, settings);
    if (!cook.cookOnDemand) return imp;
    const std::string name = "impostor " + file.stem().string();
    if (cook.synchronous) {
        ModelImpostorData d = impostorData(renderer, *imp);
        std::string error;
        if (!writeImpostorCache(file, d, nullptr, &error)) {
            log::warn("Impostor cache: can't write {}: {}", file.string(), error);
            return imp;
        }
        auto [albedo, normal] = atlasesFromCooked(renderer, d, "cached");
        imp->replaceAtlases(std::move(albedo), std::move(normal));
        return imp;
    }
    // In the background: read back on the main thread when the cook queue has
    // room, compress on a worker, then swap the compressed atlases in.
    std::weak_ptr<Impostor> weak = imp;
    Renderer* r = &renderer;
    assets.queueCookLater(name, [weak, r, file]() -> AssetManager::CookWork {
        auto live = weak.lock();
        if (!live) return {}; // (dropped before its turn)
        auto d = std::make_shared<ModelImpostorData>(impostorData(*r, *live));
        return [weak, r, file, d](const std::atomic<bool>& cancelled) {
            AssetManager::CookJobResult result;
            if (!writeImpostorCache(file, *d, &cancelled, &result.error)) return result;
            result.ok = true;
            result.summary = std::to_string(d->size) + " px atlases, BC7, " + std::to_string((d->albedo.size() + d->normal.size()) >> 10) + " KiB";
            result.then = [weak, r, d]() {
                if (auto still = weak.lock()) {
                    auto [albedo, normal] = atlasesFromCooked(*r, *d, "cached");
                    still->replaceAtlases(std::move(albedo), std::move(normal));
                }
            };
            return result;
        };
    });
    return imp;
}

int parseLodSuffix(const std::string& nodeName, std::string* base)
{
    return modelNodeLodLevel(nodeName, base);
}

uint32_t LodModel::levelCount() const
{
    size_t n = 0;
    for (const auto& v : variants) n = std::max(n, v.levels.size());
    return static_cast<uint32_t>(n);
}

LodModel lodModelFrom(const Model& model)
{
    // World matrices + parents.
    const size_t n = model.nodes.size();
    std::vector<glm::mat4> world(n, glm::mat4(1.0f));
    std::vector<int> parent(n, -1);
    std::function<void(int, const glm::mat4&)> walk = [&](int i, const glm::mat4& p) {
        world[size_t(i)] = p * model.nodes[size_t(i)].local;
        for (int c : model.nodes[size_t(i)].children) {
            parent[size_t(c)] = i;
            walk(c, world[size_t(i)]);
        }
    };
    for (int r : model.roots) walk(r, glm::mat4(1.0f));

    // Meshes in a subtree, relative to the subtree root's position (rotation/scale kept).
    auto gather = [&](int root, std::vector<Piece>& out) {
        const glm::vec3 origin(world[size_t(root)][3]);
        std::function<void(int)> rec = [&](int i) {
            const ModelNode& node = model.nodes[size_t(i)];
            if (i != root && (isCollider(node.name, nullptr) || parseLodSuffix(node.name) >= 0)) return; // own role
            if (node.mesh >= 0) {
                glm::mat4 m = world[size_t(i)];
                m[3] -= glm::vec4(origin, 0.0f);
                out.push_back({node.mesh, m});
            }
            for (int c : node.children) rec(c);
        };
        rec(root);
    };

    LodModel result;
    std::vector<std::pair<std::string, glm::vec3>> origins; // variant name -> position of its first level
    auto noteOrigin = [&](const std::string& name, int node) {
        for (const auto& o : origins)
            if (o.first == name) return;
        origins.push_back({name, glm::vec3(world[size_t(node)][3])});
    };
    auto variantFor = [&](const std::string& name) -> LodVariant& {
        for (auto& v : result.variants)
            if (v.name == name) return v;
        result.variants.push_back({name, {}, {}});
        return result.variants.back();
    };

    // LOD-named nodes and colliders.
    struct Level {
        std::string base;
        int level;
        int node;
    };
    std::vector<Level> levels;
    std::vector<std::pair<std::string, int>> colliders;
    for (size_t i = 0; i < n; ++i) {
        std::string base;
        if (isCollider(model.nodes[i].name, &base)) colliders.push_back({base, int(i)});
        else if (const int l = parseLodSuffix(model.nodes[i].name, &base); l >= 0) levels.push_back({base, l, int(i)});
    }
    if (!levels.empty()) {
        std::stable_sort(levels.begin(), levels.end(), [](const Level& a, const Level& b) { return a.level < b.level; });
        // Keep variants in file order of their first level.
        std::vector<std::string> order;
        for (size_t i = 0; i < n; ++i) {
            std::string base;
            if (!isCollider(model.nodes[i].name, nullptr) && parseLodSuffix(model.nodes[i].name, &base) >= 0 &&
                std::find(order.begin(), order.end(), base) == order.end())
                order.push_back(base);
        }
        for (const std::string& base : order) variantFor(base);
        for (const Level& l : levels) {
            std::vector<Piece> pieces;
            gather(l.node, pieces);
            if (pieces.empty()) continue;
            LodGeometry g;
            for (const Piece& p : pieces) appendPiece(model, p, g);
            variantFor(l.base).levels.push_back(std::move(g));
            noteOrigin(l.base, l.node);
        }
    } else {
        for (int r : model.roots) {
            if (isCollider(model.nodes[size_t(r)].name, nullptr)) continue;
            std::vector<Piece> pieces;
            gather(r, pieces);
            if (pieces.empty()) continue;
            LodGeometry g;
            for (const Piece& p : pieces) appendPiece(model, p, g);
            const std::string name = stripDuplicate(model.nodes[size_t(r)].name);
            variantFor(name).levels.push_back(std::move(g));
            noteOrigin(name, r);
        }
    }
    std::erase_if(result.variants, [](const LodVariant& v) { return v.levels.empty(); });
    // What cooking generated, by variant name.
    if (model.cookedLods) {
        result.cooked.push_back(model.cookedLods);
        for (LodVariant& v : result.variants)
            for (const ModelVariantLods& c : *model.cookedLods)
                if (c.variant == v.name) v.cooked = &c;
    }

    // Colliders: matched by name, or shared ("COL") by every variant.
    for (const auto& [base, node] : colliders) {
        std::vector<Piece> pieces;
        gather(node, pieces);
        // Collider positions are kept relative to their variant's first level.
        for (auto& v : result.variants) {
            if (!base.empty() && lower(base) != lower(v.name)) continue;
            glm::vec3 origin(world[size_t(node)][3]); // shared "COL": centred like the variant
            if (!base.empty())
                for (const auto& o : origins)
                    if (o.first == v.name) origin = o.second;
            // Pieces are relative to the collider node: move them relative to the variant.
            const glm::vec3 shift = glm::vec3(world[size_t(node)][3]) - origin;
            for (const Piece& p : pieces) {
                glm::mat4 t = p.transform;
                t[3] += glm::vec4(shift, 0.0f);
                v.collider.append(model.meshData[size_t(p.mesh)], t);
            }
        }
    }
    return result;
}

LodModel loadLodModel(AssetManager& assets, const std::string& paths)
{
    // "a.gltf | b.gltf": models one after another, each adding its variants.
    if (paths.find('|') != std::string::npos) {
        LodModel all;
        for (const std::string& one : str::split(paths, '|')) {
            LodModel part = loadLodModel(assets, one);
            for (LodVariant& v : part.variants) all.variants.push_back(std::move(v));
            for (auto& c : part.cooked) all.cooked.push_back(std::move(c));
        }
        if (all.variants.empty()) throw std::runtime_error("no model path");
        return all;
    }
    const std::vector<std::string> files = str::split(paths, ';');
    if (files.empty()) throw std::runtime_error("no model path");

    LodModel result;
    for (size_t k = 0; k < files.size(); ++k) {
        auto model = assets.loadModel(files[k]);
        LodModel part = lodModelFrom(*model);
        if (part.variants.empty()) throw std::runtime_error(files[k] + ": no meshes");
        if (k == 0) {
            result = std::move(part);
            if (model->settings)
                for (LodVariant& v : result.variants) v.settings = *model->settings;
            continue;
        }
        // File k = one more level for every variant.
        for (size_t i = 0; i < result.variants.size(); ++i) {
            LodVariant& src = part.variants[std::min(i, part.variants.size() - 1)];
            if (!src.levels.empty()) result.variants[i].levels.push_back(src.levels.front());
        }
    }
    return result;
}

LodChainDesc lodChainOf(Renderer& renderer, LodVariant v, const std::string& name)
{
    const ModelSettings& s = v.settings;
    for (LodGeometry& g : v.levels)
        for (auto& m : g.materials)
            if (!m) m = renderer.createStandardMaterial();
    LodChainDesc c;
    c.name = name;
    // What cooking made of the settings; without a cooked copy (cooking is off) the same is made now.
    if (v.cooked && !v.cooked->generated.empty()) {
        for (const ModelLodLevelData& g : v.cooked->generated) v.levels.push_back({g.data, g.submeshes, v.levels.front().materials});
    } else if (v.levels.size() == 1 && v.levels[0].submeshes.size() <= 1) {
        for (int k = 1; k <= s.autoLods; ++k)
            c.simplify.push_back({.ratio = std::pow(s.lodRatio, float(k)), .maxError = s.lodMaxError * float(k), .faceted = s.lodFaceted});
    }
    c.impostor = s.impostor;
    c.cookedImpostor = v.cooked && v.cooked->impostor.valid() ? &v.cooked->impostor : nullptr;
    c.impostorSettings = impostorSettingsOf(s);
    c.levels = std::move(v.levels);
    c.maxLevels = c.impostor ? size_t(std::clamp(s.meshLevels, 1, 3)) : 4;
    for (int i = 0; i < 4; ++i) c.switches.push_back({.screenSize = i < 3 ? std::max(s.lodSwitches[i], 1e-4f) : 1e-4f});
    return c;
}

std::vector<InstanceLod> buildLodChain(Renderer& renderer, LodChainDesc desc)
{
    std::vector<InstanceLod> chain;
    if (desc.levels.empty()) return chain;
    // Simplify from the unoptimized level 0 (before optimize() reorders it).
    if (!desc.simplify.empty()) {
        const LodGeometry base = desc.levels.front(); // a copy: push_back below may reallocate
        for (const SimplifyOptions& options : desc.simplify) {
            if (desc.levels.size() >= desc.maxLevels) break;
            LodGeometry g;
            g.data = base.data.simplified(options);
            g.materials = base.materials;
            desc.levels.push_back(std::move(g));
        }
    }
    auto withSwitch = [&](InstanceLod l) {
        if (chain.size() < desc.switches.size()) {
            l.screenSize = desc.switches[chain.size()].screenSize;
            l.maxDistance = desc.switches[chain.size()].maxDistance;
        }
        return l;
    };
    for (size_t i = 0; i < desc.levels.size() && i < desc.maxLevels; ++i) {
        LodGeometry& g = desc.levels[i];
        g.data.optimize(); // vertex cache / fetch order: faster to draw, same shape
        InstanceLod l;
        l.mesh = Mesh::create(renderer, g.data, g.submeshes.size() > 1 ? g.submeshes : std::vector<Submesh>{},
                              desc.name + " LOD" + std::to_string(i));
        l.materials = g.materials;
        chain.push_back(withSwitch(std::move(l)));
    }
    std::shared_ptr<Impostor> impostor;
    if (desc.cookedImpostor) impostor = impostorFromCooked(renderer, *desc.cookedImpostor);
    if (!impostor && (desc.impostor || desc.cookedImpostor)) {
        const LodGeometry& g = desc.levels.front();
        impostor = desc.cacheImpostor
                       ? bakeImpostorCached(renderer, *chain.front().mesh, g.data, g.submeshes, chain.front().materials, desc.impostorSettings)
                       : Impostor::bake(renderer, *chain.front().mesh, chain.front().materials, desc.impostorSettings);
    }
    if (impostor) {
        InstanceLod l = impostor->lod();
        // The level keeps its impostor alive: one baked just now gets its
        // compressed atlases later (bakeImpostorCached), if it still exists.
        l.mesh = std::shared_ptr<Mesh>(impostor, impostor->mesh().get());
        chain.push_back(withSwitch(std::move(l)));
    }
    return chain;
}

std::shared_ptr<Impostor> impostorFromCooked(Renderer& renderer, const ModelImpostorData& data)
{
    auto [albedo, normal] = atlasesFromCooked(renderer, data, "cooked");
    if (!albedo || !normal) return nullptr;
    return Impostor::fromAtlases(renderer, std::move(albedo), std::move(normal),
                                 {data.centre, data.radius, data.frames, data.alphaCutoff, data.translucencyColor}, data.outline);
}

bool generateModelLods(ModelData& data, const Model& model, const ModelSettings& settings, std::string& error)
{
    if (!Engine::exists()) {
        error = "no renderer";
        return false;
    }
    Renderer& renderer = Engine::get().renderer();
    const LodModel lods = lodModelFrom(model);
    data.lods.clear();
    for (const LodVariant& v : lods.variants) {
        ModelVariantLods out;
        out.variant = v.name;
        const LodGeometry& base = v.levels.front();
        // Simplified levels, for variants authored with a single level.
        if (v.levels.size() == 1 && settings.autoLods > 0) {
            if (base.submeshes.size() > 1) {
                log::warnOnce("Model " + model.name + ": variant '" + v.name + "' has several materials: no automatic LODs (author them)");
            } else {
                for (int k = 1; k <= settings.autoLods; ++k) {
                    ModelLodLevelData level;
                    level.data = base.data.simplified({.ratio = std::pow(settings.lodRatio, float(k)),
                                                       .maxError = settings.lodMaxError * float(k),
                                                       .faceted = settings.lodFaceted});
                    level.data.optimize();
                    out.generated.push_back(std::move(level));
                }
            }
        }
        if (settings.impostor) {
            std::vector<std::shared_ptr<Material>> materials = base.materials;
            for (auto& m : materials)
                if (!m) m = renderer.createStandardMaterial();
            auto mesh = Mesh::create(renderer, base.data, base.submeshes.size() > 1 ? base.submeshes : std::vector<Submesh>{},
                                     model.name + " " + v.name + " (impostor bake)");
            const auto imp = Impostor::bake(renderer, *mesh, materials, impostorSettingsOf(settings));
            out.impostor = impostorData(renderer, *imp);
        }
        if (!out.generated.empty() || out.impostor.valid()) data.lods.push_back(std::move(out));
    }
    return true;
}

void registerModelLodGenerator()
{
    setModelLodGenerator(generateModelLods);
}

} // namespace ve
