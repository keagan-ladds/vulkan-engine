#include "Settings.hpp"

#include <ve/app/GameProject.hpp>
#include <ve/core/Env.hpp>

#include <SDL.h>

#include <algorithm>
#include <fstream>

namespace veditor {

namespace fs = std::filesystem;

namespace {

std::vector<fs::path> readRecent()
{
    std::vector<fs::path> out;
    std::ifstream in(settingsFolder() / "recent.json");
    if (!in) return out;
    try {
        const ve::Json j = ve::Json::parse(in);
        for (const ve::Json& p : j.at("projects")) out.push_back(fs::path(p.get<std::string>()));
    } catch (const std::exception&) {
        out.clear(); // (damaged: start again)
    }
    return out;
}

void writeRecent(const std::vector<fs::path>& projects)
{
    ve::Json list = ve::Json::array();
    for (const fs::path& p : projects) list.push_back(p.generic_string());
    std::error_code ec;
    fs::create_directories(settingsFolder(), ec);
    std::ofstream(settingsFolder() / "recent.json") << ve::Json{{"projects", std::move(list)}}.dump(2) << '\n';
}

} // namespace

fs::path settingsFolder()
{
    if (const auto dir = ve::env::get("VEDITOR_SETTINGS_DIR"); dir && !dir->empty()) return fs::path(std::string(*dir));
    fs::path folder = fs::current_path();
    if (char* pref = SDL_GetPrefPath("vulkan-engine", "editor")) {
        folder = pref;
        SDL_free(pref);
    }
    return folder;
}

std::vector<fs::path> recentProjects()
{
    std::vector<fs::path> list = readRecent();
    std::erase_if(list, [](const fs::path& p) {
        std::error_code ec;
        return !fs::exists(p / ve::GameProject::kFileName, ec);
    });
    return list;
}

void rememberProject(const fs::path& folder)
{
    std::vector<fs::path> list = readRecent();
    std::erase(list, folder);
    list.insert(list.begin(), folder);
    if (list.size() > 12) list.resize(12);
    writeRecent(list);
}

void forgetProject(const fs::path& folder)
{
    std::vector<fs::path> list = readRecent();
    std::erase(list, folder);
    writeRecent(list);
}

bool agentsAllowed()
{
    if (const auto set = ve::env::get("VEDITOR_MCP"); set && !set->empty()) return *set != "0";
    std::ifstream in(settingsFolder() / "agents.json");
    const ve::Json j = in ? ve::Json::parse(in, nullptr, false) : ve::Json();
    return j.is_object() && j.value("allowed", ve::Json()) == true;
}

bool allowAgents(bool allow)
{
    std::error_code ec;
    fs::create_directories(settingsFolder(), ec);
    std::ofstream out(settingsFolder() / "agents.json");
    out << ve::Json{{"allowed", allow}}.dump(2) << '\n';
    out.close();
    return out.good();
}

} // namespace veditor
