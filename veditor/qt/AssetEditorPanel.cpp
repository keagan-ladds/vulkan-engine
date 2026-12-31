// The asset editor: the values of a material, a biome or a plant, which are
// files that many objects share. A change shows in the view at once; Save
// writes the file.

#include "Biomes.hpp"
#include "Form.hpp"
#include "Picker.hpp"
#include "Shell.hpp"
#include "Theme.hpp"

#include <ve/editor/Editor.hpp>

#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <filesystem>

namespace veditor {

namespace {

using ve::DataAssets;
using ve::Json;
using Kind = ve::AssetDocument::Kind;

QString stem(const std::string& path) { return QString::fromStdString(std::filesystem::path(path).stem().string()); }

class AssetEditorPanel : public QWidget {
public:
    explicit AssetEditorPanel(Shell& shell) : m_shell(shell), m_editor(shell.editor())
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        m_bar = new QWidget;
        auto* bar = new QHBoxLayout(m_bar);
        bar->setContentsMargins(8, 8, 8, 8);
        bar->setSpacing(4);
        m_back = new QToolButton;
        m_back->setIcon(icon("undo"));
        m_back->setToolTip("Back to the file this one was opened from");
        m_path = new QLabel;
        m_path->setObjectName("assetPath");
        m_path->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_save = new QPushButton("Save");
        m_save->setObjectName("assetSave");
        m_save->setToolTip("Writes the file  (Ctrl+S here)");
        m_revert = new QPushButton("Revert");
        m_revert->setObjectName("assetRevert");
        m_revert->setToolTip("Drops the changes since it was saved");
        bar->addWidget(m_back);
        bar->addWidget(m_path, 1);
        bar->addWidget(m_save);
        bar->addWidget(m_revert);
        layout->addWidget(m_bar);
        m_form = new Form(shell);
        layout->addWidget(m_form, 1);
        connect(m_back, &QToolButton::clicked, this, [this] { m_editor.previousAsset(); });
        connect(m_save, &QPushButton::clicked, this, [this] { m_editor.saveAsset(document().path()); });
        connect(m_revert, &QPushButton::clicked, this, [this] { DataAssets::revert(document().path()); });
        fill();
        shell.every(0.1, this, [this] { refresh(); });
    }

private:
    ve::AssetDocument& document() { return m_editor.asset(); }

    std::string state()
    {
        std::string s = document().path();
        if (const ve::TerrainBiome* biome = document().biome()) s += plantsState(*biome);
        return s;
    }

    void refresh()
    {
        if (!m_form->busy()) document().refresh();
        if (state() != m_state) fill();
        const std::string& path = document().path();
        const bool changed = !path.empty() && DataAssets::dirty(path);
        m_bar->setVisible(!path.empty());
        m_back->setVisible(m_editor.hasPreviousAsset());
        m_path->setText(stem(path) + (changed ? "*" : ""));
        m_path->setToolTip(QString::fromStdString(path));
        m_save->setEnabled(changed);
        m_revert->setEnabled(changed);
        m_form->refresh();
    }

    void fill()
    {
        const std::string now = state();
        const bool same = now.substr(0, now.find('\n')) == m_state.substr(0, m_state.find('\n'));
        m_state = now;
        m_form->clear(same);
        if (document().path().empty()) {
            m_form->addHint("No file open.\n\nMaterials, biomes and plants are files that many objects share. Double-click one in the Assets panel, or make one with Assets > New.");
            return;
        }
        if (document().kind() == Kind::None) return m_form->addHint("This kind of file can't be edited here.");
        if (const std::string about = document().about(); !about.empty()) m_form->addHint(QString::fromStdString(about));
        for (const ve::AssetDocument::Part& part : document().parts()) {
            m_form->addSection(part.title.empty() ? stem(document().path()) : QString::fromStdString(part.title), part.optional);
            for (const ve::FieldInfo* f : part.fields) {
                if (!f->header.empty()) m_form->addHeading(QString::fromStdString(f->header));
                m_form->addValue({.label = readable(f->name), .field = *f, .get = [f, at = part.object] { return f->get(at); },
                                  .set = [this, f, at = part.object](const Json& value) {
                                      f->set(at, value);
                                      document().commit();
                                  },
                                  .enabled = [f] { return !f->readOnly; }});
            }
        }
        if (!document().biome()) return;
        m_form->addSection("What grows here");
        m_form->addHint("Density 0..1 of each file. A plant listed by several biomes blends across their borders.");
        for (const bool grass : {false, true})
            addPlants(m_shell, *m_form, grass,
                      {.list = [this, grass]() -> std::vector<ve::BiomePlant>* {
                           ve::TerrainBiome* biome = document().biome();
                           return !biome ? nullptr : grass ? &biome->grass : &biome->foliage;
                       },
                       .changed = [this] { document().commit(); }});
    }

