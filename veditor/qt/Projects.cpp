#include "Projects.hpp"

#include "Settings.hpp"
#include "Theme.hpp"

#include <ve/app/GameProject.hpp>
#include <ve/core/Env.hpp>

#include <QDialog>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace veditor {

namespace fs = std::filesystem;

namespace {

QString text(const fs::path& path) { return QString::fromStdWString(path.wstring()); }

/// Asks for a name and a folder, and makes the project.
std::optional<fs::path> makeProject(QWidget* parent, const QString& startFolder)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("New project");
    auto* form = new QFormLayout(&dialog);
    auto* name = new QLineEdit("My Game");
    auto* folder = new QLineEdit(startFolder);
    folder->setMinimumWidth(360);
    auto* browse = new QPushButton("Browse...");
    auto* row = new QHBoxLayout;
    row->addWidget(folder, 1);
    row->addWidget(browse);
    auto* create = new QPushButton("Create");
    create->setDefault(true);
    form->addRow("Name", name);
    form->addRow("Location", row);
    form->addRow(QString(), create);
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&] {
        if (const QString chosen = QFileDialog::getExistingDirectory(&dialog, "Choose a location", folder->text()); !chosen.isEmpty()) folder->setText(chosen);
    });
    std::optional<fs::path> made;
    QObject::connect(create, &QPushButton::clicked, &dialog, [&] {
        QString plain; // "My Game!" -> "MyGame": a folder name without surprises
        for (const QChar c : name->text())
            if (c.isLetterOrNumber() || c == '-' || c == '_') plain += c;
        std::string error;
        const auto project = ve::GameProject::create(fs::path(folder->text().toStdWString()) / (plain.isEmpty() ? QString("Game") : plain).toStdWString(), name->text().toStdString(), &error);
        if (!project) {
            QMessageBox::warning(&dialog, "New project", QString::fromStdString(error));
            return;
        }
        made = project->folder;
        dialog.accept();
    });
    dialog.exec();
    return made;
}

} // namespace

std::optional<fs::path> chooseProject(const QString& message)
{
    QDialog dialog;
    dialog.setWindowTitle("Projects");
    dialog.setWindowIcon(icon("cube", colors::kPrefab));
    dialog.resize(720, 460);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    if (!message.isEmpty()) {
        auto* label = new QLabel(message);
        label->setWordWrap(true);
        label->setStyleSheet("color: #ff9068;");
        layout->addWidget(label);
    }
    auto* list = new QListWidget;
    const std::vector<fs::path> recent = recentProjects();
    for (const fs::path& p : recent) {
        const auto project = ve::GameProject::open(p);
        auto* item = new QListWidgetItem(icon("cube", colors::kDim), (project ? QString::fromStdString(project->name) : text(p.filename())) + "\n" + text(p), list);
        item->setData(Qt::UserRole, text(p));
    }
    layout->addWidget(new QLabel(recent.empty() ? "No recent projects. Create a new one, or open a project's folder." : "Recent projects"));
    layout->addWidget(list, 1);
    auto* buttons = new QHBoxLayout;
    auto* forget = new QPushButton("Remove from list");
    forget->setToolTip("Removes the project from this list. Its files are kept.");
    auto* create = new QPushButton("New project...");
    auto* browse = new QPushButton("Open folder...");
    auto* open = new QPushButton("Open");
    open->setDefault(true);
    buttons->addWidget(create);
    buttons->addWidget(browse);
    buttons->addStretch(1);
    buttons->addWidget(forget);
    buttons->addWidget(open);
    layout->addLayout(buttons);

    std::optional<fs::path> chosen;
    auto choose = [&](const fs::path& path) {
        std::string error;
        const auto project = ve::GameProject::open(path, &error);
        if (!project) {
            QMessageBox::warning(&dialog, "Open project", QString::fromStdString(error));
            return;
        }
        chosen = project->folder;
        dialog.accept();
    };
    auto openCurrent = [&] {
        if (const QListWidgetItem* item = list->currentItem()) choose(item->data(Qt::UserRole).toString().toStdWString());
    };
    auto enable = [&] {
        open->setEnabled(list->currentItem() != nullptr);
        forget->setEnabled(list->currentItem() != nullptr);
    };
    QObject::connect(list, &QListWidget::currentRowChanged, &dialog, enable);
    QObject::connect(list, &QListWidget::itemActivated, &dialog, openCurrent);
    QObject::connect(open, &QPushButton::clicked, &dialog, openCurrent);
    QObject::connect(forget, &QPushButton::clicked, &dialog, [&] {
        if (QListWidgetItem* item = list->currentItem()) {
            forgetProject(item->data(Qt::UserRole).toString().toStdWString());
            delete item;
        }
    });
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&] {
        if (const QString folder = QFileDialog::getExistingDirectory(&dialog, "Open project"); !folder.isEmpty()) choose(folder.toStdWString());
    });
    QObject::connect(create, &QPushButton::clicked, &dialog, [&] {
        // New projects go next to the last one.
        const QString start = recent.empty() ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) : text(recent.front().parent_path());
        if (const auto made = makeProject(&dialog, start)) choose(*made);
    });
    if (list->count() > 0) list->setCurrentRow(0);
    enable();

    // VEDITOR_HUB_SHOT=<png>: a picture of this window, then quit (tools/test_editor.py).
    if (const auto shot = ve::env::get("VEDITOR_HUB_SHOT")) {
        QTimer::singleShot(200, &dialog, [&, file = QString::fromStdString(std::string(*shot))] {
            dialog.grab().save(file);
            dialog.reject();
        });
    }
    if (ve::env::flag("VE_HEADLESS")) dialog.setAttribute(Qt::WA_DontShowOnScreen);
    dialog.exec();
    return chosen;
}

} // namespace veditor
