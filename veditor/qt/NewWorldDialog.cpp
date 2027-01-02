#include "NewWorldDialog.hpp"

#ifdef VE_WORLD_BUILDER

#include "Theme.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/FileSystem.hpp>
#include <ve/core/Log.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/world/Terrain.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <random>
#include <set>

namespace veditor {

namespace {

ve::Terrain* sceneTerrain(Shell& shell) { return ve::Terrain::find(shell.engine().scene()); }

/// A biome file and the name of its biome.
struct BiomeFile {
    std::string path, name;
};

std::vector<BiomeFile> biomeFiles(Shell& shell)
{
    // (From the disk: the editor's own list of assets may not be read yet.)
    std::set<std::string> paths;
    for (const auto& root : shell.engine().assets().searchPaths())
        for (const auto& file : ve::vfs::list(root, true))
            if (file.extension() == ".biome") paths.insert(file.lexically_relative(root).generic_string());
    std::vector<BiomeFile> out;
    for (const std::string& path : paths)
        if (const std::string name = ve::loadBiomeAsset(path).name; !name.empty()) out.push_back({path, name});
    return out;
}

} // namespace

std::optional<NewWorldAnswer> askNewWorld(Shell& shell, const ve::worldbuilder::WorldMap& map)
{
    QDialog dialog(&shell);
    dialog.setObjectName("newWorld");
    dialog.setWindowTitle("New world");
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout;
    layout->addLayout(form);
    auto* name = new QLineEdit;
    name->setObjectName("newWorld.name");
    name->setPlaceholderText("highlands");
    form->addRow("Name", name);
    auto* size = new QComboBox;
    size->setObjectName("newWorld.size");
    for (const int km : {1, 2, 4, 8}) size->addItem(QString("%1 × %1 km").arg(km), km * 1024);
    size->setCurrentIndex(2);
    size->setToolTip("Larger worlds take longer to bake and need more disk space. The size can't be changed later.");
    form->addRow("Size", size);
    auto* highest = new QSpinBox;
    highest->setObjectName("newWorld.highest");
    highest->setRange(50, 5000);
    highest->setSingleStep(50);
    highest->setValue(600);
    highest->setSuffix(" m");
    highest->setToolTip("Height limit for mountains.");
    form->addRow("Maximum height", highest);

    const std::vector<BiomeFile> files = biomeFiles(shell);
    layout->addWidget(new QLabel("Biomes"));
    auto* hint = new QLabel(files.empty() ? "This project has no biomes yet. You can add some later with Assets > New > Biome." : "The first selected biome covers the whole world to begin with.");
    hint->setObjectName("dim");
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* list = new QListWidget;
    list->setObjectName("newWorld.biomes");
    const ve::Terrain* terrain = sceneTerrain(shell);
    for (const BiomeFile& f : files) {
        auto* row = new QListWidgetItem(QString::fromStdString(f.name + "    " + f.path), list);
        const bool used = terrain && std::any_of(terrain->biomes.begin(), terrain->biomes.end(), [&](const ve::TerrainBiome& b) { return b.asset == f.path; });
        row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        row->setCheckState(used ? Qt::Checked : Qt::Unchecked);
    }
    layout->addWidget(list);
    list->ensurePolished();
    if (files.empty()) list->hide();
    else list->setFixedHeight(std::min(list->count(), 10) * list->sizeHintForRow(0) + 2 * list->frameWidth() + 4); // (more rows scroll)
    auto* use = new QCheckBox("Bake and use in the open scene");
    use->setObjectName("newWorld.use");
    use->setChecked(!terrain || terrain->heightmap.empty());
    use->setToolTip("Bakes the world, then gives its ground, size and biomes to the scene's terrain, or adds a terrain. The change to the scene can be undone.");
    layout->addWidget(use);
    auto* wrong = new QLabel;
    wrong->setObjectName("newWorld.wrong");
    wrong->setWordWrap(true);
    wrong->setMinimumHeight(2 * wrong->fontMetrics().lineSpacing()); // (room for a message: the dialog keeps its size)
    wrong->setStyleSheet("color: " + colors::kError.name());
    layout->addWidget(wrong);
    layout->addStretch(1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Create");
    layout->addWidget(buttons);

    const auto answer = [&] {
        NewWorldAnswer a;
        a.world.name = name->text().trimmed().toStdString();
        a.world.size = float(size->currentData().toInt());
        a.world.highest = float(highest->value());
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->checkState() == Qt::Checked) {
                a.world.biomes.push_back(files[size_t(i)].name);
                a.biomes.push_back(files[size_t(i)].path);
            }
        a.useInScene = use->isChecked();
        return a;
    };
    const auto check = [&] {
        const std::string problem = whatIsWrong(map.worldsFolder(), answer().world);
        wrong->setText(name->text().isEmpty() ? QString() : QString::fromStdString(problem));
        buttons->button(QDialogButtonBox::Ok)->setEnabled(problem.empty());
    };
    QObject::connect(name, &QLineEdit::textChanged, &dialog, check);
    QObject::connect(list, &QListWidget::itemChanged, &dialog, check);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    check();
    name->setFocus();
    dialog.resize(460, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;
    NewWorldAnswer a = answer();
    a.world.seed = std::random_device{}() % 100000 + 1;
    return a;
}

void useWorldInScene(Shell& shell, const ve::worldbuilder::WorldMap& map, const std::vector<std::string>& biomes)
{
    ve::Editor& ed = shell.editor();
    if (!map.land() || !map.baked() || ed.mode() != ve::Editor::Mode::Edit) return;
    const std::string label = "Use world " + map.land()->folder().filename().string();
    const auto fill = [&](ve::Terrain& t) {
        map.applyTo(t);
        const auto has = [&](const std::string& name) { return std::any_of(t.biomes.begin(), t.biomes.end(), [&](const ve::TerrainBiome& b) { return b.name == name; }); };
        std::vector<ve::TerrainBiome> more;
        for (const std::string& path : biomes) more.push_back(ve::loadBiomeAsset(path));
        const std::vector<BiomeFile> files = biomeFiles(shell);
        for (const auto& [value, name] : map.land()->recipe().biomes) {
            if (has(name) || std::any_of(more.begin(), more.end(), [&](const ve::TerrainBiome& b) { return b.name == name; })) continue;
            const auto file = std::find_if(files.begin(), files.end(), [&](const BiomeFile& f) { return f.name == name; });
            if (file != files.end()) more.push_back(ve::loadBiomeAsset(file->path));
            else ve::log::warn("World Builder: the project has no biome called \"{}\"", name);
        }
        if (!more.empty()) std::erase_if(t.biomes, [](const ve::TerrainBiome& b) { return b.asset.empty(); }); // (the plain ground it has without any)
        for (ve::TerrainBiome& b : more)
            if (!has(b.name)) t.biomes.push_back(std::move(b));
    };
    if (ve::Terrain* terrain = sceneTerrain(shell)) {
        ed.select(terrain);
        ed.beginChange();
        fill(*terrain);
        ed.endChange(label);
        return;
    }
    ve::Terrain made;
    fill(made);
    ed.createObject(ve::SceneSerializer::serializeObject(made), nullptr, label);
}

} // namespace veditor

#endif
