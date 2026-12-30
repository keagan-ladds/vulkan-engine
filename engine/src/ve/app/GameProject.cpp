#include "ve/app/GameProject.hpp"

#include "ve/app/VideoSettings.hpp"
#include "ve/scene/Ids.hpp"

#include <glm/gtc/quaternion.hpp>

#include <fstream>
#include <algorithm>

namespace ve {

namespace fs = std::filesystem;

namespace {

constexpr int kFormat = 1;
constexpr const char* kModes[] = {"windowed", "borderless", "fullscreen"};

bool fail(std::string* error, std::string why)
{
    if (error) *error = std::move(why);
    return false;
}

// Through a temporary file: a crash or a full disk halfway doesn't damage the old one.
bool writeFile(const fs::path& path, const std::string& text, std::string* error)
{
    fs::path temporary = path;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary);
        out << text;
        out.flush();
        if (!out) return fail(error, "can't write " + path.string());
    }
    std::error_code ec;
    fs::rename(temporary, path, ec);
    if (ec) return fail(error, "can't write " + path.string() + ": " + ec.message());
    return true;
}

std::optional<Json> readJson(const fs::path& path, std::string* error)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        fail(error, "can't read " + path.string());
        return std::nullopt;
    }
    try {
        Json j = Json::parse(in);
        if (j.is_object()) return j;
        fail(error, path.string() + " isn't a project file");
    } catch (const std::exception& e) {
        fail(error, path.string() + " is damaged: " + e.what());
    }
    return std::nullopt;
}

// j[key] if it has the type of `value`, which stays otherwise.
template <class T>
void take(const Json& j, const char* key, T& value)
{
    if (auto it = j.find(key); it != j.end() && detail::jsonHolds<T>(*it)) value = it->get<T>();
}

} // namespace

std::optional<GameProject> GameProject::open(const fs::path& path, std::string* error)
{
    std::error_code ec;
    GameProject p;
    p.folder = fs::weakly_canonical(fs::absolute(path, ec), ec);
    if (fs::is_regular_file(p.folder, ec)) p.folder = p.folder.parent_path();
    if (!fs::exists(p.file(), ec)) {
        fail(error, "no " + std::string(kFileName) + " in " + p.folder.string());
        return std::nullopt;
    }
    const std::optional<Json> j = readJson(p.file(), error);
    if (!j) return std::nullopt;
    int version = kFormat;
    take(*j, "version", version);
    if (version > kFormat) {
        fail(error, p.file().string() + " was made by a newer version of the engine");
        return std::nullopt;
    }
    const fs::path folder = p.folder;
    p = fromJson(*j);
    p.folder = folder;
    return p;
}

GameProject GameProject::fromJson(const Json& j)
{
    GameProject p;
    take(j, "name", p.name);
    take(j, "startScene", p.startScene);
    take(j, "effects", p.effects);
    if (std::string code; take(j, "code", code), !code.empty()) {
        // (Inside the project: it is searched for sources, and new components are written there.)
        const fs::path inside = fs::path(code).lexically_normal();
        if (!inside.has_root_path() && *inside.begin() != ".." && inside != ".") p.codeFolder = inside.generic_string();
    }
    if (auto w = j.find("window"); w != j.end() && w->is_object()) {
        take(*w, "width", p.width);
        take(*w, "height", p.height);
        std::string mode;
        take(*w, "mode", mode);
        for (int i = 0; i < 3; ++i)
            if (mode == kModes[i]) p.windowMode = WindowMode(i);
    }
    if (auto e = j.find("passes"); e != j.end() && e->is_object())
        for (const auto& [name, on] : e->items())
            if (on.is_boolean()) p.passes[name] = on.get<bool>();
    if (auto r = j.find("renderer"); r != j.end()) rendererFromJson(*r, p.renderer);
    if (p.width <= 0 || p.height <= 0) {
        p.width = p.height = 0;
    } else {
        p.width = std::clamp(p.width, 320, 16384);
        p.height = std::clamp(p.height, 180, 16384);
    }
    return p;
}

Json GameProject::toJson() const
{
    Json j = {{"version", kFormat}, {"name", name}, {"startScene", startScene}, {"effects", effects},
              {"window", {{"width", width}, {"height", height}, {"mode", kModes[int(windowMode)]}}},
              {"passes", Json(passes)}, {"renderer", rendererToJson(renderer)}};
    if (codeFolder != GameProject().codeFolder) j["code"] = codeFolder;
    return j;
}

bool GameProject::save(std::string* error) const
{
    // On top of what is there: settings of a newer version survive.
    Json j = Json::object();
    std::error_code ec;
    if (fs::exists(file(), ec)) {
        const std::optional<Json> old = readJson(file(), error);
        if (!old) return false;
        j = *old;
    }
    const Json settings = toJson();
    for (const auto& [key, value] : settings.items()) {
        if (!value.is_object() || !j[key].is_object()) j[key] = value;
        else j[key].update(value);
    }
    return writeFile(file(), j.dump(2) + "\n", error);
}

