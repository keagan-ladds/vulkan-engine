#include "Picker.hpp"

#include "Fields.hpp"
#include "Theme.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

namespace veditor {

namespace {

// The arrow keys move in the list while the search box has the keyboard.
class SearchBox : public QLineEdit {
public:
    explicit SearchBox(QListWidget* list) : m_list(list) {}

protected:
    void keyPressEvent(QKeyEvent* event) override
    {
        const int step = event->key() == Qt::Key_Down ? 1 : event->key() == Qt::Key_Up ? -1 : 0;
        if (step == 0) return QLineEdit::keyPressEvent(event);
        for (int row = m_list->currentRow() + step; row >= 0 && row < m_list->count(); row += step) {
            if (m_list->item(row)->isHidden()) continue;
            m_list->setCurrentRow(row);
            break;
        }
    }

private:
    QListWidget* m_list;
};

} // namespace

std::optional<int> pick(QWidget* parent, const QString& title, const std::vector<Choice>& choices, const QString& current)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.resize(460, 520);
    auto* list = new QListWidget;
    list->setUniformItemSizes(true);
    auto* search = new SearchBox(list);
    search->setPlaceholderText("Search...");
    search->setClearButtonEnabled(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(search);
    layout->addWidget(list, 1);
    layout->addWidget(buttons);
    for (size_t i = 0; i < choices.size(); ++i) {
        auto* item = new QListWidgetItem(choices[i].group.isEmpty() ? choices[i].text : choices[i].text + "    " + choices[i].group, list);
        item->setData(Qt::UserRole, int(i));
        if (choices[i].text == current) list->setCurrentItem(item);
    }
    if (!list->currentItem()) list->setCurrentRow(0);
    auto filter = [&] {
        const QStringList words = search->text().split(' ', Qt::SkipEmptyParts);
        QListWidgetItem* first = nullptr;
        for (int row = 0; row < list->count(); ++row) {
            QListWidgetItem* item = list->item(row);
            const bool hit = std::all_of(words.begin(), words.end(), [&](const QString& w) { return item->text().contains(w, Qt::CaseInsensitive); });
            item->setHidden(!hit);
            if (hit && !first) first = item;
        }
        if (!list->currentItem() || list->currentItem()->isHidden()) list->setCurrentItem(first);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(first != nullptr);
    };
    QObject::connect(search, &QLineEdit::textChanged, &dialog, filter);
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    filter();
    search->setFocus();
    if (dialog.exec() != QDialog::Accepted || !list->currentItem() || list->currentItem()->isHidden()) return std::nullopt;
    return list->currentItem()->data(Qt::UserRole).toInt();
}

std::optional<std::string> pickAsset(QWidget* parent, FieldHost& host, const QString& title, const std::string& extensions, const std::string& current, const std::string& under)
{
    std::vector<std::string> paths = host.assetsOf(extensions);
    std::erase_if(paths, [&](const std::string& p) { return p.rfind(under, 0) != 0; });
    std::vector<Choice> choices;
    for (const std::string& p : paths) choices.push_back({QString::fromStdString(p), {}});
    const auto chosen = pick(parent, title, choices, QString::fromStdString(current));
    return chosen ? std::optional(paths[size_t(*chosen)]) : std::nullopt;
}

std::string askAssetFile(QWidget* parent, const std::filesystem::path& assets, const QString& title, const std::string& suggested, const std::string& folder, const std::string& extension)
{
    std::error_code ec;
    std::filesystem::create_directories(assets / folder, ec);
    const QString ending = QString::fromStdString(extension);
    QString file = QFileDialog::getSaveFileName(parent, title, QString::fromStdWString((assets / std::filesystem::path(suggested)).wstring()), "Files (*" + ending + ")");
    if (file.isEmpty()) return {};
    if (!file.endsWith(ending, Qt::CaseInsensitive)) file += ending;
    const std::string path = std::filesystem::relative(file.toStdWString(), assets, ec).generic_string();
    if (ec || path.rfind("..", 0) == 0 || (!folder.empty() && path.rfind(folder + "/", 0) != 0)) {
        QMessageBox::warning(parent, title, "Choose a location inside the project's assets" + QString::fromStdString(folder.empty() ? folder : "/" + folder) + " folder.");
        return {};
    }
    return path;
}

} // namespace veditor
