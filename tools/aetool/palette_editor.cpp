#include "palette_editor.hpp"

#include "chr_render.hpp"
#include "grid_view.hpp"
#include "nes_palette.hpp"

#include <QButtonGroup>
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
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace {
QString hex2(int v) { return "$" + QString("%1").arg(v, 2, 16, QChar('0')).toUpper(); }

// Readable text over an NES colour.
QString textFor(QRgb c) { return qGray(c) > 128 ? "#000" : "#fff"; }
}

PaletteEditorDialog::PaletteEditorDialog(const Palettes& palettes, const QImage& table, QWidget* parent)
    : QDialog(parent), palettes_(palettes), table_(table) {
    setWindowTitle("Palette Editor");
    for (const Palette& p : palettes_.library) originals_.push_back(p.name);

    // Left: the library.
    list_ = new QListWidget(this);
    list_->setIconSize(QSize(48, 12));
    connect(list_, &QListWidget::currentRowChanged, this, &PaletteEditorDialog::select);

    auto* add = new QPushButton("Add", this);
    connect(add, &QPushButton::clicked, this, [this] { addPalette({unusedName(), {0x00, 0x10, 0x30}}); });
    duplicate_ = new QPushButton("Duplicate", this);
    connect(duplicate_, &QPushButton::clicked, this, [this] {
        if (selected_ < 0) return;
        Palette copy = palettes_.library[selected_];
        copy.name = unusedName();
        addPalette(copy);
    });
    remove_ = new QPushButton("Remove", this);
    connect(remove_, &QPushButton::clicked, this, &PaletteEditorDialog::removeSelected);
    auto* del = new QShortcut(QKeySequence::Delete, list_);
    connect(del, &QShortcut::activated, this, &PaletteEditorDialog::removeSelected);

    auto* listButtons = new QHBoxLayout;
    listButtons->addWidget(add);
    listButtons->addWidget(duplicate_);
    listButtons->addWidget(remove_);

    auto* libraryBox = new QGroupBox("Palettes", this);
    auto* libraryLayout = new QVBoxLayout(libraryBox);
    libraryLayout->addWidget(list_, 1);
    libraryLayout->addLayout(listButtons);

    // Right: the selected palette's name and colours, plus the backdrop.
    name_ = new QLineEdit(this);
    name_->setPlaceholderText("e.g. forest_ground");
    name_->setValidator(new QRegularExpressionValidator(QRegularExpression("[A-Za-z_][A-Za-z0-9_]*"), name_));
    connect(name_, &QLineEdit::textEdited, this, [this](const QString& text) {
        if (selected_ < 0) return;
        palettes_.library[selected_].name = text.toStdString();
        refresh();
    });

    group_ = new QButtonGroup(this);
    group_->setExclusive(true);
    for (int i = 0; i < kColourSlots; ++i) {
        auto* button = new QPushButton(this);
        button->setCheckable(true);
        button->setFixedSize(64, 36);
        group_->addButton(button, i);
        slots_[i] = button;
    }
    slots_[1]->setChecked(true);
    connect(group_, &QButtonGroup::idClicked, this, [this] { refresh(); });

    auto* colourRow = new QHBoxLayout;
    for (int i = 1; i < kColourSlots; ++i) colourRow->addWidget(slots_[i]);
    colourRow->addStretch(1);

    auto* backdropRow = new QHBoxLayout;
    backdropRow->addWidget(slots_[0]);
    backdropRow->addWidget(new QLabel("shared by every palette", this));
    backdropRow->addStretch(1);

    auto* detailBox = new QGroupBox("Selected palette", this);
    auto* form = new QFormLayout(detailBox);
    form->addRow("Name", name_);
    form->addRow("Colours 1-3", colourRow);
    form->addRow("Backdrop (colour 0)", backdropRow);

    preview_ = new QLabel(this);
    preview_->setFixedSize(256, 256);
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setStyleSheet("background: #202020; color: #aaa;");
    auto* previewBox = new QGroupBox("Current tiles in this palette", this);
    auto* previewLayout = new QVBoxLayout(previewBox);
    previewLayout->addWidget(preview_);

    // The 64 NES colours, 16 x 4.
    QImage master(16, 4, QImage::Format_RGB32);
    for (int i = 0; i < 64; ++i) master.setPixel(i % 16, i / 16, kNesRgb[i]);
    grid_ = new GridView(this);
    grid_->setImage(master, 16, 4);
    grid_->setMinimumSize(16 * 28, 4 * 28);
    connect(grid_, &GridView::picked, this, &PaletteEditorDialog::pickColour);
    hover_ = new QLabel(this);
    connect(grid_, &GridView::hovered, this, [this](int i) { hover_->setText(i < 0 ? QString() : hex2(i)); });

    auto* masterBox = new QGroupBox("NES colours: pick a colour slot, then a colour", this);
    auto* masterLayout = new QVBoxLayout(masterBox);
    masterLayout->addWidget(grid_, 1);
    masterLayout->addWidget(hover_);

    auto* top = new QHBoxLayout;
    top->addWidget(detailBox, 1);
    top->addWidget(previewBox);

    auto* right = new QVBoxLayout;
    right->addLayout(top);
    right->addWidget(masterBox, 1);

    auto* columns = new QHBoxLayout;
    columns->addWidget(libraryBox);
    columns->addLayout(right, 1);

    problem_ = new QLabel(this);
    problem_->setStyleSheet("color: #e05050;");
    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(problem_, 1);
    bottom->addWidget(buttons_);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(columns, 1);
    layout->addLayout(bottom);

    select(palettes_.library.empty() ? -1 : 0);
    resize(1000, 640);
}

