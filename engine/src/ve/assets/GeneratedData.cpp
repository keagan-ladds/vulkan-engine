#include "ve/assets/GeneratedData.hpp"

#include "ve/core/FileSystem.hpp"
#include "ve/core/Log.hpp"

#include <fstream>

namespace ve {

namespace {
std::vector<GeneratedData>& registry()
{
    static std::vector<GeneratedData> blocks;
    return blocks;
}
} // namespace

void registerGeneratedData(GeneratedData data)
{
    for (GeneratedData& d : registry()) {
        if (d.name == data.name) {
            d = std::move(data);
            return;
        }
    }
    registry().push_back(std::move(data));
}

const std::vector<GeneratedData>& generatedData()
{
    return registry();
}

const GeneratedData* findGeneratedData(std::string_view name)
{
    for (const GeneratedData& d : registry())
        if (d.name == name) return &d;
    return nullptr;
}

std::filesystem::path generatedDataPath(const std::filesystem::path& cacheDir, std::string_view name)
{
    return cacheDir / "generated" / (std::string(name) + ".bin");
}

bool generatedDataCooked(const std::filesystem::path& cacheDir, const GeneratedData& data)
{
    std::error_code ec;
    const auto size = std::filesystem::file_size(generatedDataPath(cacheDir, data.name), ec);
    return !ec && size == data.bytes;
}

std::vector<uint8_t> cookGeneratedData(const std::filesystem::path& cacheDir, const GeneratedData& data)
{
    std::vector<uint8_t> bytes = data.generate ? data.generate() : std::vector<uint8_t>{};
    if (bytes.size() != data.bytes) {
        log::error("Generated data '{}': the generator returned {} bytes, {} were registered", data.name, bytes.size(), data.bytes);
        return {};
    }
    if (cacheDir.empty()) return bytes;
    // Written beside its final name and renamed, so a run that is killed half way leaves no short file.
    const std::filesystem::path file = generatedDataPath(cacheDir, data.name);
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    {
        std::ofstream out(temporary, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        if (!out) ec = std::make_error_code(std::errc::io_error);
    }
    if (!ec) std::filesystem::rename(temporary, file, ec);
    if (ec) log::warn("Generated data '{}': can't write {} ({})", data.name, file.string(), ec.message());
    return bytes;
}

std::vector<uint8_t> loadGeneratedData(const std::filesystem::path& cacheDir, std::string_view name, bool* computed)
{
    if (computed) *computed = false;
    const GeneratedData* data = findGeneratedData(name);
    if (!data) {
        log::error("Generated data '{}' isn't registered (ve::registerGeneratedData)", name);
        return {};
    }
    if (!cacheDir.empty()) {
        // (Through the virtual file system: a packaged game's cache is inside its archive.)
        if (auto cached = vfs::read(generatedDataPath(cacheDir, name)); cached && cached->size() == data->bytes)
            return std::move(*cached);
    }
    if (computed) *computed = true;
    return cookGeneratedData(cacheDir, *data);
}

} // namespace ve
