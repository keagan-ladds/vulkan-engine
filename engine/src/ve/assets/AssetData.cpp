#include "ve/assets/AssetData.hpp"

#include "ve/assets/DataAsset.hpp"
#include "ve/scene/SceneSerializer.hpp"

#include <filesystem>
#include <map>
#include <utility>

namespace ve {

std::shared_ptr<const void> detail::assetData(const TypeInfo& type, const std::string& path)
{
    struct Made {
        std::shared_ptr<const Json> from;
        std::shared_ptr<void> data;
    };
    // (By the registration, not the C++ type: reloaded game code may have another layout for it.)
    static std::map<std::pair<const TypeInfo*, std::string>, Made> cache;
    if (!type.make) return nullptr;
    Made& made = cache[{&type, path}];
    static const auto kNothing = std::make_shared<const Json>();
    const std::shared_ptr<const Json> now = path.empty() ? kNothing : DataAssets::get(path);
    if (made.data && made.from == now) return made.data;
    made.from = now;
    made.data = type.make();
    SceneSerializer::applyFields(type, made.data.get(), *now);
    return made.data;
}

Json assetToJson(const TypeInfo& type, const void* object)
{
    Json j = SceneSerializer::serializeFields(type, object);
    j["version"] = 1;
    return j;
}

std::string assetStem(const std::string& path) { return std::filesystem::path(path).stem().string(); }

} // namespace ve