std::vector<std::pair<std::string, std::string>> PaletteEditorDialog::renames() const {
    std::vector<std::pair<std::string, std::string>> out;
    for (std::size_t i = 0; i < palettes_.library.size(); ++i)
        if (!originals_[i].empty() && originals_[i] != palettes_.library[i].name)
            out.emplace_back(originals_[i], palettes_.library[i].name);
    return out;
}

std::string PaletteEditorDialog::unusedName() const {
    for (int n = 1;; ++n) {
        const std::string candidate = "palette_" + std::to_string(n);
        if (!palettes_.find(candidate)) return candidate;
    }
}

// Names are project-wide, so they must be set and unique.
QString PaletteEditorDialog::problem() const {
    std::set<std::string> seen;
    for (const Palette& p : palettes_.library) {
        if (p.name.empty()) return "Every palette needs a name.";
        if (!seen.insert(p.name).second)
            return QString("'%1' is used by more than one palette.").arg(QString::fromStdString(p.name));
    }
    return {};
}

void PaletteEditorDialog::select(int index) {
    selected_ = (index >= 0 && index < static_cast<int>(palettes_.library.size())) ? index : -1;
    refresh();
}

void PaletteEditorDialog::addPalette(const Palette& from) {
    palettes_.library.push_back(from);
    originals_.emplace_back();
    select(static_cast<int>(palettes_.library.size()) - 1);
    name_->setFocus();
    name_->selectAll();
}

void PaletteEditorDialog::removeSelected() {
    if (selected_ < 0) return;
    palettes_.library.erase(palettes_.library.begin() + selected_);
    originals_.erase(originals_.begin() + selected_);
    select(std::min(selected_, static_cast<int>(palettes_.library.size()) - 1));
}

std::uint8_t* PaletteEditorDialog::colourSlot(int slot) {
    if (slot == 0) return &palettes_.backdrop;
    if (selected_ < 0) return nullptr;
    return &palettes_.library[selected_].colours[slot - 1];
}

// Sets the active colour slot; a palette colour then moves on to the next one.
void PaletteEditorDialog::pickColour(int nesIndex) {
    const int active = group_->checkedId();
    std::uint8_t* target = colourSlot(active);
    if (!target) return;
    *target = static_cast<std::uint8_t>(nesIndex);
    if (active > 0) slots_[active % 3 + 1]->setChecked(true);
    refresh();
}

void PaletteEditorDialog::refresh() {
    {
        const QSignalBlocker block(list_);
        list_->clear();
        for (const Palette& p : palettes_.library)
            list_->addItem(new QListWidgetItem(
                QIcon(QPixmap::fromImage(paletteSwatch(palettes_.backdrop, &p).scaled(48, 12))),
                QString::fromStdString(p.name)));
        list_->setCurrentRow(selected_);
    }

    const bool has = selected_ >= 0;
    for (QWidget* w : std::initializer_list<QWidget*>{duplicate_, remove_, name_, slots_[1], slots_[2], slots_[3]})
        w->setEnabled(has);
    if (has && name_->text().toStdString() != palettes_.library[selected_].name)
        name_->setText(QString::fromStdString(palettes_.library[selected_].name));
    if (!has) name_->clear();

    for (int i = 0; i < kColourSlots; ++i) {
        const std::uint8_t* value = colourSlot(i);
        const QRgb c = value ? kNesRgb[*value & 0x3F] : qRgb(60, 60, 60);
        slots_[i]->setText(value ? hex2(*value) : QString("-"));
        slots_[i]->setStyleSheet(QString("QPushButton { background: %1; color: %2; border: 1px solid #555; }"
                                         "QPushButton:checked { border: 3px solid #ff4040; }")
                                     .arg(QColor(c).name(), textFor(c)));
    }
    const std::uint8_t* active = colourSlot(std::max(0, group_->checkedId()));
    grid_->setSelected(active ? *active : -1);

    if (table_.isNull() || !has) {
        preview_->setPixmap({});
        preview_->setText(table_.isNull() ? "No CHR blob loaded" : "No palette selected");
    } else {
        preview_->setPixmap(QPixmap::fromImage(
            colourTable(table_, palettes_.backdrop, &palettes_.library[selected_]).scaled(256, 256)));
    }

    const QString issue = problem();
    problem_->setText(issue);
    buttons_->button(QDialogButtonBox::Ok)->setEnabled(issue.isEmpty());
}
