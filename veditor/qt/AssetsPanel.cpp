// The Assets panel: the project's files with their pictures. Folders on the
// left, the selected file's details and import settings on the right. Files are
// dragged into the view or onto a field, or added with a double-click.

#include "AssetDrag.hpp"
#include "Form.hpp"
#include "Session.hpp"
#include "Shell.hpp"
#include "Theme.hpp"
#include "Viewport.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/core/Engine.hpp>
#include <ve/editor/Editor.hpp>

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QSlider>
#include <QSplitter>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>

namespace veditor {

namespace {

using ve::AssetFile;
using ve::AssetType;
using ve::FieldInfo;
using ve::FieldKind;
using ve::Json;

constexpr int kPath = Qt::UserRole, kFolder = Qt::UserRole + 1, kPictured = Qt::UserRole + 2;
constexpr int kPicture = 128; ///< tiles' pictures are made at this size (pixels)

QString leaf(const std::string& path) { return QString::fromStdString(path.substr(path.rfind('/') + 1)); }

QColor colorOf(AssetType type)
{
    const uint32_t c = ve::assetTypeColor(type); // (ABGR)
    return QColor(int(c & 0xff), int(c >> 8 & 0xff), int(c >> 16 & 0xff));
}

bool placeable(AssetType t) { return t == AssetType::Model || t == AssetType::Prefab || t == AssetType::Audio || t == AssetType::Texture; }
bool hasEditor(AssetType t) { return t == AssetType::Material || t == AssetType::Biome || t == AssetType::SubBiome || t == AssetType::Foliage || t == AssetType::Grass; }

// "Textures" -> "Texture"
QString kindName(AssetType type)
{
    QString name = ve::assetTypeName(type);
    if (type != AssetType::Grass && name.endsWith('s')) name.chop(1);
    return name;
}

QPixmap emptyTile()
{
    QPixmap tile(kPicture, kPicture);
    tile.fill(Qt::transparent);
    return tile;
}

/// The tile of a file without a picture: its type's tag.
QPixmap badge(AssetType type)
{
    static std::map<AssetType, QPixmap> made;
    auto [it, added] = made.try_emplace(type);
    if (!added) return it->second;
    QPixmap tile = emptyTile();
    QPainter p(&tile);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor color = colorOf(type);
    QColor fill = color;
    fill.setAlpha(45);
    p.setBrush(fill);
    p.setPen(QPen(color, 2));
    p.drawRoundedRect(QRect(10, 10, kPicture - 20, kPicture - 20), 10, 10);
    QFont font = p.font();
    font.setPixelSize(28);
    font.setBold(true);
    p.setFont(font);
    p.drawText(tile.rect(), Qt::AlignCenter, ve::assetTypeBadge(type));
    p.end();
    return it->second = tile;
}

QPixmap folderTile()
{
    static const QPixmap made = [] {
        QPixmap tile = emptyTile();
        QPainter p(&tile);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xb8, 0x98, 0x4c));
        p.drawRoundedRect(QRect(14, 26, 48, 30), 6, 6);
        p.setBrush(QColor(0xd9, 0xb6, 0x62));
        p.drawRoundedRect(QRect(14, 38, 100, 66), 6, 6);
        return tile;
    }();
    return made;
}

/// A made thumbnail on a tile, over a checkerboard where it is transparent.
QPixmap picture(const ve::ImagePixels& pixels)
{
    const QImage image(pixels.rgba.data(), pixels.width, pixels.height, pixels.width * 4, QImage::Format_RGBA8888);
    QPixmap tile = emptyTile();
    QPainter p(&tile);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    QSize size = image.size();
    if (size.width() > kPicture || size.height() > kPicture || image.hasAlphaChannel()) size.scale(kPicture, kPicture, Qt::KeepAspectRatio);
    const QRect at(QPoint((kPicture - size.width()) / 2, (kPicture - size.height()) / 2), size);
    for (int y = at.top(); y <= at.bottom(); y += 16)
        for (int x = at.left(); x <= at.right(); x += 16)
            p.fillRect(QRect(x, y, 16, 16).intersected(at), ((x - at.left()) / 16 + (y - at.top()) / 16) % 2 ? QColor(0x3a, 0x3a, 0x3a) : QColor(0x2c, 0x2c, 0x2c));
    p.drawImage(at, image);
    return tile;
}

