#include "CodeBuild.hpp"

#include <ve/core/Log.hpp>

#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <thread>

// The engine build this editor belongs to (veditor/CMakeLists.txt).
#ifndef VE_SDK_BUILD_DIR
#define VE_SDK_BUILD_DIR ""
#define VE_SDK_CONFIG ""
#define VE_SDK_VULKAN ""
#define VE_SDK_PROGRAM_DIR ""
#endif

namespace veditor {

namespace fs = std::filesystem;
using ve::Json;

namespace {

std::string slashes(const fs::path& p) { return p.generic_string(); }

std::string readText(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

// Leaves the file (and its time: CMake looks at it) alone when nothing changes.
void writeIfDifferent(const fs::path& path, const std::string& text)
{
    if (readText(path) == text) return;
    std::ofstream(path, std::ios::binary) << text;
}

bool isSource(const fs::path& p)
{
    const std::string e = p.extension().string();
    return e == ".cpp" || e == ".cc" || e == ".cxx";
}
bool isHeader(const fs::path& p)
{
    const std::string e = p.extension().string();
    return e == ".hpp" || e == ".h" || e == ".inl";
}
bool isShader(const fs::path& p)
{
    const std::string e = p.extension().string();
    return e == ".vert" || e == ".frag" || e == ".comp" || e == ".tesc" || e == ".tese";
}

template <class Keep>
std::vector<fs::path> filesIn(const fs::path& folder, Keep&& keep)
{
    std::vector<fs::path> out;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(folder, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec) && keep(it->path())) out.push_back(it->path());
    std::sort(out.begin(), out.end());
    return out;
}

// The engine DLL's identity: a module built against another one isn't loaded.
std::string engineStamp()
{
    std::error_code ec;
    const fs::path dll = fs::path(VE_SDK_PROGRAM_DIR) / "ve.dll";
    return std::to_string(fs::file_size(dll, ec)) + "-" + std::to_string(fs::last_write_time(dll, ec).time_since_epoch().count());
}

const char* const kCMakeLists = R"(# Written by the editor: changes are lost. The game's code is in ../../code.
cmake_minimum_required(VERSION 3.26)
include(${CMAKE_CURRENT_LIST_DIR}/project.cmake) # VE_GAME_*, VE_SDK_*
project(${VE_GAME_TARGET} LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
option(VE_PACKAGE "Build the program to ship instead of the editor's DLL" OFF)
if(VE_SDK_CONFIG STREQUAL "Debug")
    set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDebugDLL)
else()
    set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
endif()
# The engine's libraries are in the configuration the editor was built in.
string(TOUPPER "${CMAKE_BUILD_TYPE}" _config)
set(CMAKE_MAP_IMPORTED_CONFIG_${_config} "${VE_SDK_CONFIG};") # (";": else the one without a configuration, Vulkan's)
if(NOT VE_PACKAGE)
    # Game code isn't optimised, so it debugs well; the engine it calls is.
    set(CMAKE_CXX_FLAGS_GAMEDEV "/Od /Z7")
    set(CMAKE_SHARED_LINKER_FLAGS_GAMEDEV "/DEBUG /INCREMENTAL:NO")
endif()
# (The last one found is remembered: another checkout's engine, if its editor had the project open before.)
unset(VulkanEngine_DIR CACHE)
find_package(VulkanEngine CONFIG REQUIRED PATHS "${VE_SDK_BUILD_DIR}" NO_DEFAULT_PATH)
add_compile_options(/bigobj)

if(VE_PACKAGE)
    # One optimised program: the game's code and the engine's static libraries.
    add_executable(game ${VE_GAME_SOURCES} ${CMAKE_CURRENT_LIST_DIR}/main.cpp)
    set_target_properties(game PROPERTIES OUTPUT_NAME "${VE_GAME_TARGET}")
    if(VE_GAME_SHADERS)
        ve_setup_game(game SHADERS ${VE_GAME_SHADERS})
    else()
        ve_setup_game(game)
    endif()
    target_link_options(game PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
    # What it needs beside Windows and the graphics driver: the C++ runtime, and DLSS when the engine has it.
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP ON)
    set(CMAKE_INSTALL_UCRT_LIBRARIES OFF)
    include(InstallRequiredSystemLibraries)
    set(_runtime "")
    foreach(_dll ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS})
        if(_dll MATCHES "(msvcp140|msvcp140_atomic_wait|vcruntime140|vcruntime140_1)\\.dll$")
            list(APPEND _runtime "${_dll}")
        endif()
    endforeach()
    file(GLOB _dlss "${VE_SDK_BUILD_DIR}/bin/nvngx_*.dll")
    file(COPY ${_runtime} ${_dlss} DESTINATION "${VE_OUTPUT_DIR}")
else()
    set(VE_SHADER_OUTPUT_DIR ${VE_GAME_SHADER_DIR})
    if(VE_GAME_SOURCES)
        add_library(game SHARED ${VE_GAME_SOURCES})
        foreach(_lib ve::ve_engine ve::ve_effects)
            target_include_directories(game SYSTEM PRIVATE
                $<TARGET_PROPERTY:${_lib},INTERFACE_INCLUDE_DIRECTORIES> $<TARGET_PROPERTY:${_lib},INTERFACE_SYSTEM_INCLUDE_DIRECTORIES>)
            target_compile_definitions(game PRIVATE $<TARGET_PROPERTY:${_lib},INTERFACE_COMPILE_DEFINITIONS>)
            target_compile_options(game PRIVATE $<TARGET_PROPERTY:${_lib},INTERFACE_COMPILE_OPTIONS>)
        endforeach()
        target_link_libraries(game PRIVATE "${VE_SDK_PROGRAM_DIR}/ve.lib" Vulkan::Vulkan)
        target_link_options(game PRIVATE /PDBALTPATH:game.pdb) # found next to the DLL, wherever it's copied
        # A new .pdb for every build. Updating the old one keeps its id, and a debugger that has the build
        # before loaded then takes the new one for it: no breakpoints after a reload.
        add_custom_command(TARGET game PRE_LINK COMMAND ${CMAKE_COMMAND} -E rm -f $<TARGET_PDB_FILE:game> VERBATIM)
        ve_set_warnings(game)
    else()
        add_custom_target(game ALL)
    endif()
    if(VE_GAME_SHADERS)
        # (Which variants a shader has is read from its markers, by CMake: an edit may add one.)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${VE_GAME_SHADERS})
        ve_compile_shaders(game SOURCES ${VE_GAME_SHADERS} INCLUDE_DIRS ${VE_ENGINE_SHADER_INCLUDE} ${VE_EFFECTS_SHADER_INCLUDE})
    endif()
endif()
if(VE_GAME_SOURCES)
    target_include_directories(game PRIVATE ${VE_GAME_CODE_DIR})
    target_precompile_headers(game PRIVATE <ve/ve.hpp>)
endif()
)";

} // namespace

