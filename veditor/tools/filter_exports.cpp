// Writes the export list of ve.dll (veditor/CMakeLists.txt).
//
//   filter_exports <all.def> <out.def>
//
// `cmake -E __create_def` lists every symbol in the engine's object files:
// about 83,000, most of them template instances, and a DLL can hold 65,535.
// Game code needs the functions and data of ve::, vfx:: and ImGui, plus SDL's
// C functions, and the stb image functions (the World Builder window reads and writes images): the rest is dropped. So nothing in the engine's headers has to be marked
// for export; a new function is there after the next build.

#include <cstdio>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

bool startsWith(std::string_view s, std::string_view with) { return s.substr(0, with.size()) == with; }
bool endsWith(std::string_view s, std::string_view with) { return s.size() >= with.size() && s.substr(s.size() - with.size()) == with; }

// Whether a symbol (decorated the MSVC way) belongs in the list.
bool wanted(std::string_view name, const std::set<std::string>& sdlPublic)
{
    // SDL's public functions are the ones with a "_REAL" behind them (its dynamic API).
    if (startsWith(name, "SDL_")) return sdlPublic.count(std::string(name)) > 0;
    if (startsWith(name, "stbi_")) return true;
    if (!startsWith(name, "?")) return false;
    // Templates (made again where they're used), deleting destructors (part of the
    // vtable), anonymous namespaces and lambdas.
    if (startsWith(name, "??$") || startsWith(name, "??_G") || startsWith(name, "??_E")) return false;
    if (name.find("?A0x") != std::string_view::npos || name.find("<lambda") != std::string_view::npos) return false;
    const size_t end = name.find("@@");
    if (end == std::string_view::npos) return false;
    const std::string_view scope = name.substr(1, end - 1); // "drawLabels@debug@ve"
    if (scope.find("?$") != std::string_view::npos) return false; // a template's member
    if (endsWith(scope, "@ve") || endsWith(scope, "@vfx") || endsWith(scope, "@ImGui")) return true;
    for (size_t i = 0; i + 2 < scope.size(); ++i) // ImGuiIO, ImDrawList, ImVec2...
        if (scope[i] == 'I' && scope[i + 1] == 'm' && scope[i + 2] >= 'A' && scope[i + 2] <= 'Z' && (i == 0 || scope[i - 1] == '@' || scope[i - 1] == '0' || scope[i - 1] == '1')) return true;
    return false;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 3) {
        std::cerr << "usage: filter_exports <all.def> <out.def>\n";
        return 1;
    }
    std::ifstream in(argv[1]);
    std::ofstream out(argv[2]);
    if (!in || !out) {
        std::cerr << "filter_exports: can't open " << (in ? argv[2] : argv[1]) << '\n';
        return 1;
    }
    std::vector<std::pair<std::string, std::string>> lines; // name, line
    std::set<std::string> sdlPublic;
    std::string line;
    while (std::getline(in, line)) {
        const size_t from = line.find_first_not_of(" \t\"");
        if (from == std::string::npos) continue;
        const size_t to = line.find_first_of(" \t\"\r", from);
        const std::string name = line.substr(from, to == std::string::npos ? std::string::npos : to - from);
        if (startsWith(name, "SDL_") && endsWith(name, "_REAL")) sdlPublic.insert(name.substr(0, name.size() - 5));
        lines.emplace_back(name, line);
    }
    in.close();
    out << "EXPORTS\n";
    size_t count = 0;
    for (const auto& [name, text] : lines) {
        if (!wanted(name, sdlPublic)) continue;
        out << text << '\n';
        ++count;
    }
    std::remove(argv[1]); // (cmake -E __create_def adds nothing to a list that exists)
    std::cout << "ve.dll: " << count << " exports\n";
    return count > 0 && count < 65535 ? 0 : 1;
}
