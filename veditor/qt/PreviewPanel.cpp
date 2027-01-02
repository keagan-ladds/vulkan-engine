// One asset on its own, in a window of its own: a model with its levels and
// its impostor as the game would pick them at a distance, what a plant or
// grass is drawn with, a prefab, a material on a ball. Opened from the Assets
// panel (previewAsset). The picture is the engine's (ve::ui::PartsRenderer).

#include "Fields.hpp"
#include "Shell.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/core/Engine.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/gfx/Device.hpp>
#include <ve/render/Impostor.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Prefab.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/ui/IconBaker.hpp>
#include <ve/world/LodModel.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <utility>

namespace veditor {

namespace {

using ve::AssetType;

constexpr float kFov = 60.0f;        // the camera the distances are for (degrees, vertical)
constexpr int kSliderSteps = 1000;

/// What a file is drawn from: itself, or a plant's "mesh".
std::string modelsOf(const std::string& path)
{
    const AssetType type = ve::assetTypeOf(path);
    if (type == AssetType::Model) return path;
    if (type != AssetType::Foliage && type != AssetType::Grass) return {};
    const auto data = ve::DataAssets::get(path);
    return data && data->is_object() ? data->value("mesh", std::string()) : std::string();
}

/// The files of "a.gltf | b_lod0.gltf; b_lod1.gltf".
std::vector<std::string> filesOf(const std::string& models)
{
    std::vector<std::string> out;
    for (const QString& s : QString::fromStdString(models).split(QRegularExpression("[|;]"), Qt::SkipEmptyParts)) out.push_back(s.trimmed().toStdString());
    return out;
}

/// The picture: a drag turns it, the wheel moves it away.
class Picture : public QWidget {
public:
    Picture()
    {
        setObjectName("previewPicture");
        setMinimumSize(240, 180);
        setCursor(Qt::OpenHandCursor);
    }
    std::function<void(QPointF)> onTurn;  ///< pixels
    std::function<void(float)> onWheel;   ///< notches, > 0 = nearer
    QImage image;                         ///< transparent where nothing is
    QString message;                      ///< instead of a picture

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        QLinearGradient back(0, 0, 0, height());
        back.setColorAt(0.0, QColor(0x6d, 0x7c, 0x8c));
        back.setColorAt(1.0, QColor(0x3c, 0x3f, 0x42));
        p.fillRect(rect(), back);
        if (!image.isNull()) p.drawImage(rect(), image);
        if (!message.isEmpty()) p.drawText(rect().adjusted(20, 20, -20, -20), Qt::AlignCenter | Qt::TextWordWrap, message);
    }
    void mousePressEvent(QMouseEvent* e) override { m_from = e->position(); }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (e->buttons() & (Qt::LeftButton | Qt::RightButton)) onTurn(e->position() - m_from);
        m_from = e->position();
    }
    void wheelEvent(QWheelEvent* e) override
    {
        onWheel(float(e->angleDelta().y()) / 120.0f);
        e->accept();
    }

private:
    QPointF m_from;
};

class PreviewPanel : public QWidget {
public:
    explicit PreviewPanel(Shell& shell) : m_shell(shell)
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(8, 8, 8, 8);
        m_title = new QLabel;
        m_title->setObjectName("previewTitle");
        m_picture = new Picture;
        m_variant = new QComboBox;
        m_variant->setObjectName("previewVariant");
        m_variant->setToolTip("Variant to show. In a scene, each plant uses one at random.");
        m_level = new QComboBox;
        m_level->setObjectName("previewLevel");
        m_level->setToolTip("Level of detail to show. By distance uses the one the game would draw.");
        for (QComboBox* b : {m_variant, m_level}) b->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        m_slider = new QSlider(Qt::Horizontal);
        m_slider->setRange(0, kSliderSteps);
        m_slider->setToolTip("Distance from the camera. You can also scroll over the picture.");
        m_distance = new NumberBox(0.1);
        m_distance->setObjectName("previewDistance");
        m_distance->setRange(0.01, 100000.0);
        m_distance->setDecimals(2);
        m_distance->setUnit("m");
        m_enlarge = new QCheckBox("Fit to view");
        m_enlarge->setObjectName("previewEnlarge");
        m_enlarge->setToolTip("Magnifies the model to fill the window, to inspect a distant level up close.");
        m_wireframe = new QCheckBox("Wireframe");
        m_wireframe->setObjectName("previewWireframe");
        m_wireframe->setToolTip("Shows the triangles, in a different color for each level.");
        m_wireframe->setEnabled(shell.engine().renderer().device().features().fillModeNonSolid);
        m_info = new QLabel;
        m_info->setObjectName("previewInfo");
        m_info->setTextFormat(Qt::RichText);
        m_info->setWordWrap(true);
        auto* row = new QHBoxLayout;
        row->addWidget(m_variant);
        row->addWidget(m_level);
        row->addWidget(m_slider, 1);
        row->addWidget(m_distance);
        row->addWidget(m_enlarge);
        row->addWidget(m_wireframe);
        layout->addWidget(m_title);
        layout->addWidget(m_picture, 1);
        layout->addLayout(row);
        layout->addWidget(m_info);

