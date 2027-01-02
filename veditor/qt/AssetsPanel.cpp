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

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QStyle>
#include <QTextLayout>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>

#include <utility>

namespace veditor {

namespace {

using ve::AssetFile;
using ve::AssetType;
using ve::FieldInfo;
using ve::FieldKind;
using ve::Json;

constexpr int kPath = Qt::UserRole, kFolder = Qt::UserRole + 1, kPictured = Qt::UserRole + 2;
constexpr int kPicture = 128; ///< tiles' pictures are made at this size (pixels)
constexpr int kHeadPicture = 64; ///< the picture over the details (pixels)

QString leaf(const std::string& path) { return QString::fromStdString(path.substr(path.rfind('/') + 1)); }

/// What a tile calls a file. The extension is left out where the tag on the tile says what it is; kinds
/// that have a picture of their own instead keep it.
QString tileName(const std::string& path)
{
    const QString name = leaf(path);
    const AssetType type = ve::assetTypeOf(path);
    const bool tagged = type != AssetType::Model && type != AssetType::Texture && type != AssetType::Prefab && type != AssetType::Other;
    const qsizetype dot = name.lastIndexOf('.');
    return tagged && dot > 0 ? name.left(dot) : name;
}

/// A name on at most two lines, cut off at the end of the second. It may break anywhere: file names have few spaces.
QString twoLines(const QString& name, const QFont& font, int width)
{
    QTextLayout layout(name, font);
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    if (line.isValid()) line.setLineWidth(width);
    const int first = line.isValid() ? line.textLength() : int(name.size());
    layout.endLayout();
    if (first >= name.size()) return name;
    return name.left(first).trimmed() + "\n" + QFontMetrics(font).elidedText(name.mid(first), Qt::ElideRight, width);
}

/// Text that may break after the separators of a path, for labels that only break between words.
QString breakable(QString text)
{
    for (const char c : {'/', '_', '-', '.'}) text.replace(QChar(c), QString(QChar(c)) + QChar(0x200b));
    return text;
}

QColor colorOf(uint32_t c) // (ABGR)
{
    return QColor(int(c & 0xff), int(c >> 8 & 0xff), int(c >> 16 & 0xff));
}

/// A slider that goes to where it is clicked.
class SeekSlider : public QSlider {
public:
    SeekSlider() : QSlider(Qt::Horizontal) {}

protected:
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton) setValue(QStyle::sliderValueFromPosition(minimum(), maximum(), int(e->position().x()), width()));
        QSlider::mousePressEvent(e); // (the handle is under the mouse now: a drag goes on from there)
    }
};

/// Kinds of files that go into the scene when they are opened. (Others can be dragged there: ve::Editor::canPlace.)
bool placeable(AssetType t) { return t == AssetType::Model || t == AssetType::Prefab || t == AssetType::Audio || t == AssetType::Texture; }
bool hasEditor(AssetType t) { return t == AssetType::Material || t == AssetType::Biome || t == AssetType::SubBiome || t == AssetType::Foliage || t == AssetType::Grass || t == AssetType::Custom; }

QPixmap emptyTile()
{
    QPixmap tile(kPicture, kPicture);
    tile.fill(Qt::transparent);
    return tile;
}

