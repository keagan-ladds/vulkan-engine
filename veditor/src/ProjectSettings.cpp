#include "ProjectSettings.hpp"

#include <ve/app/VideoSettings.hpp>
#include <ve/core/Engine.hpp>
#include <ve/render/Renderer.hpp>
#include <vfx/Vfx.hpp>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <iterator>

namespace veditor {

namespace fs = std::filesystem;

namespace {

void tip(const std::string& text)
{
    if (!text.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", text.c_str());
}

} // namespace

bool ProjectSettings::apply()
{
    ve::Renderer& r = m_engine.renderer();
    ve::applyRendererSettings(r, m_project.renderer);
    if (m_project.effects) vfx::addProjectEffects(r, m_project);
    m_error.clear();
    return m_project.save(&m_error);
}

void ProjectSettings::draw()
{
    if (!open) return;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_FirstUseEver, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({520.0f, std::min(640.0f, display.y - 80.0f)}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Project settings", &open)) {
        ImGui::TextDisabled("For the whole game. A scene's fog, clouds and sky: Scene > Environment.");
        if (m_restart) ImGui::TextColored({1.0f, 0.82f, 0.4f, 1.0f}, "Some changes show in the editor after a restart; Play has them now.");
        if (!m_error.empty()) ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f}, "Not saved: %s", m_error.c_str());
        ImGui::PushItemWidth(200.0f);
        if (ImGui::BeginTabBar("##settings")) {
            if (ImGui::BeginTabItem("Game")) {
                drawGame();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Effects")) {
                drawEffects();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Renderer")) {
                ImGui::BeginChild("##options");
                ImGui::PushItemWidth(200.0f);
                drawRenderer();
                ImGui::PopItemWidth();
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::PopItemWidth();
    }
    ImGui::End();
    if (m_edited && !ImGui::IsAnyItemActive()) { // (once a drag or typing ends)
        m_edited = false;
        apply();
    }
}

void ProjectSettings::drawGame()
{
    char name[128];
    std::snprintf(name, sizeof(name), "%s", m_project.name.c_str());
    if (ImGui::InputText("Name", name, sizeof(name)) && std::string(name).find_first_not_of(" \t") != std::string::npos) m_project.name = name, m_edited = true;
    tip("The window's title, the name of the packaged program, and of the folder with the player's saves and settings.");
    if (ImGui::BeginCombo("Start scene", m_project.startScene.c_str())) {
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(m_project.assets() / "scenes", ec)) {
            const std::string scene = "scenes/" + e.path().filename().string();
            if (e.path().extension() == ".json" && ImGui::Selectable(scene.c_str(), scene == m_project.startScene)) m_project.startScene = scene, m_edited = true;
        }
        ImGui::EndCombo();
    }

    ImGui::SeparatorText("The game's window");
    int mode = int(m_project.windowMode);
    if (ImGui::Combo("Starts as", &mode, "A window\0Borderless\0Fullscreen\0")) m_project.windowMode = ve::WindowMode(mode), m_edited = true;
    tip("Borderless covers the display at the desktop's resolution; Fullscreen can switch it to another.\nWhat a player starts with. What they choose in the game's own options (ve::saveVideoSettings) comes first.");
    if (m_project.windowMode != ve::WindowMode::Borderless) {
        bool automatic = m_project.width == 0;
        if (ImGui::Checkbox("Resolution of the player's display", &automatic)) {
            m_project.width = automatic ? 0 : 1600;
            m_project.height = automatic ? 0 : 900;
            m_edited = true;
        }
        tip("Fullscreen takes it as it is; a window takes three quarters of it.");
        if (!automatic) {
            int size[2] = {m_project.width, m_project.height};
            if (ImGui::InputInt2("Width, height", size)) {
                m_project.width = std::clamp(size[0], 320, 16384);
                m_project.height = std::clamp(size[1], 180, 16384);
                m_edited = true;
            }
        }
    }
}

void ProjectSettings::drawEffects()
{
    if (ImGui::Checkbox("Sky and effects", &m_project.effects)) m_edited = m_restart = true;
    tip("The engine's sky, clouds, fog and the effects below. Off: a black background and none of their cost.");
    ImGui::BeginDisabled(!m_project.effects);
    ImGui::Separator();
    for (const vfx::ProjectPass& p : vfx::projectPasses()) {
        const auto it = m_project.passes.find(p.name);
        bool on = it != m_project.passes.end() ? it->second : p.standard;
        if (ImGui::Checkbox(p.name.c_str(), &on)) m_project.passes[p.name] = on, m_edited = true;
        tip(p.tooltip);
        if (const ve::RenderPass* pass = m_engine.renderer().graph().findPass(p.name); pass && pass->enabled) {
            ImGui::SameLine(300.0f);
            ImGui::TextDisabled("%.2f ms", double(pass->gpuTimeMs));
            tip("What it costs the GPU per frame, in the view as it is now.");
        }
    }
    ImGui::EndDisabled();
}

void ProjectSettings::drawRenderer()
{
    std::string group;
    static const ve::RendererSettings defaults;
    for (const ve::VideoSetting& s : ve::videoSettings()) {
        if (s.group != group) ImGui::SeparatorText((group = s.group).c_str());
        ImGui::PushID(s.key.c_str());
        ve::Json value = s.get(m_project.renderer);
        bool changed = false;
        switch (s.kind) {
        case ve::VideoSetting::Kind::Bool: {
            bool v = value.get<bool>();
            if ((changed = ImGui::Checkbox(s.label.c_str(), &v))) value = v;
            break;
        }
        case ve::VideoSetting::Kind::Float: {
            float v = value.get<float>();
            if ((changed = ImGui::DragFloat(s.label.c_str(), &v, (s.max - s.min) * 0.002f, s.min, s.max, s.max > 100.0f ? "%.0f" : "%.2f", ImGuiSliderFlags_AlwaysClamp))) value = v;
            break;
        }
        case ve::VideoSetting::Kind::Int: {
            int v = value.get<int>();
            if ((changed = ImGui::SliderInt(s.label.c_str(), &v, int(s.min), int(s.max), "%d", ImGuiSliderFlags_AlwaysClamp))) value = v;
            break;
        }
        case ve::VideoSetting::Kind::Choice:
            if (ImGui::BeginCombo(s.label.c_str(), value.get<std::string>().c_str())) {
                for (const std::string& c : s.choices)
                    if (ImGui::Selectable(c.c_str(), value == c)) value = c, changed = true;
                ImGui::EndCombo();
            }
            break;
        }
        tip(s.tooltip + (s.restart ? "\nThe editor shows a change after a restart." : ""));
        if (value != s.get(defaults)) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset")) value = s.get(defaults), changed = true;
        }
        if (changed) {
            s.set(m_project.renderer, value);
            m_edited = true;
            m_restart |= s.restart;
        }
        ImGui::PopID();
    }
}

} // namespace veditor
