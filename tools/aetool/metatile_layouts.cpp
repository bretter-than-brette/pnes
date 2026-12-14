#include "metatile_layouts.hpp"

#include "chr_render.hpp"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QShortcut>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace {
constexpr int kPreviewSide = 512;
constexpr int kThumbSide   = 64;

int usedCount(const MetatileLayout& layout) {
    return static_cast<int>(std::ranges::count_if(layout.metatiles, [](const Metatile& mt) {
        return mt.palette != 0 || mt.collision != Collision::None || mt.layer != Layer::Static
            || std::ranges::any_of(mt.tiles, [](std::uint8_t t) { return t != 0; });
    }));
}
}

MetatileLayoutsDialog::MetatileLayoutsDialog(const Project& project, const ChrBlob& blob, QWidget* parent)
    : QDialog(parent), project_(project), blob_(blob) {
    setWindowTitle("Metatile Layouts");
    for (const MetatileLayout& l : project_.layouts) originals_.push_back(l.name);

    // Left: every layout with a thumbnail.
    list_ = new QListWidget(this);
    list_->setIconSize(QSize(kThumbSide, kThumbSide));
    connect(list_, &QListWidget::currentRowChanged, this, &MetatileLayoutsDialog::select);
    connect(list_, &QListWidget::itemDoubleClicked, this, [this] { openButton_->click(); });

    auto* add = new QPushButton("New", this);
    connect(add, &QPushButton::clicked, this, [this] {
        // Starts blank, on the selected layout's windows and palettes.
        MetatileLayout fresh{unusedName()};
        if (selected_ >= 0) {
            fresh.windows = project_.layouts[selected_].windows;
            fresh.palettes = project_.layouts[selected_].palettes;
        }
        addLayout(std::move(fresh));
    });
    duplicate_ = new QPushButton("Duplicate", this);
    connect(duplicate_, &QPushButton::clicked, this, [this] {
        if (selected_ < 0) return;
        MetatileLayout copy = project_.layouts[selected_];
        copy.name = unusedName();
        addLayout(std::move(copy));
    });
    remove_ = new QPushButton("Delete", this);
    connect(remove_, &QPushButton::clicked, this, &MetatileLayoutsDialog::removeSelected);
    auto* del = new QShortcut(QKeySequence::Delete, list_);
    connect(del, &QShortcut::activated, this, &MetatileLayoutsDialog::removeSelected);

    auto* listButtons = new QHBoxLayout;
    listButtons->addWidget(add);
    listButtons->addWidget(duplicate_);
    listButtons->addWidget(remove_);

    auto* listBox = new QGroupBox("Layouts", this);
    auto* listLayout = new QVBoxLayout(listBox);
    listLayout->addWidget(list_, 1);
    listLayout->addLayout(listButtons);

    // Right: name, summary and a live preview.
    name_ = new QLineEdit(this);
    name_->setPlaceholderText("e.g. forest");
    name_->setValidator(new QRegularExpressionValidator(QRegularExpression("[A-Za-z_][A-Za-z0-9_]*"), name_));
    connect(name_, &QLineEdit::textEdited, this, [this](const QString& text) {
        if (selected_ < 0) return;
        project_.layouts[selected_].name = text.toStdString();
        refresh();
    });
    info_ = new QLabel(this);
    info_->setTextFormat(Qt::RichText);

    preview_ = new QLabel(this);
    preview_->setFixedSize(kPreviewSide, kPreviewSide);
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setStyleSheet("background: #202020; color: #aaa;");

    auto* detailBox = new QGroupBox("Selected layout", this);
    auto* form = new QFormLayout(detailBox);
    form->addRow("Name", name_);
    form->addRow(info_);
    form->addRow(preview_);

    auto* columns = new QHBoxLayout;
    columns->addWidget(listBox);
    columns->addWidget(detailBox, 1);

    problem_ = new QLabel(this);
    problem_->setStyleSheet("color: #e05050;");
    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    openButton_ = buttons_->addButton("Open in Editor", QDialogButtonBox::AcceptRole);
    connect(buttons_, &QDialogButtonBox::clicked, this, [this](QAbstractButton* b) {
        if (b == openButton_ && selected_ >= 0) open_ = project_.layouts[selected_].name;
    });
    connect(buttons_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(problem_, 1);
    bottom->addWidget(buttons_);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(columns, 1);
    layout->addLayout(bottom);

    // Animated windows keep playing in the preview.
    auto* timer = new QTimer(this);
    timer->setTimerType(Qt::PreciseTimer);
    connect(timer, &QTimer::timeout, this, &MetatileLayoutsDialog::tick);
    timer->start(1000 / 60);

    select(std::max(0, project_.layoutIndex(project_.activeLayout)));
    resize(900, 680);
}

std::vector<std::pair<std::string, std::string>> MetatileLayoutsDialog::renames() const {
    std::vector<std::pair<std::string, std::string>> out;
    for (std::size_t i = 0; i < project_.layouts.size(); ++i)
        if (!originals_[i].empty() && originals_[i] != project_.layouts[i].name)
            out.emplace_back(originals_[i], project_.layouts[i].name);
    return out;
}

std::string MetatileLayoutsDialog::unusedName() const {
    for (int n = 1;; ++n) {
        const std::string candidate = "layout_" + std::to_string(n);
        if (project_.layoutIndex(candidate) < 0) return candidate;
    }
}

QString MetatileLayoutsDialog::problem() const {
    std::set<std::string> seen;
    for (const MetatileLayout& l : project_.layouts) {
        if (l.name.empty()) return "Every layout needs a name.";
        if (!seen.insert(l.name).second)
            return QString("'%1' is used by more than one layout.").arg(QString::fromStdString(l.name));
    }
    return {};
}

void MetatileLayoutsDialog::select(int index) {
    selected_ = (index >= 0 && index < static_cast<int>(project_.layouts.size())) ? index : -1;
    refresh();
}

void MetatileLayoutsDialog::addLayout(MetatileLayout layout) {
    project_.layouts.push_back(std::move(layout));
    originals_.emplace_back();
    select(static_cast<int>(project_.layouts.size()) - 1);
    name_->setFocus();
    name_->selectAll();
}

// A project always keeps one layout.
void MetatileLayoutsDialog::removeSelected() {
    if (selected_ < 0 || project_.layouts.size() <= 1) return;
    project_.layouts.erase(project_.layouts.begin() + selected_);
    originals_.erase(originals_.begin() + selected_);
    select(std::min(selected_, static_cast<int>(project_.layouts.size()) - 1));
}

void MetatileLayoutsDialog::refresh() {
    {
        const QSignalBlocker block(list_);
        list_->clear();
        for (const MetatileLayout& l : project_.layouts) {
            const QImage thumb = renderLayout(blob_, project_, l, 0);
            auto* item = new QListWidgetItem(QString::fromStdString(l.name));
            if (!thumb.isNull())
                item->setIcon(QIcon(QPixmap::fromImage(thumb.scaled(kThumbSide, kThumbSide, Qt::KeepAspectRatio,
                                                                    Qt::SmoothTransformation))));
            list_->addItem(item);
        }
        list_->setCurrentRow(selected_);
    }

    const bool has = selected_ >= 0;
    duplicate_->setEnabled(has);
    remove_->setEnabled(has && project_.layouts.size() > 1);
    name_->setEnabled(has);
    if (has && name_->text().toStdString() != project_.layouts[selected_].name)
        name_->setText(QString::fromStdString(project_.layouts[selected_].name));

    if (has) {
        const MetatileLayout& l = project_.layouts[selected_];
        QStringList windows, palettes;
        for (int w = 0; w < ChrWindows::kCount; ++w)
            windows << (l.windows.animated[w].empty()
                            ? QString("$%1").arg(l.windows.banks[w] * ChrBlob::kBankBytes, 4, 16, QChar('0')).toUpper()
                            : QString::fromStdString(l.windows.animated[w]));
        for (const std::string& p : l.palettes) palettes << (p.empty() ? QString("(none)") : QString::fromStdString(p));
        info_->setText(QString("%1 of 256 metatiles used<br>Windows: %2<br>Palettes: %3")
                           .arg(usedCount(l)).arg(windows.join(", "), palettes.join(", ")));
    } else {
        info_->clear();
    }

    const QString issue = problem();
    problem_->setText(issue);
    buttons_->button(QDialogButtonBox::Ok)->setEnabled(issue.isEmpty());
    openButton_->setEnabled(issue.isEmpty() && has);

    refreshPreview();
}

void MetatileLayoutsDialog::refreshPreview() {
    if (selected_ < 0 || blob_.empty()) {
        preview_->setPixmap({});
        preview_->setText(blob_.empty() ? "No CHR blob loaded" : "No layout selected");
        return;
    }
    const MetatileLayout& l = project_.layouts[selected_];
    shown_ = project_.windowOffsets(l.windows, vblank_);
    preview_->setPixmap(QPixmap::fromImage(renderLayout(blob_, project_, l, vblank_).scaled(kPreviewSide, kPreviewSide)));
}

// Redraws only when an animated window steps.
void MetatileLayoutsDialog::tick() {
    ++vblank_;
    if (selected_ < 0) return;
    if (project_.windowOffsets(project_.layouts[selected_].windows, vblank_) != shown_) refreshPreview();
}