std::vector<BuildMessage> parseBuildOutput(const std::string& output, const fs::path& base)
{
    static const std::regex compiler(R"(^\s*(.+?)\((\d+)(?:,\d+)?\)\s*:\s*(?:fatal )?(error|warning)\s+([A-Z]+\d+)\s*:\s*(.*)$)");
    static const std::regex linker(R"(^\s*(?:(.*?)\s*:\s*)?(?:fatal )?(error|warning)\s+(LNK\d+|RC\d+|D\d+)\s*:\s*(.*)$)");
    static const std::regex shader(R"(^\s*((?:[A-Za-z]:)?[^:]+):(\d+):\s*(error|warning):\s*(.*)$)");
    static const std::regex cmake(R"(^CMake (Error|Warning)(?: at (.+?):(\d+))?.*$)");
    std::vector<BuildMessage> out;
    std::set<std::string> seen;
    std::istringstream lines(output);
    std::string line;
    while (std::getline(lines, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.size() > 2000) line.resize(2000); // (std::regex recurses)
        std::smatch m;
        BuildMessage msg;
        if (std::regex_match(line, m, compiler)) {
            msg = {m[3] == "error", fs::path(m[1].str()), std::stoi(m[2]), m[4], m[5]};
        } else if (std::regex_match(line, m, linker)) {
            msg = {m[2] == "error", {}, 0, m[3], m[4]};
        } else if (std::regex_match(line, m, shader)) {
            msg = {m[3] == "error", fs::path(m[1].str()), std::stoi(m[2]), "", m[4]};
        } else if (std::regex_match(line, m, cmake)) {
            msg = {m[1] == "Error", {}, 0, "CMake", ""};
            // (Its text follows, indented.)
            std::string text;
            while (msg.text.size() < 400 && std::getline(lines, text) && (text.empty() || text[0] == ' ' || text[0] == '\r')) {
                const size_t from = text.find_first_not_of(" \r");
                if (from != std::string::npos) msg.text += (msg.text.empty() ? "" : " ") + text.substr(from, text.find_last_not_of(" \r") - from + 1);
            }
        } else {
            continue;
        }
        if (!msg.file.empty() && msg.file.is_relative()) msg.file = (base / msg.file).lexically_normal();
        if (seen.insert(slashes(msg.file) + std::to_string(msg.line) + msg.code + msg.text).second) out.push_back(std::move(msg));
    }
    std::stable_sort(out.begin(), out.end(), [](const BuildMessage& a, const BuildMessage& b) { return a.error && !b.error; });
    return out;
}

