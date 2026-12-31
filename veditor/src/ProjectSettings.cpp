#include "ProjectSettings.hpp"

#include <ve/app/VideoSettings.hpp>
#include <ve/core/Engine.hpp>
#include <ve/render/Renderer.hpp>
#include <vfx/Vfx.hpp>

namespace veditor {

bool ProjectSettings::apply()
{
    ve::Renderer& r = m_engine.renderer();
    ve::applyRendererSettings(r, m_project.renderer);
    if (m_project.effects) vfx::addProjectEffects(r, m_project);
    m_error.clear();
    return m_project.save(&m_error);
}

} // namespace veditor
