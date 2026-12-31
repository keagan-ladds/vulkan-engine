#include "ProjectSettings.hpp"

#include <ve/app/VideoSettings.hpp>
#include <ve/core/Engine.hpp>
#include <ve/render/Renderer.hpp>
#include <vfx/Vfx.hpp>

#include <utility>

namespace veditor {

void ProjectSettings::use()
{
    ve::Renderer& r = m_engine.renderer();
    ve::applyRendererSettings(r, m_project.renderer);
    if (m_project.effects) vfx::addProjectEffects(r, m_project);
}

void ProjectSettings::played()
{
    if (std::exchange(m_changed, false)) use();
}

bool ProjectSettings::apply()
{
    use();
    m_changed = true;
    m_error.clear();
    return m_project.save(&m_error);
}

} // namespace veditor