Toolchain findToolchain(const fs::path& work)
{
    Toolchain t;
#ifdef _WIN32
    const char* programs = std::getenv("ProgramFiles(x86)");
    const fs::path vswhere = fs::path(programs ? programs : "C:/Program Files (x86)") / "Microsoft Visual Studio/Installer/vswhere.exe";
    auto run = [](const fs::path& program, const std::vector<std::string>& arguments) {
        ve::Process p;
        std::string text;
        if (!p.start(program, arguments, {.workingDirectory = {}, .environment = {}, .captureOutput = true, .showWindow = false})) return text;
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (p.running() && std::chrono::steady_clock::now() < limit) {
            text += p.takeOutput();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return text + p.takeOutput();
    };
    std::string folder = run(vswhere, {"-latest", "-prerelease", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                                       "-property", "installationPath", "-utf8"});
    folder = folder.substr(0, folder.find_first_of("\r\n"));
    if (folder.empty()) {
        t.error = "Building code needs Visual Studio or its Build Tools, with \"Desktop development with C++\" installed.";
        return t;
    }
    const fs::path vs = folder, tools = vs / "Common7/IDE/CommonExtensions/Microsoft/CMake";
    t.cmake = tools / "CMake/bin/cmake.exe";
    t.ninja = tools / "Ninja/ninja.exe";
    std::error_code ec;
    if (!fs::exists(t.cmake, ec) || !fs::exists(t.ninja, ec)) {
        t.error = "Visual Studio's \"C++ CMake tools for Windows\" aren't installed. Add them in the Visual Studio Installer.";
        return t;
    }
    // The compiler's environment is what vcvars64.bat leaves behind.
    fs::create_directories(work, ec);
    const fs::path script = work / "environment.bat";
    std::ofstream(script, std::ios::binary) << "@chcp 65001 >nul\r\n@call \"" << (vs / "VC/Auxiliary/Build/vcvars64.bat").make_preferred().string()
                                            << "\" >nul 2>nul\r\n@set\r\n";
    std::istringstream lines(run("cmd.exe", {"/d", "/c", fs::path(script).make_preferred().string()}));
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        const std::string name = line.substr(0, eq);
        const char* now = std::getenv(name.c_str());
        if (!now || line.substr(eq + 1) != now) t.environment.emplace_back(name, line.substr(eq + 1));
    }
    if (std::none_of(t.environment.begin(), t.environment.end(), [](const auto& e) { return e.first == "INCLUDE"; }) && !std::getenv("INCLUDE"))
        t.error = "Visual Studio's C++ tools don't work. Repair them in the Visual Studio Installer.";
    t.environment.emplace_back("VSLANG", "1033"); // English messages, where installed
    if (!std::getenv("VULKAN_SDK")) t.environment.emplace_back("VULKAN_SDK", VE_SDK_VULKAN);
#else
    (void)work;
    t.error = "Building code from the editor needs Windows and Visual Studio.";
#endif
    return t;
}