        m_picture->onTurn = [this](QPointF by) {
            m_camera.yawDegrees = std::fmod(m_camera.yawDegrees - float(by.x()) * 0.5f, 360.0f);
            m_camera.pitchDegrees = std::clamp(m_camera.pitchDegrees + float(by.y()) * 0.5f, -89.0f, 89.0f);
            m_dirty = true;
        };
        m_picture->onWheel = [this](float notches) { setDistance(m_camera.distance * std::pow(0.87f, notches)); };
        connect(m_slider, &QSlider::valueChanged, this, [this](int v) { setDistance(m_near * std::pow(m_far / m_near, float(v) / kSliderSteps)); });
        m_distance->onChange = [this] { setDistance(float(m_distance->value())); };
        connect(m_enlarge, &QCheckBox::toggled, this, [this] { m_dirty = true; });
        connect(m_wireframe, &QCheckBox::toggled, this, [this] { m_dirty = true; });
        connect(m_level, &QComboBox::currentIndexChanged, this, [this] { m_dirty = true; });
        connect(m_variant, &QComboBox::currentIndexChanged, this, [this] { chooseVariant(); });
        preview({});
        shell.every(0.03, this, [this] { refresh(); });
        // (A material or a setting changed elsewhere, an impostor that was compressed meanwhile.)
        shell.every(1.0, this, [this] { m_dirty = true; });
    }

    /// Previews another asset ("" = none).
    void preview(const std::string& path)
    {
        m_path = path;
        m_loaded.clear();
        m_dirty = true;
    }

