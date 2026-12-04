#include "ve/nav/NavCook.hpp"

#include "ve/core/BinaryIO.hpp"

namespace ve::nav_cook {

namespace {
constexpr char kMagic[9] = "VENAVSEC";
} // namespace

const Tile* Sector::find(int tx, int tz, uint64_t input) const
{
    for (const Tile& t : tiles)
        if (t.tx == tx && t.tz == tz && t.input == input) return &t;
    return nullptr;
}

bool Sector::write(const std::filesystem::path& file, const Sector& s, std::string* error)
{
    BinaryWriter w;
    w.put<uint32_t>(uint32_t(s.tiles.size()));
    for (const Tile& t : s.tiles) {
        w.put<int32_t>(t.tx);
        w.put<int32_t>(t.tz);
        w.put<uint64_t>(t.input);
        w.putVector(t.data);
    }
    return terrain_cook::writePacked(file, kMagic, kVersion, w.data(), error);
}

std::optional<Sector> Sector::read(const std::filesystem::path& file)
{
    const auto bytes = terrain_cook::readPacked(file, kMagic, kVersion);
    if (!bytes) return std::nullopt;
    BinaryReader r(*bytes);
    Sector s;
    const uint32_t n = r.get<uint32_t>();
    if (n > 65536) return std::nullopt;
    for (uint32_t i = 0; i < n && r.ok(); ++i) {
        Tile t;
        t.tx = r.get<int32_t>();
        t.tz = r.get<int32_t>();
        t.input = r.get<uint64_t>();
        t.data = r.getVector<uint8_t>();
        s.tiles.push_back(std::move(t));
    }
    if (!r.ok()) return std::nullopt;
    return s;
}

} // namespace ve::nav_cook