fs::path writeBuildFiles(const ve::GameProject& project)
{
    const fs::path source = project.generated() / "build";
    std::error_code ec;
    fs::create_directories(source, ec);
    fs::create_directories(project.generated() / "shaders", ec);
    std::string target;
    for (char c : project.name)
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') target += c;
    if (target.empty()) target = "Game";
    std::ostringstream s;
    auto list = [&](const char* name, const std::vector<fs::path>& files) {
        s << "set(" << name;
        for (const fs::path& f : files) s << "\n    [==[" << slashes(f) << "]==]";
        s << ")\n";
    };
    s << "set(VE_GAME_TARGET " << target << ")\n"
      << "set(VE_GAME_CODE_DIR [==[" << slashes(project.code()) << "]==])\n"
      << "set(VE_GAME_SHADER_DIR [==[" << slashes(project.generated() / "shaders") << "]==])\n"
      << "set(VE_SDK_BUILD_DIR [==[" << VE_SDK_BUILD_DIR << "]==])\n"
      << "set(VE_SDK_PROGRAM_DIR [==[" << VE_SDK_PROGRAM_DIR << "]==])\n"
      << "set(VE_SDK_CONFIG " << VE_SDK_CONFIG << ")\n";
    list("VE_GAME_SOURCES", filesIn(project.code(), isSource));
    list("VE_GAME_SHADERS", filesIn(project.shaders(), isShader));
    writeIfDifferent(source / "project.cmake", s.str());
    writeIfDifferent(source / "CMakeLists.txt", kCMakeLists);
    return source;
}

void forgetMovedBuild(const fs::path& source, const fs::path& out)
{
    std::ifstream cache(out / "CMakeCache.txt", std::ios::binary);
    for (std::string line; std::getline(cache, line);) {
        constexpr std::string_view kHome = "CMAKE_HOME_DIRECTORY:INTERNAL=";
        if (!line.starts_with(kHome)) continue;
        while (!line.empty() && line.back() == '\r') line.pop_back();
        std::error_code ec;
        const std::string home = line.substr(kHome.size());
        if (fs::equivalent(fs::path(std::u8string(home.begin(), home.end())), source, ec)) return;
        cache.close();
        fs::remove_all(out, ec);
        return;
    }
}

std::vector<std::string> configureArguments(const Toolchain& tools, const fs::path& source, const fs::path& out, bool package)
{
    return {"-G", "Ninja", "-S", slashes(source), "-B", slashes(out), "-DCMAKE_MAKE_PROGRAM=" + slashes(tools.ninja),
            "-DCMAKE_CXX_COMPILER=cl", std::string("-DCMAKE_BUILD_TYPE=") + (package ? "Release" : "GameDev"),
            std::string("-DVE_PACKAGE=") + (package ? "ON" : "OFF"), "-Wno-dev"};
}

// -----------------------------------------------------------------------------
// CodeBuild
// -----------------------------------------------------------------------------

// Numbers of the modules there are, oldest first.
static std::vector<int> moduleNumbers(const fs::path& folder)
{
    std::vector<int> numbers;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(folder, ec)) numbers.push_back(std::atoi(e.path().filename().string().c_str()));
    std::sort(numbers.begin(), numbers.end());
    return numbers;
}

// What a finished module made for this engine says about itself; null if it isn't one.
static Json moduleInfo(const fs::path& folder)
{
    std::error_code ec;
    const Json j = Json::parse(readText(folder / "module.json"), nullptr, false);
    if (!j.is_object() || j.value("engine", Json()) != engineStamp() || !fs::exists(folder / "game.dll", ec)) return nullptr;
    return j;
}

CodeBuild::CodeBuild(const ve::GameProject& project) : m_project(project)
{
    m_source = project.generated() / "build";
    m_out = m_source / "out";
    if (std::string(VE_SDK_BUILD_DIR).empty()) {
        m_state = State::Unsupported;
        m_problem = "This editor can't build game code. Build the editor itself with Visual Studio to change that.";
        m_scanned = true;
        return;
    }
    // Modules of earlier sessions: the newest is worth keeping (the one that is
    // up to date). (Ones another editor has loaded can't be deleted: fine.)
    const std::vector<int> numbers = moduleNumbers(project.generated() / "modules");
    std::error_code ec;
    for (size_t i = 0; i + 2 < numbers.size(); ++i) fs::remove_all(project.generated() / "modules" / std::to_string(numbers[i]), ec);
    findModule();
}