/// The tile of a file without a picture: its type's tag.
QPixmap badge(const std::string& path)
{
    const ve::AssetKind kind = ve::assetKindOf(path);
    static std::map<std::pair<std::string, uint32_t>, QPixmap> made;
    auto [it, added] = made.try_emplace({kind.badge, kind.color});
    if (!added) return it->second;
    QPixmap tile = emptyTile();
    QPainter p(&tile);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor color = colorOf(kind.color);
    QColor fill = color;
    fill.setAlpha(45);
    p.setBrush(fill);
    p.setPen(QPen(color, 2));
    p.drawRoundedRect(QRect(10, 10, kPicture - 20, kPicture - 20), 10, 10);
    QFont font = p.font();
    font.setPixelSize(28);
    font.setBold(true);
    p.setFont(font);
    p.drawText(tile.rect(), Qt::AlignCenter, QString::fromStdString(kind.badge));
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
        setTextElideMode(Qt::ElideRight);
        setWordWrap(false); // (the names come with their line breaks: twoLines)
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

/// The kinds of files that can be made, a menu for each category (World, Audio, a game's own).
/// @param folder where they are made; "" = each kind's usual folder
void fillNew(Shell& shell, QMenu& menu, const std::string& folder)
{
    std::map<std::string, QMenu*> categories;
    for (const ve::TypeInfo* type : ve::TypeRegistry::get().assetTypes()) { // (sorted by category)
        QMenu*& category = categories[type->category];
        if (!category) category = menu.addMenu(QString::fromStdString(type->category));
        const std::string extension = type->asset.extension;
        QAction* action = category->addAction(QString::fromStdString(type->asset.title) + "...", [&shell, extension, folder] {
            const std::string path = askNewAsset(shell, extension, folder);
            if (path.empty()) return;
            shell.editor().openAsset(path);
            shell.editor().browseTo(path);
        });
        action->setObjectName("new" + QString::fromStdString(extension));
        action->setToolTip("A " + QString::fromStdString(extension) + " file");
        action->setEnabled(shell.editor().mode() == ve::Editor::Mode::Edit);
    }
}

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
        fillTypes();
        auto* size = new QSlider(Qt::Horizontal);
        size->setRange(40, kPicture);
        size->setMaximumWidth(120);
        size->setToolTip("Thumbnail size.");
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
        m_tiles->setMinimumWidth(150);
        m_details = new Form(shell);
        m_details->setObjectName("assetDetails");
        m_details->setMinimumWidth(320);
        auto* split = new QSplitter;
        split->setHandleWidth(2);
        split->addWidget(m_folders);
        split->addWidget(m_tiles);
        split->addWidget(m_details);
        split->setStretchFactor(1, 1);
        split->setSizes({180, 600, 320});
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
            m_requests = m_editor.browseRequests(); // (our own)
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
        shell.every(0.05, this, [this] { showPlayer(); });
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
        if (std::exchange(m_requests, m_editor.browseRequests()) != m_editor.browseRequests()) reveal(m_editor.browsedAsset()); // (a button somewhere else)
        if (!isVisible()) return;
        m_editor.assetFiles(); // (keeps the list fresh)
        if (m_version != m_editor.assetListVersion()) {
            m_version = m_editor.assetListVersion();
            fillTypes();
            fillFolders();
            fillTiles();
        }
        showPictures();
        m_details->refresh();
    }

    /// The types to filter by: the built-in ones, and those that the engine and the game's code register.
    void fillTypes()
    {
        std::vector<std::pair<QString, QVariant>> types{{"All types", -1}};
        for (int t = 0; t <= int(AssetType::Other); ++t) {
            if (AssetType(t) != AssetType::Custom) {
                types.push_back({ve::assetTypeName(AssetType(t)), t});
                continue;
            }
            for (const ve::TypeInfo* type : ve::TypeRegistry::get().assetTypes())
                if (ve::assetTypeOf(type->asset.extension) == AssetType::Custom) types.push_back({QString::fromStdString(type->asset.title), QString::fromStdString(type->asset.extension)});
        }
        if (int(types.size()) == m_type->count() && std::all_of(types.begin(), types.end(), [this](const auto& t) { return m_type->findData(t.second) >= 0; })) return;
        const QVariant now = m_type->currentData();
        const QSignalBlocker quiet(m_type);
        m_type->clear();
        for (const auto& [name, kind] : types) m_type->addItem(name, kind);
        m_type->setCurrentIndex(std::max(m_type->findData(now), 0));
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

    /// The folder a folder is in ("" = the assets themselves).
    static std::string above(const std::string& folder)
    {
        const size_t slash = folder.rfind('/');
        return slash == std::string::npos ? std::string() : folder.substr(0, slash);
    }

    void fillTiles()
    {
        m_filling = true;
        const int scrolled = m_tiles->verticalScrollBar()->value();
        const std::string shown = std::exchange(m_tilesOf, m_folder + "\n" + m_search->text().toStdString() + "\n" + std::to_string(m_type->currentIndex()));
        m_tiles->clear();
        const QStringList words = m_search->text().split(' ', Qt::SkipEmptyParts);
        const QVariant chosen = m_type->currentData();
        const std::string extension = chosen.typeId() == QMetaType::QString ? chosen.toString().toStdString() : std::string(); // (a registered type)
        const int type = extension.empty() ? chosen.toInt() : int(AssetType::Custom);
        auto add = [this](const std::string& path, const QPixmap& tile, bool folder) {
            auto* item = new QListWidgetItem(tileIcon(tile), QString(), m_tiles);
            item->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
            item->setData(kPath, QString::fromStdString(path));
            item->setData(kFolder, folder);
            item->setToolTip(QString::fromStdString(path));
            if (folder) item->setFlags(item->flags() & ~Qt::ItemIsDragEnabled);
            layOut(item);
            return item;
        };
        if (words.isEmpty() && type < 0 && m_folders->isHidden() && !m_folder.empty()) add(above(m_folder), folderTile(), true)->setToolTip("The folder above");
        if (words.isEmpty() && type < 0)
            for (const std::string& f : m_editor.assetFolders())
                if (!f.empty() && above(f) == m_folder) add(f, folderTile(), true);
        QListWidgetItem* selected = nullptr;
        int found = 0;
        for (const AssetFile& f : m_editor.assetFiles()) {
            if (type >= 0 && (int(f.type) != type || !f.path.ends_with(extension))) continue;
            const QString path = QString::fromStdString(f.path);
            const bool here = words.isEmpty() ? f.folder == m_folder : std::all_of(words.begin(), words.end(), [&](const QString& w) { return path.contains(w, Qt::CaseInsensitive); });
            if (!here) continue;
            ++found;
            const auto made = m_pictures.find(f.path);
            QListWidgetItem* item = add(f.path, made != m_pictures.end() ? made->second : badge(f.path), false);
            item->setData(kPictured, made != m_pictures.end());
            if (f.path == m_selected) selected = item;
        }
        if (selected) m_tiles->setCurrentItem(selected);
        if (shown == m_tilesOf) m_tiles->verticalScrollBar()->setValue(scrolled);
        // A search looks in every folder: none is the open one meanwhile.
        const auto at = m_folderItems.find(m_folder);
        QTreeWidgetItem* open = words.isEmpty() && at != m_folderItems.end() ? at->second : nullptr;
        if (open != m_folders->currentItem()) m_folders->setCurrentItem(open);
        if (!open) m_folders->clearSelection();
        const int files = int(m_editor.assetFiles().size());
        m_count->setText(words.isEmpty() ? QString(files == 1 ? "%1 file" : "%1 files").arg(files) : QString(found == 1 ? "%1 result in all assets" : "%1 results in all assets").arg(found));
        m_filling = false;
    }

    void setTileSize(int pixels)
    {
        m_tiles->setIconSize({pixels, pixels});
        m_tiles->setGridSize({pixels + 26, pixels + 18 + 2 * m_tiles->fontMetrics().lineSpacing()});
        for (int row = 0; row < m_tiles->count(); ++row) layOut(m_tiles->item(row));
    }

    /// Fits a tile's size and name to the size of the pictures.
    void layOut(QListWidgetItem* item)
    {
        const std::string path = item->data(kPath).toString().toStdString();
        item->setSizeHint(m_tiles->gridSize() - QSize(4, 4));
        item->setText(twoLines(!item->data(kFolder).toBool() ? tileName(path) : !m_folder.empty() && path == above(m_folder) ? QString("..") : leaf(path), m_tiles->font(), m_tiles->iconSize().width() + 10));
    }

    /// A narrow panel keeps its files: the folders go (they are among the tiles too, with ".." to go up).
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        const bool wide = width() >= 620;
        if (wide != m_folders->isHidden()) return;
        m_folders->setVisible(wide);
        fillTiles();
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
            m_picture->setPixmap(made->second.scaled(kHeadPicture, kHeadPicture, Qt::KeepAspectRatio, Qt::SmoothTransformation));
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
            addNewMenu(menu, path);
            menu.addAction("Show in Explorer", [show, folder = assets / path] { show(folder); });
        } else if (item) {
            const std::string path = item->data(kPath).toString().toStdString();
            if (const QString what = actionName(path); !what.isEmpty()) menu.addAction(what, [this, path] { use(path); })->setEnabled(editing());
            if (!placeable(ve::assetTypeOf(path)) && ve::Editor::canPlace(path))
                menu.addAction("Add to the scene", [this, path] { m_editor.placeAsset(path, m_editor.placePoint()); })->setEnabled(editing());
            if (canPreview(path)) menu.addAction("Preview", [this, path] { previewAsset(m_shell, path); });
            menu.addAction("Copy path", [path] { QApplication::clipboard()->setText(QString::fromStdString(path)); });
            menu.addAction("Show in Explorer", [this, show, path] {
                try {
                    show(m_shell.engine().assets().resolve(path).parent_path());
                } catch (const std::exception&) { // (deleted since)
                }
            });
        } else {
            addNewMenu(menu, m_folder);
            menu.addSeparator();
            menu.addAction("Show in Explorer", [show, folder = assets / m_folder] { show(folder); });
            menu.addAction(m_shell.action("asset.refresh"));
        }
        m_shell.refreshCommands();
        menu.exec(m_tiles->viewport()->mapToGlobal(at));
    }

    void addNewMenu(QMenu& menu, const std::string& folder)
    {
        QMenu* made = menu.addMenu("New");
        made->setObjectName("assetNew");
        made->setEnabled(editing());
        fillNew(m_shell, *made, folder);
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
        const bool can = path && ve::Editor::canPlace(*path) && editing();
        m_editor.showDropPoint(can && what == Viewport::Drag::Over ? std::optional(m_editor.pointUnder(pixel)) : std::nullopt);
        if (can && what == Viewport::Drag::Drop) m_editor.placeAsset(*path, m_editor.pointUnder(pixel));
        return can;
    }

    // -- Details ------------------------------------------------------------------

    /// Plays the selected sound, or pauses it.
    void listen(const std::string& path)
    {
        if (m_player.playing()) m_player.pause();
        else {
            try {
                if (!m_player.isOpen()) {
                    const auto clip = m_shell.engine().assets().loadAudio(path);
                    if (!clip || !m_player.open(*clip)) return m_editor.showStatus(ve::failureText("play " + path, m_shell.engine().audio().available() ? "the file is damaged or its format isn't supported" : "no audio device was found"));
                    m_heard = path;
                }
                m_player.play();
            } catch (const std::exception& e) {
                m_editor.showStatus(ve::failureText("play " + path, e.what()));
            }
        }
        showPlayer();
    }

    /// Where the sound is, over the whole width: a slider to go elsewhere, and the time.
    QWidget* seekRow()
    {
        auto* holder = new QWidget;
        auto* row = new QHBoxLayout(holder);
        row->setContentsMargins(10, 0, 10, 8);
        m_seek = new SeekSlider;
        m_seek->setObjectName("assetSeek");
        m_seek->setToolTip("Playback position. Click or drag to jump.");
        m_time = new QLabel;
        m_time->setObjectName("assetTime");
        connect(m_seek, &QSlider::valueChanged, this, [this](int ms) { // (by the user: showPlayer blocks it)
            m_player.seek(float(ms) / 1000.0f);
            showPlayer();
        });
        row->addWidget(m_seek, 1);
        row->addWidget(m_time);
        return holder;
    }

    void showPlayer()
    {
        if (!m_listen || !m_seek) return;
        const bool open = m_player.isOpen(), playing = m_player.playing();
        m_listen->setText(playing ? "Pause" : "Listen");
        m_stop->setEnabled(open && (playing || m_player.position() > 0.0f));
        m_seek->setEnabled(open && m_player.length() > 0.0f);
        const QSignalBlocker quiet(m_seek);
        m_seek->setRange(0, std::max(int(m_player.length() * 1000.0f), 1));
        if (!m_seek->isSliderDown()) m_seek->setValue(int(m_player.position() * 1000.0f));
        const auto time = [](float seconds) { return QString("%1:%2").arg(int(seconds) / 60).arg(int(seconds) % 60, 2, 10, QChar('0')); };
        m_time->setText(open ? time(m_player.position()) + " / " + time(m_player.length()) : QString());
    }

    void fillDetails()
    {
        m_details->clear();
        m_details->onDone = nullptr;
        m_picture = nullptr;
        m_pictured = false;
        m_listen = m_stop = nullptr;
        m_seek = nullptr;
        m_time = nullptr;
        if (m_heard != m_selected) { // (its buttons go: it would play on with nothing to stop it)
            m_player.close();
            m_heard.clear();
        }
        if (m_selected.empty()) {
            auto* hint = new QLabel("Select an asset to see its details.\n\nDouble-click an asset to open it or add it to the scene. Drag it into the view or onto a field to use it.");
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
        m_picture->setPixmap(badge(path).scaled(kHeadPicture, kHeadPicture, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        auto* text = new QLabel(about(path));
        text->setWordWrap(true);
        text->setMinimumWidth(60); // (a long name wraps instead of pushing the page over its edge)
        text->setToolTip(QString::fromStdString(path));
        auto* copy = new QAction("Copy path", text); // (the text has invisible places to break at: not for copying)
        connect(copy, &QAction::triggered, text, [path] { QApplication::clipboard()->setText(QString::fromStdString(path)); });
        text->addAction(copy);
        text->setContextMenuPolicy(Qt::ActionsContextMenu);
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
        if (canPreview(path)) {
            auto* b = new QPushButton("Preview");
            b->setObjectName("assetPreview");
            b->setToolTip("Opens the asset in its own window, with its levels of detail.");
            connect(b, &QPushButton::clicked, this, [this, path] { previewAsset(m_shell, path); }, Qt::QueuedConnection);
            buttons->addWidget(b);
        }
        if (type == AssetType::Audio) {
            m_listen = new QPushButton("Listen");
            m_listen->setObjectName("assetListen");
            connect(m_listen, &QPushButton::clicked, this, [this, path] { listen(path); });
            buttons->addWidget(m_listen);
            m_stop = new QPushButton("Stop");
            m_stop->setObjectName("assetStop");
            connect(m_stop, &QPushButton::clicked, this, [this] {
                m_player.stop();
                showPlayer();
            });
            buttons->addWidget(m_stop);
        }
        buttons->addStretch(1);
        column->addLayout(buttons);
        column->addStretch(1);
        row->addWidget(m_picture, 0, Qt::AlignTop);
        row->addLayout(column, 1);
        m_details->addWidget(head);
        if (type == AssetType::Audio) m_details->addWidget(seekRow());
        showPlayer();
        addImportSettings(path, type);
        m_details->refresh();
    }

    QString about(const std::string& path) const
    {
        QString text = "<b>" + breakable(leaf(path)).toHtmlEscaped() + "</b><br>" + QString::fromStdString(ve::assetKindOf(path).title);
        const std::vector<AssetFile>& files = m_editor.assetFiles();
        const auto file = std::find_if(files.begin(), files.end(), [&](const AssetFile& f) { return f.path == path; });
        if (file != files.end()) text += ", " + locale().formattedDataSize(qint64(file->bytes), 1, QLocale::DataSizeTraditionalFormat);
        const QString dim = "<br><span style='color:" + colors::kDim.name() + "'>";
        text += dim + breakable(QString::fromStdString(path)).toHtmlEscaped() + "</span>";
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
            value(s, "Texture type", {.name = "type", .kind = FieldKind::Enum, .enumNames = {"Color", "Data", "Normal map"}, .tooltip = "What the image contains. By default this follows from the file name, such as _normal or _rough."}, &ve::TextureSettings::type);
            value(s, "Mipmaps", {.name = "mipmaps", .kind = FieldKind::Bool, .tooltip = "Creates smaller copies for use at a distance. Turn off for interface images and pixel art."}, &ve::TextureSettings::mipmaps);
            value(s, "Compress", {.name = "compress", .kind = FieldKind::Bool, .tooltip = "Uses much less graphics memory, at a small loss of quality."}, &ve::TextureSettings::compress);
            choice(s, "Maximum size", "maxSize", {0, 64, 128, 256, 512, 1024, 2048, 4096, 8192}, "px", "Larger images are shrunk to this width or height.", &ve::TextureSettings::maxSize);
            m_details->addValue({.label = "Cutout edges",
                                 .field = {.name = "alphaMode", .kind = FieldKind::Enum, .enumNames = {"Automatic", "Average", "Preserve coverage"}, .tooltip = "Preserve coverage keeps leaves and fences from thinning out at a distance."},
                                 .get = [s] { return Json(s->settings.alphaCutoff < 0.0f ? 0 : s->settings.alphaCutoff == 0.0f ? 1 : 2); },
                                 .set = [s](const Json& v) {
                                     s->settings.alphaCutoff = v == 0 ? -1.0f : v == 1 ? 0.0f : 0.5f;
                                     s->changed = true;
                                 }});
            value(s, "Cutout threshold", {.name = "alphaCutoff", .kind = FieldKind::Float, .min = -1.0f, .max = 1.0f, .speed = 0.01f, .tooltip = "Parts with less opacity than this are left out."}, &ve::TextureSettings::alphaCutoff, [s] { return s->settings.alphaCutoff > 0.0f; });
            value(s, "Filter", {.name = "filter", .kind = FieldKind::Enum, .enumNames = {"Smooth", "Pixelated"}, .tooltip = "How the image looks up close. Pixelated keeps hard pixel edges."}, &ve::TextureSettings::filter);
            value(s, "Tiling", {.name = "wrap", .kind = FieldKind::Enum, .enumNames = {"Repeat", "Clamp"}, .tooltip = "Repeat tiles the image over a surface. Clamp stretches its edge pixels."}, &ve::TextureSettings::wrap);
            buttons(path, s, ve::TextureSettings::settingsFile(source), "The texture updates everywhere it is used.", [this, path](const auto& now) { return m_editor.saveTextureSettings(path, now); });
        } else if (type == AssetType::Model) {
            using M = ve::ModelSettings;
            auto s = std::make_shared<Import<M>>(Import<M>{M::forModel(source)});
            m_details->addSection("Import");
            value(s, "Generated LODs", {.name = "autoLods", .kind = FieldKind::Int, .min = 0.0f, .max = 3.0f, .speed = 0.05f, .tooltip = "Number of simplified versions made for use at a distance. Only for models without their own."}, &M::autoLods);
            auto lods = [s] { return s->settings.autoLods > 0; };
            value(s, "Triangles per level", {.name = "lodRatio", .kind = FieldKind::Float, .min = 0.05f, .max = 0.9f, .speed = 0.005f, .tooltip = "Share of triangles each level keeps from the one before. 0.5 halves them."}, &M::lodRatio, lods);
            value(s, "Allowed error", {.name = "lodMaxError", .kind = FieldKind::Float, .min = 0.001f, .max = 0.5f, .speed = 0.001f, .tooltip = "How far a simplified shape may differ from the original, relative to the model's size."}, &M::lodMaxError, lods);
            value(s, "Flat shading", {.name = "lodFaceted", .kind = FieldKind::Bool, .tooltip = "Keeps the flat faces of low-poly models."}, &M::lodFaceted, lods);
            value(s, "Impostor", {.name = "impostor", .kind = FieldKind::Bool, .tooltip = "Replaces the model with a flat picture at a great distance, which is much faster to draw."}, &M::impostor);
            auto flat = [s] { return s->settings.impostor; };
            value(s, "View angles", {.name = "impostorFrames", .kind = FieldKind::Int, .min = 4.0f, .max = 24.0f, .speed = 0.05f, .tooltip = "Number of angles the picture is taken from, per side. More turns smoother and uses more memory."}, &M::impostorFrames, flat);
            choice(s, "Resolution per view", "impostorResolution", {64, 128, 256}, "px", "Size of the picture from each angle. More is sharper and uses more memory.", &M::impostorResolution, flat);
            value(s, "Cutout threshold", {.name = "impostorAlphaCutoff", .kind = FieldKind::Float, .min = 0.05f, .max = 0.95f, .speed = 0.005f, .tooltip = "Parts of the picture with less opacity than this are left out."}, &M::impostorAlphaCutoff, flat);
            m_details->addValue({.label = "Background color", .field = {.name = "impostorBackground", .kind = FieldKind::Color3, .tooltip = "Pick a color close to the model's own to avoid fringes around its outline."},
                                 .get = [s] { return Json{s->settings.impostorBackground.x, s->settings.impostorBackground.y, s->settings.impostorBackground.z}; },
                                 .set = [s](const Json& v) {
                                     s->settings.impostorBackground = {v[0].get<float>(), v[1].get<float>(), v[2].get<float>()};
                                     s->changed = true;
                                 },
                                 .enabled = flat});
            m_details->addSection("Level of detail");
            static constexpr std::array<const char*, 3> kSwitch{"LOD 0 down to", "LOD 1 down to", "LOD 2 down to"};
            for (int i = 0; i < 3; ++i)
                m_details->addValue({.label = kSwitch[size_t(i)],
                                     .field = {.name = "lodSwitches." + std::to_string(i), .kind = FieldKind::Float, .min = 0.0f, .max = 2.0f, .speed = 0.002f,
                                               .tooltip = "Size below which the next level is used, as a share of the view height. "
                                                          "Lower values keep detail longer. Applies to plants, grass and objects along splines."},
                                     .get = [s, i] { return Json(s->settings.lodSwitches[i]); },
                                     .set = [s, i](const Json& v) {
                                         s->settings.lodSwitches[i] = v.get<float>();
                                         s->changed = true;
                                     }});
            value(s, "LODs before impostor", {.name = "meshLevels", .kind = FieldKind::Int, .min = 1.0f, .max = 3.0f, .speed = 0.02f, .tooltip = "Number of model levels used before the impostor takes over."}, &M::meshLevels, flat);
            buttons(path, s, M::settingsFile(source), "Plants and objects along splines update now, other objects the next time they load.", [this, path](const auto& now) { return m_editor.saveModelSettings(path, now); }, [this, path](const auto& now) { return m_editor.saveModelSettings(path, now, true); });
            const std::vector<std::string> slots = m_editor.materialSlots(path);
            if (!slots.empty()) m_details->addSection("Materials");
            for (const std::string& slot : slots)
                m_details->addValue({.label = QString::fromStdString(slot), .field = {.name = "material." + slot, .kind = FieldKind::Asset, .assetFilter = ".material", .tooltip = "Replaces the model's own material. Empty uses the model's."},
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
            value(s, "Compress", {.name = "compress", .kind = FieldKind::Bool, .tooltip = "Stores the sound as Ogg Vorbis, which takes much less space."}, &A::compress);
            value(s, "Quality", {.name = "quality", .kind = FieldKind::Float, .min = -0.1f, .max = 1.0f, .speed = 0.005f, .tooltip = "Higher sounds better and takes more space."}, &A::quality, [s] { return s->settings.compress; });
            value(s, "Mono", {.name = "mono", .kind = FieldKind::Bool, .tooltip = "Mixes the sound to one channel. Recommended for sounds placed in the world."}, &A::mono);
            choice(s, "Sample rate", "sampleRate", {0, 22050, 32000, 44100, 48000}, "Hz", "Lower takes less space and loses high tones.", &A::sampleRate);
            buttons(path, s, A::settingsFile(source), "Applies the next time the sound is processed.", [this, path](const auto& now) { return m_editor.saveAudioSettings(path, now); });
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
    void choice(std::shared_ptr<Import<Settings>> s, const char* label, const char* name, std::vector<uint32_t> choices, const std::string& unit, const std::string& tip, uint32_t Settings::*member, std::function<bool()> enabled = {})
    {
        std::vector<std::string> names;
        for (const uint32_t c : choices) names.push_back(c == 0 ? "Original" : std::to_string(c) + " " + unit);
        m_details->addValue({.label = label, .field = {.name = name, .kind = FieldKind::Enum, .enumNames = names, .tooltip = tip},
                             .get = [s, member, choices] { return Json(int(std::lower_bound(choices.begin(), choices.end() - 1, s->settings.*member) - choices.begin())); },
                             .set = [s, member, choices](const Json& v) {
                                 s->settings.*member = choices[v.get<size_t>()];
                                 s->changed = true;
                             },
                             .enabled = std::move(enabled)});
    }

    template <class Settings, class Save>
    void buttons(const std::string& path, std::shared_ptr<Import<Settings>> s, const std::filesystem::path& file, const QString& effect, Save save, std::type_identity_t<std::function<bool(const Settings&)>> process = {})
    {
        auto* holder = new QWidget;
        auto* grid = new QGridLayout(holder); // (two side by side: four would be wider than the panel)
        grid->setContentsMargins(0, 6, 0, 0);
        grid->setSpacing(4);
        std::vector<QPushButton*> needChange;
        int place = 0;
        auto add = [&](const char* id, const char* text, const QString& tip, std::function<void()> run, bool change) {
            auto* b = new QPushButton(text);
            b->setObjectName(QString("import.") + id);
            b->setToolTip(tip);
            b->setMinimumWidth(30);
            grid->addWidget(b, place / 2, place % 2);
            ++place;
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
        add("Save", "Save", "Saves the import settings. " + effect, [s, save] { save(s->settings); }, true);
        if (process) add("Save and cook", "Save and process", "Saves and processes the model now. This can take a while.", [s, process] { process(s->settings); }, true);
        add("Revert", "Revert", "Discards changes since the last save.", [] {}, true);
        std::error_code ec;
        add("Defaults", "Defaults", "Removes the import settings file (" + name + ") and uses the defaults.", [this, path] { m_editor.resetAssetSettings(path); }, false)->setEnabled(std::filesystem::exists(file, ec));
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
    ve::ClipPlayer m_player{m_shell.engine().audio()};       ///< the sound listened to
    std::string m_heard;            ///< its asset path ("" = none)
    QPushButton *m_listen = nullptr, *m_stop = nullptr; ///< in a sound's details, as the next two
    QSlider* m_seek = nullptr;
    QLabel* m_time = nullptr;
    bool m_pictured = false;        ///< it shows the file, not its type
    std::string m_folder;           ///< the one shown ("" = the top)
    std::string m_selected;         ///< asset path
    uint32_t m_requests = 0;        ///< Editor::browseRequests() shown
    std::string m_tilesOf;          ///< what the tiles were filled for
    std::map<std::string, QTreeWidgetItem*> m_folderItems;
    std::map<std::string, QPixmap> m_pictures;
    uint32_t m_version = 0;
    bool m_filling = false;
};

void addCommands(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    shell.addCommand({.menu = "Assets", .text = "New", .fill = [&shell](QMenu& menu) { fillNew(shell, menu, {}); }});
    shell.addCommand({.id = "asset.refresh", .menu = "Assets", .text = "Refresh", .tip = "Looks for new and changed files now. This also happens every few seconds.", .separator = true, .run = [&ed] { ed.refreshAssetBrowser(); }});
}

} // namespace

void goToAsset(Shell& shell, const std::string& path, const QWidget* from)
{
    ve::Editor& editor = shell.editor();
    if (!shell.engine().assets().exists(path)) return editor.showStatus(ve::failureText("open " + path, "the file doesn't exist"));
    shell.showPanel("assets");
    editor.browseTo(path);
    const QWidget* asset = shell.panel("asset");
    if (hasEditor(ve::assetTypeOf(path))) editor.openAsset(path, asset && from && asset->isAncestorOf(from));
}

void addAssets(Shell& shell)
{
    addCommands(shell); // (the panel's menu has them)
    shell.addPanel({.id = "assets", .title = "Assets", .area = Area::Bottom, .make = [](Shell& s) { return new AssetsPanel(s); }});
}

} // namespace veditor
