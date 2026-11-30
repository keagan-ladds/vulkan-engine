#include "ve/world/FoliageCook.hpp"

#include "ve/core/BinaryIO.hpp"

namespace ve::foliage_cook {

namespace {
constexpr char kMagic[9] = "VEFOLIAG";
} // namespace

const Cell* Sector::find(uint64_t layer, int cx, int cz) const
{
    for (const Cell& c : cells)
        if (c.layer == layer && c.cx == cx && c.cz == cz) return &c;
    return nullptr;
}

bool Sector::write(const std::filesystem::path& file, const Sector& s, std::string* error)
{
    BinaryWriter w;
    w.put<uint32_t>(uint32_t(s.cells.size()));
    for (const Cell& c : s.cells) {
        w.put<uint64_t>(c.layer);
        w.put<int32_t>(c.cx);
        w.put<int32_t>(c.cz);
        w.put<uint64_t>(c.stamp);
        w.put<uint32_t>(uint32_t(c.instances.size()));
        // Field by field (no padding bytes in the file).
        for (const Instance& i : c.instances) {
            w.put<int32_t>(i.gx);
            w.put<int32_t>(i.gz);
            w.put<uint32_t>(i.variant);
            w.put<glm::vec3>(i.position);
            w.put<glm::vec4>(glm::vec4(i.rotation.x, i.rotation.y, i.rotation.z, i.rotation.w));
            w.put<float>(i.scale);
            w.put<float>(i.tint);
        }
    }
    return terrain_cook::writePacked(file, kMagic, kVersion, w.data(), error);
}

std::optional<Sector> Sector::read(const std::filesystem::path& file)
{
    const auto bytes = terrain_cook::readPacked(file, kMagic, kVersion);
    if (!bytes) return std::nullopt;
    BinaryReader r(*bytes);
    Sector s;
    const uint32_t count = r.get<uint32_t>();
    if (count > (1u << 20)) return std::nullopt;
    s.cells.reserve(count);
    for (uint32_t k = 0; k < count && r.ok(); ++k) {
        Cell c;
        c.layer = r.get<uint64_t>();
        c.cx = r.get<int32_t>();
        c.cz = r.get<int32_t>();
        c.stamp = r.get<uint64_t>();
        const uint32_t n = r.get<uint32_t>();
        if (n > (1u << 24)) return std::nullopt;
        c.instances.resize(n);
        for (Instance& i : c.instances) {
            i.gx = r.get<int32_t>();
            i.gz = r.get<int32_t>();
            i.variant = r.get<uint32_t>();
            i.position = r.get<glm::vec3>();
            const glm::vec4 q = r.get<glm::vec4>();
            i.rotation = glm::quat(q.w, q.x, q.y, q.z);
            i.scale = r.get<float>();
            i.tint = r.get<float>();
        }
        s.cells.push_back(std::move(c));
    }
    if (!r.ok()) return std::nullopt;
    return s;
}

} // namespace ve::foliage_cook
