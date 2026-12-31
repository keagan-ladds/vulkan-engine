#include "TerrainMapsForm.hpp"

#include <ve/core/Engine.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/world/TerrainMaps.hpp>

#include <QLabel>

namespace veditor {

void addTerrainMaps(Shell& shell, Form& form)
{
    ve::Editor& ed = shell.editor();
    const auto terrain = [&shell]() -> ve::Terrain* { return ve::Terrain::find(shell.engine().scene()); };
    if (!terrain()) return;
    using State = ve::Editor::TerrainMapsState;
    form.addSection("Terrain maps");
    form.addHint("Moisture, water, shade and slope, for plants that ask for them. Baked here, only read by the game.");
    const auto setting = [&](const char* label, const char* name, float ve::TerrainMapSettings::*member, float min, float max, float speed, const char* tip) {
        form.addValue({.label = label, .field = {.name = std::string("maps.") + name, .kind = ve::FieldKind::Float, .min = min, .max = max, .speed = speed, .tooltip = tip},
                       .get = [&ed, terrain, member] {
                           const ve::Terrain* t = terrain();
                           return t ? ve::Json(ed.terrainMapSettings(*t).*member) : ve::Json();
                       },
                       .set = [&ed, terrain, member](const ve::Json& v) {
                           const ve::Terrain* t = terrain();
                           if (!t) return;
                           ve::TerrainMapSettings s = ed.terrainMapSettings(*t);
                           s.*member = v.get<float>();
                           ed.setTerrainMapSettings(*t, s);
                       }});
    };
    setting("Rainfall", "rainfall", &ve::TerrainMapSettings::rainfall, 0.0f, 1.0f, 0.005f, "Moisture everywhere, before water is counted (0..1)");
    setting("Wet distance (m)", "wetDistance", &ve::TerrainMapSettings::wetDistance, 1.0f, 5000.0f, 1.0f, "Moisture falls to 37% this far from water");
    setting("River area (km\u00b2)", "riverArea", &ve::TerrainMapSettings::riverArea, 0.0f, 1000.0f, 0.01f, "Low ground that this much land drains through counts as water, also where no river is drawn");
    setting("Shade radius (m)", "shadeRadius", &ve::TerrainMapSettings::shadeRadius, 0.0f, 1024.0f, 1.0f, "How far away hills still shade the ground");
    const auto state = [&ed, terrain] {
        const ve::Terrain* t = terrain();
        return t ? ed.terrainMapsState(*t) : State::None;
    };
    form.addText([state] {
        switch (state()) {
        case State::None: return QString("Not baked yet");
        case State::Checking: return QString("Comparing with the ground...");
        case State::Current: return QString("Up to date");
        case State::Baking: return QString("Baking...");
        default: return QString();
        }
    });
    form.addText([state, &ed] {
        const State s = state();
        return s == State::OutOfDate ? QString("Out of date: the ground, the water or a setting changed") : s == State::Failed ? QString::fromStdString(ed.terrainMapsError()) : QString();
    }, true)->setObjectName("maps.problem");
    form.addButtons({{"Bake maps", "Works them out for the ground, rivers and lakes as they are now",
                      [&ed, terrain] {
                          if (ve::Terrain* t = terrain()) ed.bakeTerrainMaps(*t);
                      },
                      [state] { return state() != State::Baking; }}});
}

} // namespace veditor