    Shell& m_shell;
    ve::Editor& m_editor;
    QWidget* m_bar;
    QToolButton* m_back;
    QLabel* m_path;
    QPushButton *m_save, *m_revert;
    Form* m_form;
    std::string m_state; ///< what the form was filled for: the path, then the plants
};

} // namespace

std::string plantsState(const ve::TerrainBiome& biome)
{
    std::string s = "\n";
    for (const auto* list : {&biome.foliage, &biome.grass}) {
        for (const ve::BiomePlant& p : *list) s += p.type + ";";
        s += "|";
    }
    return s;
}

void addPlants(Shell& shell, Form& form, bool grass, PlantList plants)
{
    const std::string extension = grass ? ".grass" : ".foliage";
    const auto change = [plants](const std::function<void(std::vector<ve::BiomePlant>&)>& fn) {
        std::vector<ve::BiomePlant>* list = plants.list();
        if (!list) return;
        if (plants.before) plants.before();
        fn(*list);
        plants.changed();
        if (plants.done) plants.done();
    };
    form.addHeading(grass ? "Grass" : "Foliage");
    const std::vector<ve::BiomePlant>* now = plants.list();
    for (size_t i = 0; now && i < now->size(); ++i) {
        const std::string path = (*now)[i].type;
        form.addValue({.label = stem(path),
                       .field = {.name = "plant." + path, .kind = ve::FieldKind::Float, .min = 0.0f, .max = 1.0f, .speed = 0.005f, .tooltip = path + "\nHow dense it is here"},
                       .get = [plants, i] {
                           const auto* list = plants.list();
                           return list && i < list->size() ? Json((*list)[i].density) : Json();
                       },
                       .set = [plants, i](const Json& value) {
                           auto* list = plants.list();
                           if (!list || i >= list->size()) return;
                           if (plants.before) plants.before();
                           (*list)[i].density = value.get<float>();
                           plants.changed();
                       },
                       .buttons = {{"Edit", "Opens " + QString::fromStdString(path), [&shell, path] { shell.editor().openAsset(path, true); }},
                                   {QString(QChar(0x00d7)), "It doesn't grow here any more",
                                    [change, i] {
                                        change([i](std::vector<ve::BiomePlant>& list) {
                                            if (i < list.size()) list.erase(list.begin() + std::ptrdiff_t(i));
                                        });
                                    }}}});
    }
    const auto add = [change](const std::string& path) { change([&path](std::vector<ve::BiomePlant>& list) { list.push_back({path, 1.0f}); }); };
    form.addButtons({{grass ? "Add grass..." : "Add a plant...", "From a " + QString::fromStdString(extension) + " file",
                      [&shell, extension, add] {
                          if (const auto path = pickAsset(&shell, shell.editor(), "Add what grows here", extension)) add(*path);
                      }},
                     {"New...", "Makes a new file and adds it", [&shell, extension, add] {
                          const std::string path = askNewAsset(shell, extension);
                          if (path.empty()) return;
                          add(path);
                          shell.editor().openAsset(path, true);
                      }}});
}

std::string askNewAsset(Shell& shell, const std::string& extension)
{
    const std::string folder = extension == ".foliage" || extension == ".grass" ? extension.substr(1) : extension == ".biome" ? "biomes" : "materials";
    const std::string path = askAssetPath(shell, "New " + QString::fromStdString(extension.substr(1)), folder + "/new" + extension, folder, extension);
    if (path.empty() || shell.editor().createAsset(path)) return path;
    QMessageBox::warning(&shell, "New file", "There is such a file already, or it can't be written.");
    return {};
}

void addAssetEditor(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    shell.addPanel({.id = "asset", .title = "Asset", .area = Area::Right, .make = [](Shell& s) { return new AssetEditorPanel(s); },
                    .commands = {{"scene.save", [&ed] { ed.saveAsset(ed.asset().path()); }, [&ed] { return DataAssets::dirty(ed.asset().path()); }}}});
    // Whoever opens a file (the Assets panel, a plant's Edit button) brings it to the front.
    shell.every(0.05, &shell, [&shell, &ed, seen = ed.assetRequests()]() mutable {
        if (ed.assetRequests() == seen) return;
        seen = ed.assetRequests();
        shell.showPanel("asset");
    });
}

} // namespace veditor
