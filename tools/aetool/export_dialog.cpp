#include "export_dialog.hpp"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

ExportDialog::ExportDialog(Project& project, const std::string& current, const std::filesystem::path& projectDir,
                           QWidget* parent)
    : QDialog(parent), project_(project), projectDir_(projectDir) {
    setWindowTitle("Export Levels");
    resize(720, 520);

    maps_ = new QListWidget(this);
    for (const LevelMap& m : project_.maps) {
        auto* item = new QListWidgetItem(QString("%1  (%2 x %3)").arg(QString::fromStdString(m.name)).arg(m.width)
                                             .arg(m.height), maps_);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(m.name == current ? Qt::Checked : Qt::Unchecked);
    }
    maps_->setMaximumHeight(140);
    connect(maps_, &QListWidget::itemChanged, this, [this] { refresh(); });

    dir_ = folderRow("Level include folder", project_.exports.dir, this);
    dir_->setPlaceholderText("e.g. demo/tiled/include");
    spawnDir_ = folderRow("Two-player spawn folder", project_.exports.spawnDir, this);
    spawnDir_->setPlaceholderText("optional: a build's levels/ folder");
    capacity_ = new QSpinBox(this);
    capacity_->setRange(1, 65535);
    capacity_->setValue(project_.exports.dynCapacity);
    capacity_->setToolTip("DYN_RUN_CAPACITY: the dynamic plane's run cap, one RAM byte a run");
    connect(capacity_, &QSpinBox::valueChanged, this, [this] { refresh(); });

    auto folderWithBrowse = [this](QLineEdit* edit) {
        auto* row = new QHBoxLayout;
        row->addWidget(edit, 1);
        auto* browse = new QPushButton("Browse...", this);
        connect(browse, &QPushButton::clicked, this, [this, edit] {
            const QString start = edit->text().isEmpty() ? QString::fromStdString(projectDir_.string()) : edit->text();
            const QString dir = QFileDialog::getExistingDirectory(this, "Choose Folder", start);
            if (!dir.isEmpty()) edit->setText(dir);
        });
        row->addWidget(browse);
        return row;
    };

    auto* form = new QFormLayout;
    form->addRow("Maps", maps_);
    form->addRow("Level includes", folderWithBrowse(dir_));
    form->addRow("Two-player spawns", folderWithBrowse(spawnDir_));
    form->addRow("DYN_RUN_CAPACITY", capacity_);

    auto* about = new QLabel("Each map writes &lt;name&gt;_st, _so, _sc, _sp (static column dictionary, offsets, "
                             "index, patterns), _dt, _dl (dynamic runs), _h, _mt (the metatiles the map uses, "
                             "renumbered), _chr (its CHR windows) and a one-player _spawn. Files whose contents match are left alone.", this);
    about->setWordWrap(true);
    about->setStyleSheet("color: #888;");

    report_ = new QPlainTextEdit(this);
    report_->setReadOnly(true);
    report_->setFont(QFont("monospace"));

    buttons_ = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    buttons_->addButton("Export", QDialogButtonBox::AcceptRole);
    connect(buttons_, &QDialogButtonBox::accepted, this, &ExportDialog::exportNow);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(about);
    layout->addWidget(report_, 1);
    layout->addWidget(buttons_);
    refresh();
}

QLineEdit* ExportDialog::folderRow(const QString& title, const std::filesystem::path& value, QWidget* parent) {
    auto* edit = new QLineEdit(QString::fromStdString(value.string()), parent);
    edit->setToolTip(title);
    connect(edit, &QLineEdit::textChanged, this, [this] { refresh(); });
    return edit;
}

std::vector<int> ExportDialog::chosen() const {
    std::vector<int> out;
    for (int i = 0; i < maps_->count(); ++i)
        if (maps_->item(i)->checkState() == Qt::Checked) out.push_back(i);
    return out;
}

// Compresses every ticked map now, so problems show before anything is written.
void ExportDialog::refresh() {
    results_.assign(project_.maps.size(), {});
    QStringList lines;
    bool ok = !chosen().empty();
    for (int i : chosen()) {
        results_[i] = exportLevel(project_, project_.maps[i], capacity_->value());
        const LevelExport& e = results_[i];
        if (e.error.empty()) {
            lines << QString::fromStdString(e.summary);
        } else {
            lines << QString("%1: ERROR %2").arg(QString::fromStdString(project_.maps[i].name),
                                                 QString::fromStdString(e.error));
            ok = false;
        }
    }
    if (chosen().empty()) lines << "Tick a map to export.";
    if (dir_->text().trimmed().isEmpty()) {
        lines << "Choose the level include folder.";
        ok = false;
    }
    report_->setPlainText(lines.join('\n'));
    for (QAbstractButton* b : buttons_->buttons())
        if (buttons_->buttonRole(b) == QDialogButtonBox::AcceptRole) b->setEnabled(ok);
}

void ExportDialog::exportNow() {
    // Relative folders are taken from the project's.
    auto resolve = [this](QLineEdit* edit) {
        const std::filesystem::path p = edit->text().trimmed().toStdString();
        return p.empty() || p.is_absolute() ? p : (projectDir_ / p).lexically_normal();
    };
    const std::filesystem::path dir = resolve(dir_);
    const std::filesystem::path spawnDir = resolve(spawnDir_);
    QStringList names;
    for (int i : chosen()) {
        const std::string& name = project_.maps[i].name;
        const std::string error = writeLevelExport(results_[i], name, dir, spawnDir);
        if (!error.empty()) {
            QMessageBox::critical(this, "Export failed",
                                  QString("%1: %2").arg(QString::fromStdString(name), QString::fromStdString(error)));
            return;
        }
        names << QString::fromStdString(name);
    }
    project_.exports = {dir, spawnDir, capacity_->value()};
    written_ = QString("Exported %1 to %2").arg(names.join(", "), QString::fromStdString(dir.string()));
    accept();
}
