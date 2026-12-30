#include "Hub.hpp"

#include "FolderDialog.hpp"
#include "Settings.hpp"

#include <ve/app/GameProject.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Window.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Scene.hpp>

#include <SDL.h>
#include <imgui.h>

#include <cctype>
#include <cstdio>

namespace veditor {

namespace fs = std::filesystem;

namespace {

// "My Game!" -> "MyGame": a folder name without surprises.
std::string folderName(const std::string& name)
{
    std::string out;
    for (char c : name)
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || static_cast<unsigned char>(c) >= 0x80) out += c;
    return out.empty() ? "Game" : out;
}

fs::path projectsFolder()
{
    const char* home = std::getenv("USERPROFILE");
    if (!home) home = std::getenv("HOME");
    const fs::path base = home ? fs::path(home) : fs::current_path();
    std::error_code ec;
    return fs::is_directory(base / "Documents", ec) ? base / "Documents" : base;
}

class Hub : public ve::GameObject {
public:
    Hub(std::string message, std::optional<fs::path>& chosen) : GameObject("Hub"), m_message(std::move(message)), m_chosen(chosen)
    {
        m_recent = recentProjects();
        std::snprintf(m_name, sizeof(m_name), "My Game");
        // New projects go next to the last one.
        const fs::path parent = m_recent.empty() ? projectsFolder() : m_recent.front().parent_path();
        std::snprintf(m_parent, sizeof(m_parent), "%s", parent.string().c_str());
    }

    void update(float) override
    {
        // VEDITOR_HUB_SHOT=<png>: a picture of this window, then quit (tools/test_editor.py).
        if (const auto shot = ve::env::get("VEDITOR_HUB_SHOT"); shot) {
            ++m_frame;
            if (m_frame == 5) renderer().requestCapture(std::string(*shot));
            if (m_frame == 8) engine().quit();
        }
    }

    void onGui() override
    {
        const ImGuiIO& io = ImGui::GetIO();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {28.0f, 24.0f});
        ImGui::Begin("Projects", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PopStyleVar();

        if (!m_message.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, {1.0f, 0.55f, 0.4f, 1.0f});
            ImGui::TextWrapped("%s", m_message.c_str());
            ImGui::PopStyleColor();
            ImGui::Spacing();
        }
        if (ImGui::BeginTable("##columns", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV)) {
            ImGui::TableSetupColumn("recent", 0, 1.3f);
            ImGui::TableSetupColumn("new", 0, 1.0f);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            drawRecent();
            ImGui::TableNextColumn();
            ImGui::Indent(12.0f);
            drawNew();
            ImGui::Unindent(12.0f);
            ImGui::EndTable();
        }
        ImGui::End();
    }

private:
    void choose(const fs::path& path)
    {
        std::string error;
        const auto project = ve::GameProject::open(path, &error);
        if (!project) {
            m_message = "Can't open the project: " + error;
            return;
        }
        m_chosen = project->folder;
        engine().quit();
    }

    // "Browse..." where the system has a folder dialog.
    bool browse(const char* id, char* buffer, size_t size)
    {
        if (!hasFolderDialog()) return false;
        ImGui::SameLine();
        ImGui::PushID(id);
        const bool clicked = ImGui::Button("Browse...");
        ImGui::PopID();
        if (!clicked) return false;
        const auto folder = pickFolder(engine().window().handle(), buffer);
        if (!folder) return false;
        std::snprintf(buffer, size, "%s", folder->string().c_str());
        return true;
    }

    void drawRecent()
    {
        ImGui::SeparatorText("Recent projects");
        if (m_recent.empty()) ImGui::TextDisabled("None yet: make one on the right.");
        fs::path forget;
        for (const fs::path& p : m_recent) {
            ImGui::PushID(p.string().c_str());
            const ImVec2 at = ImGui::GetCursorPos();
            if (ImGui::Selectable("##project", false, 0, {0.0f, ImGui::GetTextLineHeight() * 2.6f})) choose(p);
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem("Remove from this list")) forget = p;
                ImGui::EndPopup();
            }
            const ImVec2 next = ImGui::GetCursorPos();
            ImGui::SetCursorPos({at.x + 6.0f, at.y + 3.0f});
            ImGui::TextUnformatted(p.filename().string().c_str());
            ImGui::SetCursorPos({at.x + 6.0f, at.y + 3.0f + ImGui::GetTextLineHeightWithSpacing()});
            ImGui::TextDisabled("%s", p.string().c_str());
            ImGui::SetCursorPos(next);
            ImGui::PopID();
        }
        if (!forget.empty()) {
            forgetProject(forget);
            std::erase(m_recent, forget);
        }
        ImGui::Spacing();
        ImGui::SeparatorText("Open a project folder");
        ImGui::SetNextItemWidth(hasFolderDialog() ? -160.0f : -70.0f);
        const bool enter = ImGui::InputTextWithHint("##open", "Folder with a game.veproject", m_open, sizeof(m_open), ImGuiInputTextFlags_EnterReturnsTrue);
        const bool picked = browse("open", m_open, sizeof(m_open));
        ImGui::SameLine();
        if ((ImGui::Button("Open") || enter || picked) && m_open[0]) choose(m_open);
    }

    void drawNew()
    {
        ImGui::SeparatorText("New project");
        ImGui::TextUnformatted("Name");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputText("##name", m_name, sizeof(m_name));
        ImGui::TextUnformatted("Make its folder in");
        ImGui::SetNextItemWidth(hasFolderDialog() ? -90.0f : -1.0f);
        ImGui::InputText("##parent", m_parent, sizeof(m_parent));
        browse("parent", m_parent, sizeof(m_parent));
        const fs::path folder = fs::path(m_parent) / folderName(m_name);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", folder.string().c_str());
        ImGui::PopStyleColor();
        ImGui::Spacing();
        if (ImGui::Button("Create project", {-1.0f, 32.0f})) {
            std::string error;
            if (ve::GameProject::create(folder, m_name, &error)) choose(folder);
            else m_message = "Can't make the project: " + error;
        }
    }

    std::string m_message;
    std::optional<fs::path>& m_chosen;
    std::vector<fs::path> m_recent;
    char m_name[64] = {}, m_parent[512] = {}, m_open[512] = {};
    int m_frame = 0;
};

} // namespace

std::optional<fs::path> runHub(const std::string& message)
{
    std::optional<fs::path> chosen;
    ve::EngineConfig config;
    config.title = "vulkan-engine editor";
    config.width = 1100;
    config.height = 620;
    config.enableAudio = config.enableEditor = config.mountArchives = false;
    config.renderer.rayTracing = false;
    ve::Engine engine(config);
    engine.scene().spawn<Hub>(message, chosen);
    engine.run();
    return chosen;
}

} // namespace veditor