CodeBuild::~CodeBuild()
{
    m_process.kill();
    m_scanJob.cancel();
    m_toolJob.cancel();
}

void CodeBuild::findModule()
{
    const fs::path all = m_project.generated() / "modules";
    const std::vector<int> numbers = moduleNumbers(all);
    if (numbers.empty()) return;
    const fs::path folder = all / std::to_string(numbers.back());
    const Json j = moduleInfo(folder);
    if (!j.contains("fingerprint")) return; // (half-written: the next build makes another)
    m_module = folder / "game.dll";
    m_moduleFingerprint = j["fingerprint"].get<std::string>();
}

fs::path newestModule(const ve::GameProject& project)
{
    const fs::path all = project.generated() / "modules";
    const std::vector<int> numbers = moduleNumbers(all);
    for (size_t i = numbers.size(); i-- > 0;) {
        const fs::path folder = all / std::to_string(numbers[i]);
        if (!moduleInfo(folder).is_null()) return folder / "game.dll";
    }
    return {};
}

CodeBuild::Scan CodeBuild::scan(const fs::path& code, const fs::path& shaders)
{
    Scan s;
    std::string all;
    std::error_code ec;
    for (const fs::path& f : filesIn(code, [](const fs::path& p) { return isSource(p) || isHeader(p); })) {
        s.code |= isSource(f);
        all += slashes(f) + std::to_string(fs::last_write_time(f, ec).time_since_epoch().count()) + "/" + std::to_string(fs::file_size(f, ec)) + "\n";
    }
    // Only which shaders there are: the engine recompiles changed ones itself (ShaderHotReload).
    for (const fs::path& f : filesIn(shaders, isShader)) {
        s.shaders = true;
        all += slashes(f) + "\n";
    }
    uint64_t h = 14695981039346656037ull; // FNV-1a
    for (unsigned char c : all) h = (h ^ c) * 1099511628211ull;
    s.fingerprint = std::to_string(h);
    return s;
}

void CodeBuild::rebuild()
{
    m_built.clear();
    m_moduleFingerprint.clear();
}

void CodeBuild::update()
{
    if (m_state == State::Unsupported) return;
    const auto now = std::chrono::steady_clock::now();

    if (m_running) {
        if (m_toolJob.valid()) {
            if (!m_toolJob.done()) return;
            m_toolJob = {};
            if (!m_tools->error.empty()) {
                m_state = State::Unsupported;
                m_problem = m_tools->error;
                m_running = false;
                return;
            }
            start();
            return;
        }
        m_output += m_process.takeOutput();
        if (m_process.running()) return;
        m_output += m_process.takeOutput();
        if (m_process.exitCode() != 0) finish(false);
        else if (std::exchange(m_configuring, false)) startNinja();
        else finish(true);
        return;
    }

    if (m_scan && m_scanJob.done()) {
        const Scan s = *m_scan;
        m_scan = nullptr;
        const bool settled = s.fingerprint == m_seen; // (twice the same: whoever saves is done)
        m_seen = s.fingerprint;
        if (!s.code && !s.shaders) {
            m_state = State::NoCode;
            m_messages.clear();
            m_scanned = true;
            ++m_unchangedLooks;
        } else if (s.fingerprint == m_moduleFingerprint && m_built.empty()) {
            m_state = State::Ready; // built by an earlier session
            m_built = s.fingerprint;
            m_scanned = true;
        } else if (s.fingerprint == m_built) {
            ++m_unchangedLooks;
        } else if (settled || !m_scanned) {
            m_scanned = true;
            m_building = s.fingerprint;
            m_started = now;
            m_state = State::Building;
            m_running = true;
            m_output.clear();
            if (!s.code) m_module.clear();
            if (m_tools) {
                start();
            } else {
                m_tools = std::make_shared<Toolchain>();
                m_toolJob = ve::jobs::submit([tools = m_tools, work = m_source](const std::atomic<bool>&) { *tools = findToolchain(work); });
            }
            return;
        }
    }
    if (!m_scan && now >= m_nextScan) {
        m_nextScan = now + std::chrono::milliseconds(200);
        m_scan = std::make_shared<Scan>();
        m_scanJob = ve::jobs::submit([out = m_scan, code = m_project.code(), shaders = m_project.shaders()](const std::atomic<bool>&) { *out = scan(code, shaders); });
    }
}

