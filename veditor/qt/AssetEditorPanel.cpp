// The asset editor: the values of a material, a biome, a plant, a music mood or a kind of the game's own, which are
// files that many objects share. A change shows in the view at once; Save
// writes the file.

#include "Biomes.hpp"
#include "Form.hpp"
#include "Picker.hpp"
#include "Session.hpp"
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
        s += "\n" + std::to_string(reinterpret_cast<uintptr_t>(document().type())); // (the game's code was loaded anew: other fields)
        for (const bool grass : {false, true})
            if (const auto* list = document().plants(grass)) {
                s += "\n";
                for (const ve::BiomePlant& p : *list) s += p.type + ";";
            }
        for (const bool grass : {false, true})
            if (const auto* list = document().plantRules(grass)) {
                s += replacesPlants(*list) ? "\nonly " : "\n";
                for (const ve::SubBiomePlant& p : *list)
                    if (p.type != "*") s += p.type + ";";
            }
        if (document().kind() == Kind::SubBiome) s += document().ownGround() ? "\nground" : "\n";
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
        if (document().path().ends_with(".effect")) {
            m_form->addHint("Effects are edited in the effect editor, a window of its own.");
            m_form->addButtons({{"Open it there", "Shows it in the effect editor", [this] { m_shell.showEditorOf(document().path()); }}});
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
        if (document().plantRules(false)) {
            m_form->addSection("What grows here");
            m_form->addHint("The biome's plants, except for what is said here. Replace them for a clearing or a pan: then only the plants added here grow, and without any the ground is bare.");
            for (const bool grass : {false, true})
                addPlantRules(m_shell, *m_form, grass, {.list = [this, grass] { return document().plantRules(grass); }, .changed = [this] { document().commit(); }});
            return;
        }
        if (!document().plants(false)) return;
        m_form->addSection("What grows here");
        m_form->addHint("How dense: 1 = wherever its spacing lets it stand, 0 = nowhere. A plant that several biomes list blends across their borders; below 0 it keeps further away from this one.");
        for (const bool grass : {false, true})
            addPlants(m_shell, *m_form, grass,
                      {.list = [this, grass] { return document().plants(grass); },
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

void addPlants(Shell& shell, Form& form, bool grass, PlantList plants)
{
    const std::string extension = grass ? ".grass" : ".foliage";
    const auto change = [plants](const std::function<void(std::vector<ve::BiomePlant>&)>& fn) {
        std::vector<ve::BiomePlant>* list = plants.list();
        if (!list) return;
        fn(*list);
        plants.changed();
    };
    form.addHeading(grass ? "Grass" : "Foliage");
    const std::vector<ve::BiomePlant>* now = plants.list();
    for (size_t i = 0; now && i < now->size(); ++i) {
        const std::string path = (*now)[i].type;
        form.addValue({.label = stem(path),
                       .field = {.name = "plant." + path, .kind = ve::FieldKind::Float, .min = -10.0f, .max = 10.0f, .speed = 0.005f, .tooltip = path + "\nHow dense it is here"},
                       .get = [plants, i] {
                           const auto* list = plants.list();
                           return list && i < list->size() ? Json((*list)[i].density) : Json();
                       },
                       .set = [plants, i](const Json& value) {
                           auto* list = plants.list();
                           if (!list || i >= list->size()) return;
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
                          if (const auto path = pickAsset(&shell, shell, "Add what grows here", extension)) add(*path);
                      }},
                     {"New...", "Makes a new file and adds it", [&shell, extension, add] {
                          const std::string path = askNewAsset(shell, extension);
                          if (path.empty()) return;
                          add(path);
                          shell.editor().openAsset(path, true);
                      }}});
}

bool replacesPlants(const std::vector<ve::SubBiomePlant>& rules)
{
    return std::any_of(rules.begin(), rules.end(), [](const ve::SubBiomePlant& p) { return p.type == "*" && p.density <= 0.0f; });
}

void addPlantRules(Shell& shell, Form& form, bool grass, PlantRuleList rules)
{
    using Plant = ve::SubBiomePlant;
    const std::string extension = grass ? ".grass" : ".foliage", kind = grass ? "grass" : "foliage";
    const auto change = [rules](const std::function<void(std::vector<Plant>&)>& fn) {
        std::vector<Plant>* list = rules.list();
        if (!list) return;
        fn(*list);
        rules.changed();
    };
    // One plant's entry ("*": all the others), as it is now; the usual values without one.
    const auto read = [rules](const std::string& type) {
        if (const auto* list = rules.list())
            for (const Plant& p : *list)
                if (p.type == type) return p;
        return Plant{.type = type, .amount = type == "*" ? Plant::Amount::Times : Plant::Amount::Set};
    };
    const auto write = [change, read](const std::string& type, const std::function<void(Plant&)>& fn) {
        change([&](std::vector<Plant>& list) {
            Plant p = read(type);
            fn(p);
            const auto at = std::find_if(list.begin(), list.end(), [&](const Plant& o) { return o.type == type; });
            const bool usual = type == "*" && p.density == 1.0f && p.height == 1.0f; // (the same as no entry)
            if (at == list.end()) {
                if (!usual) list.push_back(p);
            } else if (usual) list.erase(at);
            else *at = p;
        });
    };
    const auto number = [&](const QString& label, const std::string& name, const std::string& type, float Plant::*member, float max, const std::string& tip, std::vector<FormButton> buttons = {}) {
        form.addValue({.label = label,
                       .field = {.name = name, .kind = ve::FieldKind::Float, .min = 0.0f, .max = max, .speed = 0.005f, .tooltip = tip},
                       .get = [read, type, member] { return Json(read(type).*member); },
                       .set = [write, type, member](const Json& v) { write(type, [&](Plant& p) { p.*member = v.get<float>(); }); },
                       .buttons = std::move(buttons)});
    };
    const std::vector<Plant>* now = rules.list();
    if (!now) return;
    const bool replaces = replacesPlants(*now);
    form.addHeading(grass ? "Grass" : "Foliage");
    form.addValue({.label = QString::fromStdString("Replace the biome's " + kind),
                   .field = {.name = "replace." + kind, .kind = ve::FieldKind::Bool, .tooltip = "Nothing of the biome's " + kind + " grows here: only what is added below"},
                   .get = [rules] { const auto* list = rules.list(); return Json(list && replacesPlants(*list)); },
                   .set = [write](const Json& v) { write("*", [&](Plant& p) { p.density = v.get<bool>() ? 0.0f : 1.0f; p.height = 1.0f; }); }});
    if (!replaces) {
        number(QString("The biome's: density %1").arg(QChar(0x00d7)), "others." + kind, "*", &Plant::density, 10.0f, "All of the biome's " + kind + " that isn't listed below: 1 = as in the biome, 0.5 = half as dense");
        if (grass) number(QString("The biome's: height %1").arg(QChar(0x00d7)), "others.height", "*", &Plant::height, 10.0f, "1 = as tall as in the biome, 0.4 = mown");
    }
    for (const Plant& p : std::vector<Plant>(*now)) {
        if (p.type == "*") continue;
        const std::string path = p.type;
        number(stem(path), "plant." + path, path, &Plant::density, 10.0f, path + "\nHow dense it is here; 0 = it doesn't grow",
               {{"Edit", "Opens " + QString::fromStdString(path), [&shell, path] { shell.editor().openAsset(path, true); }},
                {QString(QChar(0x00d7)), "Takes it off the list: as the biome's others again",
                 [change, path] { change([&](std::vector<Plant>& list) { std::erase_if(list, [&](const Plant& o) { return o.type == path; }); }); }}});
        form.addValue({.label = "    counted",
                       .field = {.name = "amount." + path, .kind = ve::FieldKind::Enum, .enumNames = {"by itself", "times the biome's"},
                                 .tooltip = "By itself: this dense, whatever the biome has of it. Times the biome's: 0.3 = a third of what grows around"},
                       .get = [read, path] { return Json(int(read(path).amount)); },
                       .set = [write, path](const Json& v) { write(path, [&](Plant& o) { o.amount = Plant::Amount(v.get<int>()); }); }});
        if (grass) number(QString("    height %1").arg(QChar(0x00d7)), "height." + path, path, &Plant::height, 10.0f, "1 = as tall as its file says, 0.4 = mown");
    }
    const auto add = [write](const std::string& path) { write(path, [](Plant&) {}); };
    form.addButtons({{grass ? "Add grass..." : "Add a plant...", "One to grow here, or to change: from a " + QString::fromStdString(extension) + " file",
                      [&shell, extension, add] {
                          if (const auto path = pickAsset(&shell, shell, "Add what grows here", extension)) add(*path);
                      }},
                     {"New...", "Makes a new file and adds it", [&shell, extension, add] {
                          const std::string path = askNewAsset(shell, extension);
                          if (path.empty()) return;
                          add(path);
                          shell.editor().openAsset(path, true);
                      }}});
}

std::string askNewAsset(Shell& shell, const std::string& extension, const std::string& folder)
{
    const ve::TypeInfo* type = ve::TypeRegistry::get().ofAsset(extension);
    if (!type) return {};
    const std::string in = folder.empty() ? type->asset.folder : folder;
    std::error_code ec;
    std::filesystem::create_directories(shell.session().project().assets() / in, ec); // (the dialog starts there)
    const std::string path = askAssetPath(shell, "New " + QString::fromStdString(type->asset.title).toLower(), in + "/new" + extension, "", extension);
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
        shell.showEditorOf(ed.asset().path());
    });
}

} // namespace veditor