std::optional<GameProject> GameProject::create(const fs::path& folder, const std::string& name, std::string* error)
{
    std::error_code ec;
    GameProject p;
    p.folder = fs::weakly_canonical(fs::absolute(folder, ec), ec);
    p.name = name;
    if (name.find_first_not_of(" \t") == std::string::npos) {
        fail(error, "the game needs a name");
        return std::nullopt;
    }
    if (fs::exists(p.folder, ec) && (!fs::is_directory(p.folder, ec) || !fs::is_empty(p.folder, ec))) {
        fail(error, p.folder.string() + " isn't empty");
        return std::nullopt;
    }
    for (const char* sub : {"assets/scenes", "assets/models", "assets/textures", "assets/materials", "assets/prefabs", "assets/audio", "code", "shaders"}) {
        fs::create_directories(p.folder / sub, ec);
        if (ec) {
            fail(error, "can't make " + (p.folder / sub).string() + ": " + ec.message());
            return std::nullopt;
        }
    }
    if (!writeFile(p.assets() / p.startScene, starterScene().dump(2) + "\n", error)) return std::nullopt;
    if (!writeFile(p.folder / ".gitignore", "# Made by the editor, for this computer\n.ve/\n.vscode/\nbuilds/\n", error)) return std::nullopt;
    if (!p.save(error)) return std::nullopt; // (last: a folder without it isn't a project)
    return p;
}

EngineConfig GameProject::config() const
{
    EngineConfig c;
    c.title = name;
    c.width = width;
    c.height = height;
    c.windowMode = windowMode;
    c.renderer = renderer;
    c.assetPaths = {assets()};
    c.shaderPaths = {generated() / "shaders"};
    c.cookCache = generated() / "cooked";
    c.mountArchives = false; // (nothing is packaged here)
    return c;
}

Json GameProject::starterScene()
{
    auto object = [](const char* name, glm::vec3 at, glm::quat turn, Json components) {
        return Json{{"id", idToHex(newObjectId())}, {"type", "GameObject"}, {"name", name}, {"position", detail::vecToJson(at)},
                    {"rotation", {turn.x, turn.y, turn.z, turn.w}}, {"components", std::move(components)}};
    };
    const glm::quat none(1.0f, 0.0f, 0.0f, 0.0f);
    auto euler = [](float pitch, float yaw) {
        return glm::angleAxis(glm::radians(yaw), glm::vec3(0, 1, 0)) * glm::angleAxis(glm::radians(pitch), glm::vec3(1, 0, 0));
    };
    Json objects = Json::array();
    objects.push_back(object("Sun", {0.0f, 10.0f, 0.0f}, euler(-38.0f, 35.0f), Json::array({{{"type", "DirectionalLight"}}})));
    objects.push_back(object("Environment", {0.0f, 0.0f, 0.0f}, none, Json::array())); // the scene's sky, clouds, fog and picture (effects module)
    objects.back()["type"] = "SceneEnvironment";
    objects.push_back(object("Camera", {0.0f, 2.2f, 7.0f}, euler(-10.0f, 0.0f), Json::array({{{"type", "Camera"}}})));
    // A 100 m plane whose collider is a box with its top at the ground.
    objects.push_back(object("Ground", {0.0f, 0.0f, 0.0f}, none,
                             Json::array({{{"type", "PrimitiveRenderer"},
                                           {"fields", {{"shape", 3}, {"size", {100.0f, 1.0f, 100.0f}}, {"color", {0.13f, 0.15f, 0.11f, 1.0f}}, {"roughness", 0.95f}, {"static", true}}}},
                                          {{"type", "Rigidbody"},
                                           {"fields", {{"type", 0}, {"shape", 1}, {"shapeSize", {100.0f, 1.0f, 100.0f}}, {"shapeOffset", {0.0f, -0.5f, 0.0f}}}}}})));
    objects.push_back(object("Crate", {0.0f, 2.0f, 0.0f}, euler(12.0f, 25.0f),
                             Json::array({{{"type", "PrimitiveRenderer"},
                                           {"fields", {{"shape", 0}, {"size", {1.0f, 1.0f, 1.0f}}, {"color", {0.33f, 0.15f, 0.045f, 1.0f}}, {"roughness", 0.8f}}}},
                                          {{"type", "Rigidbody"}, {"fields", {{"type", 2}, {"shape", 1}, {"shapeSize", {1.0f, 1.0f, 1.0f}}}}}})));
    return Json{{"version", 1}, {"objects", std::move(objects)}};
}

} // namespace ve