void CodeBuild::start()
{
    writeBuildFiles(m_project);
    forgetMovedBuild(m_source, m_out);
    // (Ninja runs CMake again by itself when project.cmake changed.)
    if (!fs::exists(m_out / "build.ninja")) {
        m_configuring = true;
        if (!m_process.start(m_tools->cmake, configureArguments(*m_tools, m_source, m_out, false),
                             {.workingDirectory = m_source, .environment = m_tools->environment, .captureOutput = true, .showWindow = false})) {
            m_output += m_process.error();
            finish(false);
        }
        return;
    }
    startNinja();
}

void CodeBuild::startNinja()
{
    const unsigned threads = std::max(1u, ve::jobs::hardwareThreads() - 2); // (the editor keeps running)
    if (!m_process.start(m_tools->ninja, {"-C", slashes(m_out), "-j", std::to_string(threads), "-k", "0"},
                         {.workingDirectory = m_out, .environment = m_tools->environment, .captureOutput = true, .showWindow = false})) {
        m_output += m_process.error();
        finish(false);
    }
}

void CodeBuild::finish(bool ok)
{
    m_running = false;
    m_configuring = false;
    m_built = m_building;
    ++m_builds;
    m_messages = parseBuildOutput(m_output, m_out);
    std::error_code ec;
    if (ok && fs::exists(m_out / "game.dll", ec) && !filesIn(m_project.code(), isSource).empty()) {
        // A folder of its own (see the top of CodeBuild.hpp).
        const fs::path modules = m_project.generated() / "modules";
        int number = 1;
        while (fs::exists(modules / std::to_string(number), ec)) ++number;
        for (const auto& e : fs::directory_iterator(modules, ec)) number = std::max(number, std::atoi(e.path().filename().string().c_str()) + 1);
        const fs::path folder = modules / std::to_string(number);
        fs::create_directories(folder, ec);
        for (const char* file : {"game.dll", "game.pdb"}) {
            fs::copy_file(m_out / file, folder / file, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                ok = false;
                m_messages.insert(m_messages.begin(), {true, {}, 0, "", std::string("Couldn't copy ") + file + ": " + ec.message()});
                break;
            }
        }
        if (ok) {
            std::ofstream(folder / "module.json") << Json{{"engine", engineStamp()}, {"fingerprint", m_built}}.dump(2) << '\n';
            m_module = folder / "game.dll";
            m_moduleFingerprint = m_built;
        }
    }
    m_state = ok ? State::Ready : State::Failed;
    if (!ok && std::none_of(m_messages.begin(), m_messages.end(), [](const BuildMessage& m) { return m.error; }))
        m_messages.insert(m_messages.begin(), {true, {}, 0, "", "The build failed. See the build output."});
    m_seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - m_started).count();
    if (ok) ve::log::info("Code: built in {:.2f} s", m_seconds);
    else ve::log::error("Code: build failed after {:.2f} s\n{}", m_seconds, m_output);
}

void openSource(const fs::path& file, int line)
{
    std::string url = "vscode://file/";
    for (unsigned char c : slashes(file)) {
        if (std::isalnum(c) || c == '/' || c == ':' || c == '.' || c == '-' || c == '_') {
            url += char(c);
        } else {
            static const char hex[] = "0123456789ABCDEF";
            url += '%';
            url += hex[c >> 4];
            url += hex[c & 15];
        }
    }
    if (line > 0) url += ":" + std::to_string(line);
    if (SDL_OpenURL(url.c_str()) != 0) SDL_OpenURL(("file:///" + slashes(file)).c_str()); // (no VS Code)
}

} // namespace veditor