QIcon tileIcon(const QPixmap& picture)
{
    QIcon icon(picture);
    icon.addPixmap(picture, QIcon::Selected); // (Qt would tint it)
    return icon;
}

class Tiles : public QListWidget {
public:
    Tiles()
    {
        setObjectName("assetTiles");
        setViewMode(QListView::IconMode);
        setMovement(QListView::Static);
        setResizeMode(QListView::Adjust);
        setUniformItemSizes(true);
        setTextElideMode(Qt::ElideMiddle);
        setWordWrap(false);
        setDragEnabled(true);
        setDragDropMode(QAbstractItemView::DragOnly);
        setContextMenuPolicy(Qt::CustomContextMenu);
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    }

protected:
    QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override
    {
        return items.isEmpty() || items.first()->data(kFolder).toBool() ? nullptr : assetDragData(items.first()->data(kPath).toString().toStdString());
    }
};

class AssetsPanel : public QWidget {
public:
    explicit AssetsPanel(Shell& shell) : m_shell(shell), m_editor(shell.editor())
    {
        m_search = new QLineEdit;
        m_search->setObjectName("assetSearch");
        m_search->setPlaceholderText("Search all assets");
        m_search->setClearButtonEnabled(true);
        m_search->setMaximumWidth(260);
        m_type = new QComboBox;
        m_type->addItem("All types", -1);
        for (int t = 0; t <= int(AssetType::Other); ++t) m_type->addItem(ve::assetTypeName(AssetType(t)), t);
        auto* size = new QSlider(Qt::Horizontal);
        size->setRange(40, kPicture);
        size->setMaximumWidth(120);
        size->setToolTip("Size of the tiles");
        m_count = new QLabel;
        m_count->setObjectName("dim");
        auto* top = new QHBoxLayout;
        top->setContentsMargins(8, 6, 8, 6);
        top->addWidget(m_search, 1);
        top->addWidget(m_type);
        top->addWidget(size);
        top->addStretch(1);
        top->addWidget(m_count);

        m_folders = new QTreeWidget;
        m_folders->setObjectName("assetFolders");
        m_folders->setHeaderHidden(true);
        m_folders->setIndentation(14);
        m_tiles = new Tiles;
        m_details = new Form(shell);
        m_details->setObjectName("assetDetails");
        auto* split = new QSplitter;
        split->setHandleWidth(2);
        split->addWidget(m_folders);
        split->addWidget(m_tiles);
        split->addWidget(m_details);
        split->setStretchFactor(1, 1);
        split->setSizes({180, 600, 290});
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->addLayout(top);
        layout->addWidget(split, 1);

        connect(m_search, &QLineEdit::textChanged, this, [this] { fillTiles(); });
        connect(m_type, &QComboBox::currentIndexChanged, this, [this] { fillTiles(); });
        connect(size, &QSlider::valueChanged, this, [this](int pixels) { setTileSize(pixels); });
        size->setValue(72);
        connect(m_folders, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
            if (m_filling || !item) return;
            m_folder = item->data(0, kPath).toString().toStdString();
            if (m_search->text().isEmpty()) fillTiles();
            else m_search->clear(); // (that fills them)
        });
        connect(m_tiles, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
            if (m_filling || !item || item->data(kFolder).toBool()) return;
            m_selected = item->data(kPath).toString().toStdString();
            m_editor.browseTo(m_selected);
            fillDetails();
        });
        connect(m_tiles, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
            const std::string path = item->data(kPath).toString().toStdString();
            if (item->data(kFolder).toBool()) openFolder(path);
            else use(path);
        });
        connect(m_tiles, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) { menu(at); });
        if (ve::AssetThumbnails* pictures = m_editor.thumbnails()) pictures->onPixels = [this](const std::string& path, const ve::ImagePixels& pixels) { m_pictures[path] = picture(pixels); };
        shell.viewport().onDrag = [this](Viewport::Drag what, const QMimeData* dragged, glm::vec2 pixel) { return overView(what, dragged, pixel); };
        fillDetails();
        shell.every(0.2, this, [this] { refresh(); });
    }
    ~AssetsPanel() override
    {
        if (ve::AssetThumbnails* pictures = m_editor.thumbnails()) pictures->onPixels = nullptr;
        m_shell.viewport().onDrag = nullptr;
    }