private:
    struct Variant {
        QString name;
        std::vector<ve::InstanceLod> levels; ///< nearest first
        bool impostor = false;               ///< the last one is
        glm::vec3 centre{0.0f};
        float radius = 1.0f;                 ///< as the game measures it (InstanceGroup)
    };

    /// What the shown asset was made from: another text and it is loaded again.
    std::string source() const
    {
        std::string s = m_path;
        const std::string models = modelsOf(m_path);
        if (models != m_path) s += "\n" + models;
        for (const std::string& f : filesOf(models)) s += "\n" + std::to_string(m_shell.engine().assets().modelVersion(f));
        return s;
    }

    void refresh()
    {
        if (!m_shell.panelVisible("preview") || m_shell.engine().loading()) return;
        if (const std::string now = source(); m_loaded != now) {
            const bool same = !m_loaded.empty(); // (its settings were saved: keep looking at it from there)
            m_loaded = now;
            load(same);
        }
        const QSize size = m_picture->size() * m_picture->devicePixelRatioF();
        if (size != m_drawn) m_dirty = true;
        if (std::exchange(m_dirty, false)) draw(size);
    }

    void load(bool keepView)
    {
        m_variants.clear();
        m_parts.clear();
        m_picture->message.clear();
        m_title->setText(m_path.empty() ? "Nothing to preview" : QString::fromStdString(m_path));
        try {
            if (m_path.empty()) m_picture->message = "Right-click a model, plant, prefab or material in the Assets panel and choose Preview.";
            else if (const AssetType type = ve::assetTypeOf(m_path); type == AssetType::Material) loadMaterial();
            else if (type == AssetType::Prefab) loadPrefab();
            else loadModels();
        } catch (const std::exception& e) {
            m_variants.clear();
            m_parts.clear();
            m_picture->message = QString::fromStdString(e.what());
        }
        const int variant = keepView ? std::max(m_variant->currentIndex(), 0) : 0;
        {
            const QSignalBlocker quiet(m_variant);
            m_variant->clear();
            for (const Variant& v : m_variants) m_variant->addItem(v.name);
            m_variant->setCurrentIndex(std::min(variant, int(m_variants.size()) - 1));
        }
        m_variant->setVisible(m_variants.size() > 1);
        m_level->setVisible(!m_variants.empty());
        chooseVariant(keepView);
    }

    void loadModels()
    {
        ve::Engine& engine = m_shell.engine();
        const std::string models = modelsOf(m_path);
        if (models.empty()) {
            m_picture->message = "This grass has no model. Its blades are only visible in a scene.";
            return;
        }
        ve::LodModel model = ve::loadLodModel(engine.assets(), models);
        for (ve::LodVariant& v : model.variants) {
            Variant out;
            out.name = QString::fromStdString(v.name);
            out.levels = ve::buildLodChain(engine.renderer(), ve::lodChainOf(engine.renderer(), std::move(v), "preview"));
            if (out.levels.empty()) continue;
            const auto& last = out.levels.back().materials;
            out.impostor = !last.empty() && last.front() && last.front()->shader().desc().fragment == "impostor.frag";
            out.centre = out.levels.front().mesh->bounds().center();
            out.radius = 0.0f;
            for (const ve::InstanceLod& l : out.levels) {
                const ve::AABB b = l.mesh->bounds();
                out.radius = std::max(out.radius, glm::length(b.center() - out.centre) + glm::length(b.extents()));
            }
            m_variants.push_back(std::move(out));
        }
    }

    void loadMaterial()
    {
        ve::Engine& engine = m_shell.engine();
        m_parts.push_back({ve::Mesh::create(engine.renderer(), ve::primitives::sphere(0.5f, 64, 32)), {engine.assets().loadMaterial(m_path)}});
    }

    void loadPrefab()
    {
        // (A scene of its own, as ui::renderPrefabIcon does: nothing else sees its objects.)
        ve::Scene scene;
        ve::GameObject* root = ve::prefab::instantiate(scene, m_path);
        if (!root) throw std::runtime_error("This prefab can't be loaded.");
        for (int pass = 0; pass < 4; ++pass) scene.startPending(); // (start() may make children)
        m_parts = ve::ui::iconParts(*root);
        if (m_parts.empty()) m_picture->message = "This prefab has no visible objects.";
    }

    const Variant* variant() const
    {
        const int i = m_variant->currentIndex();
        return i >= 0 && i < int(m_variants.size()) ? &m_variants[size_t(i)] : nullptr;
    }

    void chooseVariant(bool keepView = true)
    {
        const Variant* v = variant();
        const int level = keepView ? std::max(m_level->currentIndex(), 0) : 0;
        {
            const QSignalBlocker quiet(m_level);
            m_level->clear();
            m_level->addItem("By distance");
            for (size_t i = 0; v && i < v->levels.size(); ++i) m_level->addItem(levelName(*v, i));
            m_level->setCurrentIndex(level < m_level->count() ? level : 0);
        }
        if (v) {
            m_camera.target = v->centre;
            m_radius = v->radius;
        } else {
            ve::AABB all;
            for (const ve::ui::IconPart& p : m_parts) all.expand(p.mesh->bounds().transformed(p.transform));
            m_camera.target = all.valid() ? all.center() : glm::vec3(0.0f);
            m_radius = all.valid() ? glm::length(all.extents()) : 1.0f;
        }
        m_radius = std::max(m_radius, 1e-3f);
        // From close by to well behind the last change.
        m_near = m_radius * 1.1f;
        m_far = m_radius * 60.0f;
        for (size_t i = 0; v && i + 1 < v->levels.size(); ++i) m_far = std::max(m_far, std::min(switchDistance(*v, i) * 2.0f, 5000.0f));
        setDistance(keepView ? m_camera.distance : m_radius * 2.2f);
    }

    static QString levelName(const Variant& v, size_t i) { return v.impostor && i + 1 == v.levels.size() ? QString("Impostor") : QString("LOD %1").arg(i); }
    /// The share of the view's height it fills that far away, as the game decides by (instance_cull.comp: its radius in
    /// half the height, which is its diameter in the whole height).
    float screenSize(float distance) const
    {
        return m_radius / std::tan(glm::radians(kFov) * 0.5f) / std::max(distance, 1e-3f) * m_shell.engine().renderer().settings().lodBias;
    }
    /// Where a level ends (m).
    float switchDistance(const Variant& v, size_t level) const { return screenSize(1.0f) / std::max(v.levels[level].screenSize, 1e-6f); }

    size_t shownLevel(const Variant& v) const
    {
        if (const int chosen = m_level->currentIndex(); chosen > 0) return std::min(size_t(chosen - 1), v.levels.size() - 1);
        size_t level = 0;
        while (level + 1 < v.levels.size() && screenSize(m_camera.distance) < v.levels[level].screenSize) ++level;
        return level;
    }

    void setDistance(float metres)
    {
        m_camera.distance = std::clamp(metres, m_near, m_far);
        const QSignalBlocker quiet(m_slider);
        m_slider->setValue(int(std::lround(std::log(m_camera.distance / m_near) / std::log(m_far / m_near) * kSliderSteps)));
        if (!m_distance->busy()) m_distance->show(m_camera.distance);
        m_dirty = true;
    }

    void draw(QSize size)
    {
        m_drawn = size;
        const Variant* v = variant();
        std::vector<ve::ui::IconPart> parts = m_parts;
        size_t level = 0;
        if (v) {
            level = shownLevel(*v);
            parts = {{v->levels[level].mesh, v->levels[level].materials}};
        }
        m_camera.fovDegrees = kFov;
        if (m_enlarge->isChecked()) m_camera.fovDegrees = std::min(kFov, glm::degrees(2.0f * std::atan(m_radius * 1.1f / m_camera.distance)));
        if (!m_renderer) m_renderer = std::make_unique<ve::ui::PartsRenderer>(m_shell.engine().renderer());
        const std::vector<uint8_t> pixels = m_renderer->render(parts, uint32_t(std::max(size.width(), 0)), uint32_t(std::max(size.height(), 0)), m_camera, {},
                                                                   m_wireframe->isChecked() ? std::optional(edgeColor(v, level)) : std::nullopt);
        m_picture->image = pixels.empty() ? QImage() : QImage(pixels.data(), size.width(), size.height(), size.width() * 4, QImage::Format_RGBA8888).copy();
        m_picture->update();
        m_info->setText(v ? levels(*v, level) : QString());
        m_info->setVisible(v != nullptr);
    }

    /// The colour of a level's edges (wireframe.frag).
    static glm::vec3 edgeColor(const Variant* v, size_t level)
    {
        static constexpr glm::vec3 kLevels[] = {{0.2f, 1.0f, 0.25f}, {1.0f, 0.95f, 0.15f}, {1.0f, 0.55f, 0.1f}, {1.0f, 0.15f, 0.1f}};
        if (!v) return glm::vec3(0.85f);
        if (v->impostor && level + 1 == v->levels.size()) return {1.0f, 0.2f, 1.0f};
        return kLevels[std::min(level, std::size(kLevels) - 1)];
    }

    /// The levels, each with what it costs and how far it reaches; the one shown stands out.
    QString levels(const Variant& v, size_t shown) const
    {
        const auto metres = [](float m) { // ("16.1", "16")
            const QString s = QString::number(double(m), 'f', 1);
            return s.endsWith(".0") ? s.chopped(2) : s;
        };
        QString text = QString("Fills %1% of the view height").arg(int(std::lround(std::min(screenSize(m_camera.distance), 1.0f) * 100.0f)));
        for (size_t i = 0; i < v.levels.size(); ++i) {
            const uint32_t triangles = uint32_t(v.levels[i].mesh->indexCount() / 3);
            QString line = levelName(v, i) + QString(triangles == 1 ? ": %L1 triangle" : ": %L1 triangles").arg(triangles);
            if (i + 1 < v.levels.size()) line += QString(", up to %1 m").arg(metres(switchDistance(v, i)));
            else line += i ? QString(", beyond %1 m").arg(metres(switchDistance(v, i - 1))) : QString(", at any distance");
            text += "<br>" + (i == shown ? "<b>" + line + "</b>" : line);
        }
        return text + QString("<br>Distances assume a %1\u00b0 field of view.").arg(int(kFov));
    }

    Shell& m_shell;
    std::string m_path, m_loaded;
    std::vector<Variant> m_variants;         ///< of a model or plant
    std::vector<ve::ui::IconPart> m_parts;   ///< of anything else
    std::unique_ptr<ve::ui::PartsRenderer> m_renderer;
    ve::ui::PartsCamera m_camera;
    float m_radius = 1.0f, m_near = 1.0f, m_far = 100.0f;
    bool m_dirty = true;
    QSize m_drawn;
    QLabel *m_title, *m_info;
    Picture* m_picture;
    QComboBox *m_variant, *m_level;
    QSlider* m_slider;
    NumberBox* m_distance;
    QCheckBox *m_enlarge, *m_wireframe;
};

} // namespace

bool canPreview(const std::string& path)
{
    const AssetType t = ve::assetTypeOf(path);
    return t == AssetType::Model || t == AssetType::Foliage || t == AssetType::Grass || t == AssetType::Prefab || t == AssetType::Material;
}

void previewAsset(Shell& shell, const std::string& path)
{
    shell.showPanel("preview");
    if (auto* panel = dynamic_cast<PreviewPanel*>(shell.panel("preview"))) panel->preview(path);
}

void addPreview(Shell& shell)
{
    shell.addPanel({.id = "preview", .title = "Preview", .area = Area::Window, .make = [](Shell& s) { return new PreviewPanel(s); }, .size = {760, 640}});
}

} // namespace veditor
