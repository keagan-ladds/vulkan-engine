#include "StreamingForm.hpp"

#include <ve/core/Engine.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/WorldStreamer.hpp>

#include <QLabel>
#include <QListWidget>

namespace veditor {

std::string streamingRows(Shell& shell)
{
    std::string rows;
    for (const auto& c : shell.editor().streamingCandidates()) rows += "\f" + std::to_string(c.id) + c.name;
    return rows;
}

void addStreaming(Shell& shell, Form& form, StreamingChoice& choice)
{
    ve::Editor& ed = shell.editor();
    const auto streamer = [&shell] { return ve::WorldStreamer::find(shell.engine().scene()); };
    form.addSection("World streaming");
    form.addHint("Loads objects only when the camera is near. They are saved in one file per 256 m of the world. Terrain always streams.");
    form.addText([streamer] {
        const auto* w = streamer();
        return !w || !w->usesSectorFiles() ? QString("Off. The scene file contains every object.") : "On. Saved in " + QString::fromStdString(w->sectorFolder);
    })->setObjectName("streaming.state");
    form.addText([streamer] {
        const auto* w = streamer();
        const auto damaged = w ? w->damagedSectorFiles() : std::vector<std::string>();
        return damaged.empty() ? QString() : QString("This file can't be read, so its objects are missing. Saving won't change it: %1").arg(QString::fromStdString(damaged[0]));
    }, true);
    form.addValue({.label = "Load distance", .field = {.name = "streaming.loadDistance", .kind = ve::FieldKind::Float, .min = 50.0f, .max = 5000.0f, .speed = 1.0f, .unit = "m", .tooltip = "Objects load when the camera is closer than this."},
                   .get = [streamer, &choice] {
                       const auto* w = streamer();
                       return ve::Json(w && w->usesSectorFiles() ? w->loadDistance : choice.loadDistance);
                   },
                   .set = [&choice](const ve::Json& v) { choice.loadDistance = v.get<float>(); },
                   .enabled = [streamer] {
                       const auto* w = streamer();
                       return !w || !w->usesSectorFiles();
                   }});
    const auto candidates = ed.streamingCandidates();
    auto* list = new QListWidget;
    list->setObjectName("streaming.objects");
    for (const auto& c : candidates) {
        auto* row = new QListWidgetItem(QString::fromStdString(c.name), list);
        row->setData(Qt::UserRole, QString::number(c.id));
        row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        const auto chosen = choice.ticked.find(c.id);
        row->setCheckState((chosen != choice.ticked.end() ? chosen->second : c.suggested) ? Qt::Checked : Qt::Unchecked);
        if (!c.suggested) row->setToolTip("A class from the game's code. Select it if it can be unloaded safely.");
    }
    list->setFixedHeight(std::min(int(candidates.size()), 8) * 22 + 6);
    list->setVisible(!candidates.empty());
    QObject::connect(list, &QListWidget::itemChanged, list, [&choice](QListWidgetItem* row) { choice.ticked[row->data(Qt::UserRole).toString().toULongLong()] = row->checkState() == Qt::Checked; });
    if (candidates.empty()) form.addHint("There are no other objects that can stream.");
    else form.addHint("Select the objects to stream. Objects that shape the land, such as roads and rivers, always stay loaded.");
    form.addWidget(list);
    form.addText([&ed] { return ed.scenePath().empty() ? QString("Save the scene before setting up streaming.") : QString(); }, true);
    form.addButtons({{"Set up streaming", "Streams the selected objects. The scene is split into files the next time it is saved.",
                      [&ed, streamer, list, &choice] {
                          std::vector<uint64_t> ids;
                          for (int i = 0; i < list->count(); ++i)
                              if (list->item(i)->checkState() == Qt::Checked) ids.push_back(list->item(i)->data(Qt::UserRole).toString().toULongLong());
                          const auto* w = streamer();
                          ed.setUpStreaming(ids, w && w->usesSectorFiles() ? w->loadDistance : choice.loadDistance);
                      },
                      [&ed, streamer, any = !candidates.empty()] {
                          const auto* w = streamer();
                          return ed.mode() == ve::Editor::Mode::Edit && !ed.scenePath().empty() && (any || !w || !w->usesSectorFiles());
                      }}});
}

} // namespace veditor