private:
    bool editing() const { return m_editor.mode() == ve::Editor::Mode::Edit && !m_shell.engine().loading(); }

    void refresh()
    {
        if (m_editor.browsedAsset() != m_selected) reveal(m_editor.browsedAsset()); // ("Show in browser" somewhere else)
        if (!isVisible()) return;
        const std::vector<AssetFile>& files = m_editor.assetFiles(); // (also keeps the list fresh)
        if (m_version != m_editor.assetListVersion()) {
            m_version = m_editor.assetListVersion();
            fillFolders();
            fillTiles();
            m_count->setText(QString("%1 files").arg(files.size()));
        }
        showPictures();
        m_details->refresh();
    }

    // -- Folders and tiles --------------------------------------------------------

    void fillFolders()
    {
        m_filling = true;
        std::set<std::string> open;
        for (const auto& [path, item] : m_folderItems)
            if (item->isExpanded()) open.insert(path);
        const bool first = m_folderItems.empty();
        m_folders->clear();
        m_folderItems.clear();
        for (const std::string& path : m_editor.assetFolders()) { // (sorted: parents before their children)
            const size_t slash = path.rfind('/');
            const auto parent = m_folderItems.find(slash == std::string::npos ? "" : path.substr(0, slash));
            QTreeWidgetItem* item = path.empty() || parent == m_folderItems.end() ? new QTreeWidgetItem(m_folders) : new QTreeWidgetItem(parent->second);
            item->setText(0, path.empty() ? QString("assets") : leaf(path));
            item->setIcon(0, icon("folder", QColor(0xd9, 0xb6, 0x62)));
            item->setData(0, kPath, QString::fromStdString(path));
            m_folderItems[path] = item;
        }
        for (const auto& [path, item] : m_folderItems) item->setExpanded(first ? path.empty() : open.contains(path));
        if (!m_folderItems.contains(m_folder)) m_folder.clear();
        if (const auto it = m_folderItems.find(m_folder); it != m_folderItems.end()) m_folders->setCurrentItem(it->second);
        m_filling = false;
    }

    void openFolder(const std::string& path)
    {
        const auto it = m_folderItems.find(path);
        if (it != m_folderItems.end()) m_folders->setCurrentItem(it->second);
    }

    void fillTiles()
    {
        m_filling = true;
        const int scrolled = m_tiles->verticalScrollBar()->value();
        const std::string shown = std::exchange(m_tilesOf, m_folder + "\n" + m_search->text().toStdString() + "\n" + std::to_string(m_type->currentIndex()));
        m_tiles->clear();
        const QStringList words = m_search->text().split(' ', Qt::SkipEmptyParts);
        const int type = m_type->currentData().toInt();
        auto add = [this](const std::string& path, const QPixmap& tile, bool folder) {
            auto* item = new QListWidgetItem(tileIcon(tile), leaf(path), m_tiles);
            item->setData(kPath, QString::fromStdString(path));
            item->setData(kFolder, folder);
            item->setToolTip(QString::fromStdString(path));
            if (folder) item->setFlags(item->flags() & ~Qt::ItemIsDragEnabled);
            return item;
        };
        if (words.isEmpty() && type < 0)
            for (const std::string& f : m_editor.assetFolders())
                if (!f.empty() && (f.rfind('/') == std::string::npos ? "" : f.substr(0, f.rfind('/'))) == m_folder) add(f, folderTile(), true);
        QListWidgetItem* selected = nullptr;
        for (const AssetFile& f : m_editor.assetFiles()) {
            if (type >= 0 && int(f.type) != type) continue;
            const QString path = QString::fromStdString(f.path);
            const bool here = words.isEmpty() ? f.folder == m_folder : std::all_of(words.begin(), words.end(), [&](const QString& w) { return path.contains(w, Qt::CaseInsensitive); });
            if (!here) continue;
            const auto made = m_pictures.find(f.path);
            QListWidgetItem* item = add(f.path, made != m_pictures.end() ? made->second : badge(f.type), false);
            item->setData(kPictured, made != m_pictures.end());
            if (f.path == m_selected) selected = item;
        }
        if (selected) m_tiles->setCurrentItem(selected);
        if (shown == m_tilesOf) m_tiles->verticalScrollBar()->setValue(scrolled);
        m_filling = false;
    }

    void setTileSize(int pixels)
    {
        m_tiles->setIconSize({pixels, pixels});
        m_tiles->setGridSize({pixels + 26, pixels + 32});
    }

    /// Asks for the pictures of the tiles that can be seen, and shows the ones that are made.
    void showPictures()
    {
        ve::AssetThumbnails* pictures = m_editor.thumbnails();
        if (!pictures) return;
        const QRect seen = m_tiles->viewport()->rect();
        for (int row = 0; row < m_tiles->count(); ++row) {
            QListWidgetItem* item = m_tiles->item(row);
            if (item->data(kFolder).toBool() || item->data(kPictured).toBool()) continue;
            const QRect at = m_tiles->visualItemRect(item);
            if (at.top() > seen.bottom()) break;
            if (!at.intersects(seen)) continue;
            const std::string path = item->data(kPath).toString().toStdString();
            if (const auto made = m_pictures.find(path); made != m_pictures.end()) {
                item->setIcon(tileIcon(made->second));
                item->setData(kPictured, true);
            } else {
                pictures->get(path);
            }
        }
        if (const auto made = m_pictures.find(m_selected); made != m_pictures.end() && m_picture && !m_pictured) {
            m_picture->setPixmap(made->second.scaled(84, 84, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            m_pictured = true;
        }
    }

    void reveal(const std::string& path)
    {
        m_selected = path;
        fillDetails();
        if (path.empty()) return;
        const size_t slash = path.rfind('/');
        m_folder = slash == std::string::npos ? "" : path.substr(0, slash);
        m_filling = true;
        m_search->clear();
        m_type->setCurrentIndex(0);
        openFolder(m_folder);
        m_filling = false;
        fillTiles();
        if (m_tiles->currentItem()) m_tiles->scrollToItem(m_tiles->currentItem());
        m_shell.showPanel("assets");
    }

    // -- Using them ---------------------------------------------------------------

    void use(const std::string& path)
    {
        if (editing()) m_editor.openOrPlaceAsset(path);
    }

    void menu(const QPoint& at)
    {
        QMenu menu;
        const std::filesystem::path assets = m_shell.session().project().assets();
        auto show = [](const std::filesystem::path& folder) { QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdWString(folder.wstring()))); };
        const QListWidgetItem* item = m_tiles->itemAt(at);
        if (item && item->data(kFolder).toBool()) {
            const std::string path = item->data(kPath).toString().toStdString();
            menu.addAction("Open", [this, path] { openFolder(path); });
            menu.addAction("Show in the file manager", [show, folder = assets / path] { show(folder); });
        } else if (item) {
            const std::string path = item->data(kPath).toString().toStdString();
            if (const QString what = actionName(path); !what.isEmpty()) menu.addAction(what, [this, path] { use(path); })->setEnabled(editing());
            menu.addAction("Copy path", [path] { QApplication::clipboard()->setText(QString::fromStdString(path)); });
            menu.addAction("Show in the file manager", [this, show, path] {
                try {
                    show(m_shell.engine().assets().resolve(path).parent_path());
                } catch (const std::exception&) { // (deleted since)
                }
            });
        } else {
            for (const char* id : {"asset.material", "asset.biome", "asset.subbiome", "asset.foliage", "asset.grass"}) menu.addAction(m_shell.action(id));
            menu.addSeparator();
            menu.addAction("Show in the file manager", [show, folder = assets / m_folder] { show(folder); });
            menu.addAction(m_shell.action("asset.refresh"));
        }
        m_shell.refreshCommands();
        menu.exec(m_tiles->viewport()->mapToGlobal(at));
    }

    static QString actionName(const std::string& path)
    {
        const AssetType t = ve::assetTypeOf(path);
        if (t == AssetType::Texture) return "Add to the scene as a decal";
        return placeable(t) ? "Add to the scene" : t == AssetType::Scene ? "Open scene" : hasEditor(t) ? "Edit" : "";
    }

    bool overView(Viewport::Drag what, const QMimeData* dragged, glm::vec2 pixel)
    {
        const auto path = draggedAsset(dragged);
        const bool can = path && placeable(ve::assetTypeOf(*path)) && editing();
        m_editor.showDropPoint(can && what == Viewport::Drag::Over ? std::optional(m_editor.pointUnder(pixel)) : std::nullopt);
        if (can && what == Viewport::Drag::Drop) m_editor.placeAsset(*path, m_editor.pointUnder(pixel));
        return can;
    }

    // -- Details ------------------------------------------------------------------

    void fillDetails()
    {
        m_details->clear();
        m_details->onDone = nullptr;
        m_picture = nullptr;
        m_pictured = false;
        if (m_selected.empty()) {
            auto* hint = new QLabel("Select a file to see it here.\nDouble-click: add it or open it.\nDrag: into the view, or onto a field.");
            hint->setObjectName("dim");
            hint->setMargin(12);
            m_details->addWidget(hint);
            return;
        }
        const std::string path = m_selected;
        const AssetType type = ve::assetTypeOf(path);
        auto* head = new QWidget;
        auto* row = new QHBoxLayout(head);
        row->setContentsMargins(10, 8, 10, 6);
        m_picture = new QLabel;
        m_picture->setPixmap(badge(type).scaled(84, 84, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        auto* text = new QLabel(about(path, type));
        text->setWordWrap(true);
        text->setTextInteractionFlags(Qt::TextSelectableByMouse);
        auto* column = new QVBoxLayout;
        column->setSpacing(6);
        column->addWidget(text);
        auto* buttons = new QHBoxLayout;
        if (const QString what = actionName(path); !what.isEmpty()) {
            auto* b = new QPushButton(placeable(type) ? "Add" : type == AssetType::Scene ? "Open" : "Edit");
            b->setToolTip(what);
            connect(b, &QPushButton::clicked, this, [this, path] { use(path); }, Qt::QueuedConnection);
            buttons->addWidget(b);
        }
        if (type == AssetType::Audio) {
            auto* b = new QPushButton("Listen");
            connect(b, &QPushButton::clicked, this, [this, path] {
                try {
                    if (auto clip = m_shell.engine().assets().loadAudio(path)) m_shell.engine().audio().playOneShot(*clip, {.bus = ve::AudioSystem::kToolBus});
                } catch (const std::exception& e) {
                    m_editor.showStatus(e.what());
                }
            });
            buttons->addWidget(b);
        }
        buttons->addStretch(1);
        column->addLayout(buttons);
        column->addStretch(1);
        row->addWidget(m_picture, 0, Qt::AlignTop);
        row->addLayout(column, 1);
        m_details->addWidget(head);
        addImportSettings(path, type);
        m_details->refresh();
    }

    QString about(const std::string& path, AssetType type) const
    {
        QString text = "<b>" + leaf(path).toHtmlEscaped() + "</b><br>" + kindName(type);
        const std::vector<AssetFile>& files = m_editor.assetFiles();
        const auto file = std::find_if(files.begin(), files.end(), [&](const AssetFile& f) { return f.path == path; });
        if (file != files.end()) text += ", " + locale().formattedDataSize(qint64(file->bytes), 1, QLocale::DataSizeTraditionalFormat);
        const QString dim = "<br><span style='color:" + colors::kDim.name() + "'>";
        text += dim + QString::fromStdString(path).toHtmlEscaped() + "</span>";
        if (const std::string cooked = m_editor.cookedState(path); !cooked.empty()) text += dim + QString::fromStdString(cooked).toHtmlEscaped() + "</span>";
        return text;
    }

    /// What the edited copy of an asset's settings is for: the rows change `settings`, Save writes it.
    template <class Settings>
    struct Import {
        Settings settings;
        bool changed = false;
    };

    void addImportSettings(const std::string& path, AssetType type)
    {
        std::filesystem::path source;
        try {
            source = m_shell.engine().assets().resolve(path);
        } catch (const std::exception&) {
            return;
        }
        if (type == AssetType::Texture) {
            auto s = std::make_shared<Import<ve::TextureSettings>>(Import<ve::TextureSettings>{ve::TextureSettings::forImage(source)});
            m_details->addSection("Import");
            value(s, "Holds", {.name = "type", .kind = FieldKind::Enum, .enumNames = {"Color", "Data (linear)", "Normal map"}, .tooltip = "Without a settings file it follows from the file's name (\"_normal\", \"_rough\"...)"}, &ve::TextureSettings::type);
            value(s, "Mipmaps", {.name = "mipmaps", .kind = FieldKind::Bool, .tooltip = "Smaller copies for far away. Off: UI images, pixel art"}, &ve::TextureSettings::mipmaps);
            value(s, "Compress", {.name = "compress", .kind = FieldKind::Bool}, &ve::TextureSettings::compress);
            choice(s, "Largest side", "maxSize", {0, 64, 128, 256, 512, 1024, 2048, 4096, 8192}, "px", &ve::TextureSettings::maxSize);
            m_details->addValue({.label = "Cut-out mipmaps",
                                 .field = {.name = "alphaMode", .kind = FieldKind::Enum, .enumNames = {"Automatic", "Plain average", "Keep coverage"}, .tooltip = "Keep coverage: cut-out leaves and fences don't thin out far away"},
                                 .get = [s] { return Json(s->settings.alphaCutoff < 0.0f ? 0 : s->settings.alphaCutoff == 0.0f ? 1 : 2); },
                                 .set = [s](const Json& v) {
                                     s->settings.alphaCutoff = v == 0 ? -1.0f : v == 1 ? 0.0f : 0.5f;
                                     s->changed = true;
                                 }});
            value(s, "Cutoff", {.name = "alphaCutoff", .kind = FieldKind::Float, .min = -1.0f, .max = 1.0f, .speed = 0.01f}, &ve::TextureSettings::alphaCutoff, [s] { return s->settings.alphaCutoff > 0.0f; });
            value(s, "Filter", {.name = "filter", .kind = FieldKind::Enum, .enumNames = {"Smooth", "Nearest (pixel art)"}}, &ve::TextureSettings::filter);
            value(s, "Outside 0..1", {.name = "wrap", .kind = FieldKind::Enum, .enumNames = {"Repeat", "Clamp"}}, &ve::TextureSettings::wrap);
            buttons(path, s, ve::TextureSettings::settingsFile(source), "The texture changes everywhere it is used", [this, path](const auto& now) { return m_editor.saveTextureSettings(path, now); });
        } else if (type == AssetType::Model) {
            using M = ve::ModelSettings;
            auto s = std::make_shared<Import<M>>(Import<M>{M::forModel(source)});
            m_details->addSection("Import");
            value(s, "Extra LODs", {.name = "autoLods", .kind = FieldKind::Int, .min = 0.0f, .max = 3.0f, .speed = 0.05f, .tooltip = "Simplified levels for far away, for meshes that have a single level"}, &M::autoLods);
            auto lods = [s] { return s->settings.autoLods > 0; };
            value(s, "Triangles kept", {.name = "lodRatio", .kind = FieldKind::Float, .min = 0.05f, .max = 0.9f, .speed = 0.005f, .tooltip = "The share of the level before that each level keeps"}, &M::lodRatio, lods);
            value(s, "Allowed error", {.name = "lodMaxError", .kind = FieldKind::Float, .min = 0.001f, .max = 0.5f, .speed = 0.001f, .tooltip = "How far a level may stray, as a share of the model's size"}, &M::lodMaxError, lods);
            value(s, "Faceted", {.name = "lodFaceted", .kind = FieldKind::Bool, .tooltip = "Low-poly models: keep the flat faces"}, &M::lodFaceted, lods);
            value(s, "Impostor", {.name = "impostor", .kind = FieldKind::Bool, .tooltip = "A flat picture of the model stands in for it very far away"}, &M::impostor);
            auto flat = [s] { return s->settings.impostor; };
            value(s, "Views per side", {.name = "impostorFrames", .kind = FieldKind::Int, .min = 4.0f, .max = 24.0f, .speed = 0.05f}, &M::impostorFrames, flat);
            choice(s, "Pixels per view", "impostorResolution", {64, 128, 256}, "px", &M::impostorResolution, flat);
            value(s, "Alpha cutoff", {.name = "impostorAlphaCutoff", .kind = FieldKind::Float, .min = 0.05f, .max = 0.95f, .speed = 0.005f}, &M::impostorAlphaCutoff, flat);
            m_details->addValue({.label = "Background", .field = {.name = "impostorBackground", .kind = FieldKind::Color3, .tooltip = "Near the model's average colour: no dark fringes"},
                                 .get = [s] { return Json{s->settings.impostorBackground.x, s->settings.impostorBackground.y, s->settings.impostorBackground.z}; },
                                 .set = [s](const Json& v) {
                                     s->settings.impostorBackground = {v[0].get<float>(), v[1].get<float>(), v[2].get<float>()};
                                     s->changed = true;
                                 },
                                 .enabled = flat});
            buttons(path, s, M::settingsFile(source), "Objects placed or loaded from now on use it", [this, path](const auto& now) { return m_editor.saveModelSettings(path, now); }, [this, path](const auto& now) { return m_editor.saveModelSettings(path, now, true); });
            const std::vector<std::string> slots = m_editor.materialSlots(path);
            if (!slots.empty()) m_details->addSection("Materials");
            for (const std::string& slot : slots)
                m_details->addValue({.label = QString::fromStdString(slot), .field = {.name = "material." + slot, .kind = FieldKind::Asset, .assetFilter = ".material", .tooltip = "A material file in place of the model's own"},
                                     .get = [s, slot] {
                                         const auto it = s->settings.materials.find(slot);
                                         return Json(it == s->settings.materials.end() ? std::string() : it->second);
                                     },
                                     .set = [s, slot](const Json& v) {
                                         if (v.get<std::string>().empty()) s->settings.materials.erase(slot);
                                         else s->settings.materials[slot] = v.get<std::string>();
                                         s->changed = true;
                                     }});
        } else if (type == AssetType::Audio) {
            using A = ve::AudioSettings;
            auto s = std::make_shared<Import<A>>(Import<A>{A::forFile(source)});
            m_details->addSection("Import");
            value(s, "Compress", {.name = "compress", .kind = FieldKind::Bool, .tooltip = "To Ogg Vorbis"}, &A::compress);
            value(s, "Quality", {.name = "quality", .kind = FieldKind::Float, .min = -0.1f, .max = 1.0f, .speed = 0.005f}, &A::quality, [s] { return s->settings.compress; });
            value(s, "Mono", {.name = "mono", .kind = FieldKind::Bool, .tooltip = "Sounds with a place in the world don't need stereo"}, &A::mono);
            choice(s, "Sample rate", "sampleRate", {0, 22050, 32000, 44100, 48000}, "Hz", &A::sampleRate);
            buttons(path, s, A::settingsFile(source), "Used by its next cook", [this, path](const auto& now) { return m_editor.saveAudioSettings(path, now); });
        }
    }

    /// A row for one member of the settings.
    template <class Settings, class T>
    void value(std::shared_ptr<Import<Settings>> s, const char* label, FieldInfo field, T Settings::*member, std::function<bool()> enabled = {})
    {
        FormValue v{.label = label, .field = std::move(field), .enabled = std::move(enabled)};
        if constexpr (std::is_enum_v<T>) v.get = [s, member] { return Json(int(s->settings.*member)); };
        else v.get = [s, member] { return Json(s->settings.*member); };
        v.set = [s, member](const Json& j) {
            if constexpr (std::is_enum_v<T>) s->settings.*member = T(j.get<int>());
            else s->settings.*member = j.get<T>();
            s->changed = true;
        };
        m_details->addValue(std::move(v));
    }
    /// A row for a number that is one of a few (0: the file's own).
    template <class Settings>
    void choice(std::shared_ptr<Import<Settings>> s, const char* label, const char* name, std::vector<uint32_t> choices, const std::string& unit, uint32_t Settings::*member, std::function<bool()> enabled = {})
    {
        std::vector<std::string> names;
        for (const uint32_t c : choices) names.push_back(c == 0 ? "As it is" : std::to_string(c) + " " + unit);
        m_details->addValue({.label = label, .field = {.name = name, .kind = FieldKind::Enum, .enumNames = names},
                             .get = [s, member, choices] { return Json(int(std::lower_bound(choices.begin(), choices.end() - 1, s->settings.*member) - choices.begin())); },
                             .set = [s, member, choices](const Json& v) {
                                 s->settings.*member = choices[v.get<size_t>()];
                                 s->changed = true;
                             },
                             .enabled = std::move(enabled)});
    }

    template <class Settings, class Save>
    void buttons(const std::string& path, std::shared_ptr<Import<Settings>> s, const std::filesystem::path& file, const QString& effect, Save save, std::type_identity_t<std::function<bool(const Settings&)>> cook = {})
    {
        auto* holder = new QWidget;
        auto* row = new QHBoxLayout(holder);
        row->setContentsMargins(0, 6, 0, 0);
        std::vector<QPushButton*> needChange;
        auto add = [&](const char* text, const QString& tip, std::function<void()> run, bool change) {
            auto* b = new QPushButton(text);
            b->setObjectName(QString("import.") + text);
            b->setToolTip(tip);
            row->addWidget(b);
            connect(b, &QPushButton::clicked, this, [this, path, run = std::move(run)] {
                run();
                m_pictures.erase(path); // (its picture is made again)
                m_editor.refreshAssetBrowser();
                fillTiles();
                fillDetails();
            }, Qt::QueuedConnection);
            if (change) needChange.push_back(b);
            return b;
        };
        const QString name = QString::fromStdWString(file.filename().wstring());
        add("Save", "Writes " + name + ". " + effect, [s, save] { save(s->settings); }, true);
        if (cook) add("Save and cook", "Also makes the levels now, which can take a while", [s, cook] { cook(s->settings); }, true);
        add("Revert", "Back to what is saved", [] {}, true);
        std::error_code ec;
        add("Defaults", "Deletes " + name, [this, path] { m_editor.resetAssetSettings(path); }, false)->setEnabled(std::filesystem::exists(file, ec));
        row->addStretch(1);
        for (QPushButton* b : needChange) b->setEnabled(false);
        m_details->onDone = [s, needChange] {
            for (QPushButton* b : needChange) b->setEnabled(s->changed);
        };
        m_details->addWidget(holder);
    }

    Shell& m_shell;
    ve::Editor& m_editor;
    QLineEdit* m_search;
    QComboBox* m_type;
    QLabel* m_count;
    QTreeWidget* m_folders;
    Tiles* m_tiles;
    Form* m_details;
    QLabel* m_picture = nullptr;    ///< in the details
    bool m_pictured = false;        ///< it shows the file, not its type
    std::string m_folder;           ///< the one shown ("" = the top)
    std::string m_selected;         ///< asset path
    std::string m_tilesOf;          ///< what the tiles were filled for
    std::map<std::string, QTreeWidgetItem*> m_folderItems;
    std::map<std::string, QPixmap> m_pictures;
    uint32_t m_version = 0;
    bool m_filling = false;
};

void addCommands(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    for (const auto& [kind, text] : {std::pair{"material", "New material..."}, std::pair{"biome", "New biome..."}, std::pair{"subbiome", "New sub-biome..."}, std::pair{"foliage", "New plant..."}, std::pair{"grass", "New grass..."}})
        shell.addCommand({.id = QString("asset.") + kind, .menu = "Assets", .text = text,
                          .run = [&shell, &ed, extension = std::string(".") + kind] {
                              const std::string path = askNewAsset(shell, extension);
                              if (path.empty()) return;
                              ed.openAsset(path);
                              ed.browseTo(path);
                          },
                          .enabled = [&ed] { return ed.mode() == ve::Editor::Mode::Edit; }});
    shell.addCommand({.id = "asset.refresh", .menu = "Assets", .text = "Look for new files", .tip = "It also does so by itself every few seconds", .separator = true, .run = [&ed] { ed.refreshAssetBrowser(); }});
}

} // namespace

void addAssets(Shell& shell)
{
    addCommands(shell); // (the panel's menu has them)
    shell.addPanel({.id = "assets", .title = "Assets", .area = Area::Bottom, .make = [](Shell& s) { return new AssetsPanel(s); }});
}

} // namespace veditor
