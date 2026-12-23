#include "ve/world/ProbeCook.hpp"

#include "ve/core/BinaryIO.hpp"
#include "ve/core/Log.hpp"
#include "ve/world/TerrainCook.hpp"

#include <cstdio>
#include <vector>

namespace ve::probe_cook {

namespace {

constexpr char kMagic[9] = "VEPROBE_";

/// Values regrouped so that like bytes lie together (channel by channel, low
/// bytes then high bytes), which compresses to about half of what the texels
/// as they are do.
template <class T>
std::vector<uint8_t> regroup(const std::vector<T>& texels)
{
    std::vector<uint8_t> out;
    out.reserve(texels.size() * sizeof(T));
    for (size_t channel = 0; channel < 4; ++channel)
        for (size_t byte = 0; byte < sizeof(T); ++byte)
            for (size_t i = channel; i < texels.size(); i += 4) out.push_back(uint8_t(texels[i] >> (8 * byte)));
    return out;
}

template <class T>
std::vector<T> ungroup(const std::vector<uint8_t>& bytes)
{
    std::vector<T> out(bytes.size() / sizeof(T));
    size_t at = 0;
    for (size_t channel = 0; channel < 4; ++channel)
        for (size_t byte = 0; byte < sizeof(T); ++byte)
            for (size_t i = channel; i < out.size(); i += 4) out[i] = T(out[i] | (T(bytes[at++]) << (8 * byte)));
    return out;
}

} // namespace

std::filesystem::path file(const std::filesystem::path& cacheDir, uint64_t cookId)
{
    char name[32];
    std::snprintf(name, sizeof(name), "%016llx.veprobe", static_cast<unsigned long long>(cookId));
    return cacheDir / "world" / "probes" / name;
}

bool write(const std::filesystem::path& file, const ReflectionProbeCube& cube, std::string* error)
{
    if (!cube.valid()) {
        if (error) *error = "the cube is not complete";
        return false;
    }
    BinaryWriter w;
    w.put(cube.surroundings);
    w.put(cube.box.center);
    w.put(cube.box.halfExtents);
    w.put(cube.box.capture);
    for (const glm::vec3& axis : cube.box.axes) w.put(axis);
    w.put(cube.faceSize);
    w.putVector(regroup(cube.emissive));
    w.putVector(regroup(cube.normal));
    w.putVector(regroup(cube.albedo));
    return terrain_cook::writePacked(file, kMagic, kVersion, w.data(), error);
}

std::optional<ReflectionProbeCube> read(const std::filesystem::path& file)
{
    const auto bytes = terrain_cook::readPacked(file, kMagic, kVersion);
    if (!bytes) return std::nullopt;
    BinaryReader r(*bytes);
    ReflectionProbeCube cube;
    cube.surroundings = r.get<uint64_t>();
    cube.box.center = r.get<glm::vec3>();
    cube.box.halfExtents = r.get<glm::vec3>();
    cube.box.capture = r.get<glm::vec3>();
    for (glm::vec3& axis : cube.box.axes) axis = r.get<glm::vec3>();
    cube.faceSize = r.get<uint32_t>();
    cube.emissive = ungroup<uint16_t>(r.getVector<uint8_t>());
    cube.normal = ungroup<uint16_t>(r.getVector<uint8_t>());
    cube.albedo = ungroup<uint8_t>(r.getVector<uint8_t>());
    if (!r.ok() || cube.faceSize > 1024 || !cube.valid()) return std::nullopt;
    return cube;
}

ReflectionProbeStore store(const AssetManager::CookOptions& options)
{
    ReflectionProbeStore s;
    if (options.cacheDir.empty()) return s;
    if (options.useCooked) s.load = [dir = options.cacheDir](uint64_t id) { return read(file(dir, id)); };
    if (options.cookOnDemand)
        s.save = [dir = options.cacheDir](uint64_t id, const ReflectionProbeCube& cube) {
            std::string error;
            const std::filesystem::path path = file(dir, id);
            if (write(path, cube, &error)) log::info("Reflection probe: captured and kept {} ({} texels a face)", path.filename().string(), cube.faceSize);
            else log::warn("Reflection probe: can't write {}: {}", path.string(), error);
        };
    return s;
}

} // namespace ve::probe_cook
