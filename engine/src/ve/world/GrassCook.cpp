#include "ve/world/GrassCook.hpp"

#include "ve/core/BinaryIO.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/TerrainMaps.hpp"

#include <algorithm>
#include <cmath>

namespace ve {

namespace {
constexpr char kMagic[9] = "VEGRASSM";
constexpr float kSector = 256.0f;

uint64_t hashOf(const void* data, size_t size, uint64_t h) { return terrain_cook::hashBytes(data, size, h); }
template <class T>
uint64_t hashOf(const T& v, uint64_t h)
{
    return terrain_cook::hashBytes(&v, sizeof(T), h);
}
int floorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
} // namespace

namespace grass_cook {

bool Sector::write(const std::filesystem::path& file, const Sector& s, std::string* error)
{
    BinaryWriter w;
    w.put<uint64_t>(s.stamp);
    w.put<int32_t>(s.texels);
    w.putVector(s.rgba);
    return terrain_cook::writePacked(file, kMagic, kVersion, w.data(), error);
}

std::optional<Sector> Sector::read(const std::filesystem::path& file)
{
    const auto bytes = terrain_cook::readPacked(file, kMagic, kVersion);
    if (!bytes) return std::nullopt;
    BinaryReader r(*bytes);
    Sector s;
    s.stamp = r.get<uint64_t>();
    s.texels = r.get<int32_t>();
    s.rgba = r.getVector<uint8_t>();
    if (!r.ok() || s.texels <= 0 || s.texels > 4096 || s.rgba.size() != size_t(s.texels) * size_t(s.texels) * 4) return std::nullopt;
    return s;
}

} // namespace grass_cook

GrassMaskCook::GrassMaskCook(Inputs inputs) : m_in(std::move(inputs))
{
    static std::atomic<uint64_t> counter{0};
    m_uid = ++counter;
    if (m_in.texel > 0.0f) {
        const float n = kSector / m_in.texel;
        const int whole = int(std::lround(n));
        if (whole >= 1 && std::abs(n - float(whole)) < 1e-3f) m_texels = whole;
    }
    if (!m_in.terrain || !m_in.terrain->cookable()) m_texels = 0; // (stamps need the terrain's)
}

uint64_t GrassMaskCook::sectorStamp(int sx, int sz) const
{
    if (!usable()) return 0;
    const int64_t key = terrainTileKey(sx, sz);
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_stamps.find(key); it != m_stamps.end()) return it->second;
    }
    const glm::vec2 lo = m_in.origin + glm::vec2(float(sx), float(sz)) * kSector;
    // The mask reads slopes (a sample further) and the terrain's biome weights: a margin of a few metres.
    const float margin = 2.0f * m_in.texel + 4.0f;
    const glm::vec4 area(lo.x - margin, lo.y - margin, lo.x + kSector + margin, lo.y + kSector + margin);
    uint64_t h = hashOf(grass_cook::kVersion, hashOf(m_in.layerHash, 0x6A55u));
    h = hashOf(sx, hashOf(sz, hashOf(m_in.texel, h)));
    const uint64_t ground = m_in.terrain->areaStamp(area);
    h = hashOf(ground, h);
    if (m_in.maps) h = hashOf(m_in.maps->areaStamp(area), h);
    std::vector<uint64_t> ex;
    for (const auto& [b, eh] : m_in.exclusions)
        if (b.x <= area.z && b.z >= area.x && b.y <= area.w && b.w >= area.y) ex.push_back(eh);
    std::sort(ex.begin(), ex.end());
    if (!ex.empty()) h = hashOf(ex.data(), ex.size() * sizeof(uint64_t), h);
    if (ground == 0) h = 0;
    std::lock_guard lock(m_mutex);
    m_stamps[key] = h;
    return h;
}

std::shared_ptr<const grass_cook::Sector> GrassMaskCook::current(int sx, int sz) const
{
    const int64_t key = terrainTileKey(sx, sz);
    // The last sector this thread asked for: a bake asks per texel, on every worker, without the lock. (A sector
    // cooked meanwhile holds what the live mask gives, so "not current" may stay as it was.)
    struct Memo {
        uint64_t uid = 0;
        int64_t key = 0;
        std::shared_ptr<const grass_cook::Sector> sector;
    };
    thread_local Memo memo;
    if (memo.uid == m_uid && memo.key == key) return memo.sector;
    auto remember = [&](std::shared_ptr<const grass_cook::Sector> s) {
        memo = {m_uid, key, s};
        return s;
    };
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_current.find(key); it != m_current.end()) return remember(it->second);
    }
    std::shared_ptr<const grass_cook::Sector> s = m_in.cache->get(sx, sz);
    const uint64_t stamp = sectorStamp(sx, sz);
    if (!s || stamp == 0 || s->stamp != stamp || s->texels != m_texels) s = nullptr;
    std::lock_guard lock(m_mutex);
    return remember(m_current.try_emplace(key, s).first->second);
}

bool GrassMaskCook::sectorCurrent(int sx, int sz) const
{
    if (!usable()) return false;
    const auto s = m_in.cache->get(sx, sz);
    return s && s->texels == m_texels && s->stamp == sectorStamp(sx, sz) && s->stamp != 0;
}

glm::vec4 GrassMaskCook::mask(glm::vec2 p) const
{
    if (usable() && m_in.read) {
        const glm::vec2 u = (p - m_in.origin) / m_in.texel;
        const int ix = int(std::floor(u.x)), iz = int(std::floor(u.y));
        const int sx = floorDiv(ix, m_texels), sz = floorDiv(iz, m_texels);
        if (const auto s = current(sx, sz)) {
            const size_t k = (size_t(iz - sz * m_texels) * size_t(m_texels) + size_t(ix - sx * m_texels)) * 4;
            ++m_cookedTexels;
            return glm::vec4(float(s->rgba[k]), float(s->rgba[k + 1]), float(s->rgba[k + 2]), float(s->rgba[k + 3])) / 255.0f;
        }
    }
    ++m_liveTexels;
    return m_in.live(p);
}

bool GrassMaskCook::cookSector(int sx, int sz, std::string* error) const
{
    if (!usable()) {
        if (error) *error = "grass mask can't be cooked (no cook folder, or 256 m isn't a whole number of texels)";
        return false;
    }
    grass_cook::Sector s;
    s.stamp = sectorStamp(sx, sz);
    if (s.stamp == 0) {
        if (error) *error = "no stamp (the terrain isn't cookable)";
        return false;
    }
    s.texels = m_texels;
    s.rgba.resize(size_t(m_texels) * size_t(m_texels) * 4);
    const glm::vec2 lo = m_in.origin + glm::vec2(float(sx * m_texels), float(sz * m_texels)) * m_in.texel;
    for (int z = 0; z < m_texels; ++z)
        for (int x = 0; x < m_texels; ++x) {
            // Texel centres, as the bake samples them; the bytes it would make.
            const glm::vec4 m = glm::clamp(m_in.live(lo + (glm::vec2(float(x), float(z)) + 0.5f) * m_in.texel), 0.0f, 1.0f);
            const size_t k = (size_t(z) * size_t(m_texels) + size_t(x)) * 4;
            for (int c = 0; c < 4; ++c) s.rgba[k + size_t(c)] = uint8_t(std::lround(m[c] * 255.0f));
        }
    const auto keep = std::make_shared<const grass_cook::Sector>(s);
    if (!m_in.cache->put(sx, sz, std::move(s), error)) return false;
    std::lock_guard lock(m_mutex);
    m_current[terrainTileKey(sx, sz)] = keep;
    return true;
}

} // namespace ve
