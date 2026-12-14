#include "map_dialogs.hpp"

#include "level_export.hpp"
#include "map_limits.hpp"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpressionValidator>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

// Names as New Map takes them: like the game's level files, digits may lead.
const QRegularExpression kNamePattern("[A-Za-z0-9_-]+");

QString sideText(int delta, const char* grow, const char* cut) {
    return QString("%1 %2").arg(delta > 0 ? grow : cut).arg(std::abs(delta));
}

}   // namespace

ResizeMapDialog::ResizeMapDialog(const Project& project, const LevelMap& map, QWidget* parent)
    : QDialog(parent), project_(project), map_(map) {
    setWindowTitle(QString("Resize %1").arg(QString::fromStdString(map.name)));

    width_ = new QSpinBox(this);
    width_->setRange(map_limits::kMinWidth, map_limits::kMaxWidth);
    width_->setValue(map.width);
    width_->setSuffix(" metatiles");
    height_ = new QSpinBox(this);
    height_->setRange(map_limits::kMinHeight, map_limits::kMaxHeight);
    height_->setValue(map.height);
    height_->setSuffix(" metatiles");

    // Anchor: the cell the old content sticks to; the map grows or is cut away from it.
    auto* anchorBox = new QWidget(this);
    auto* anchorGrid = new QGridLayout(anchorBox);
    anchorGrid->setSpacing(2);
    anchorGrid->setContentsMargins(0, 0, 0, 0);
    anchorBox->setFixedSize(3 * 28 + 2 * 2, 3 * 28 + 2 * 2);
    for (int i = 0; i < 9; ++i) {
        auto* b = new QToolButton(anchorBox);
        b->setFixedSize(28, 28);
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setChecked(i == anchor_);
        connect(b, &QToolButton::clicked, this, [this, i] {
            anchor_ = i;
            refresh();
        });
        anchors_[i] = b;
        anchorGrid->addWidget(b, i / 3, i % 3);
    }

    extend_ = new QRadioButton("Extend the edges (each new cell repeats the nearest old one)", this);
    extend_->setChecked(true);
    fillWith_ = new QRadioButton("Fill the static plane with", this);
    fill_ = new QSpinBox(this);
    fill_->setRange(0, 255);
    fill_->setDisplayIntegerBase(16);
    fill_->setPrefix("$");
    fill_->setEnabled(false);
    connect(fillWith_, &QRadioButton::toggled, fill_, &QWidget::setEnabled);
    auto* fillRow = new QHBoxLayout;
    fillRow->addWidget(fillWith_);
    fillRow->addWidget(fill_);
    fillRow->addStretch();
    auto* cellsBox = new QGroupBox("New cells", this);
    auto* cells = new QVBoxLayout(cellsBox);
    cells->addWidget(extend_);
    cells->addLayout(fillRow);
    auto* dynamicNote = new QLabel("New dynamic cells are empty. Terrain drawn with a rule is re-picked along "
                                   "the seam.", this);
    dynamicNote->setWordWrap(true);
    dynamicNote->setStyleSheet("color: #888;");
    cells->addWidget(dynamicNote);

    auto* form = new QFormLayout;
    form->addRow("Width", width_);
    form->addRow("Height", height_);
    form->addRow("Keep content at", anchorBox);
    form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
    width_->setMinimumWidth(160);

    change_ = new QLabel(this);
    change_->setWordWrap(true);
    exportInfo_ = new QLabel(this);
    exportInfo_->setWordWrap(true);

    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons_->button(QDialogButtonBox::Ok)->setText("Resize");
    connect(buttons_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(cellsBox);
    layout->addWidget(change_);
    layout->addWidget(exportInfo_);
    layout->addWidget(buttons_);

    connect(width_, &QSpinBox::valueChanged, this, &ResizeMapDialog::refresh);
    connect(height_, &QSpinBox::valueChanged, this, &ResizeMapDialog::refresh);
    connect(extend_, &QRadioButton::toggled, this, &ResizeMapDialog::refresh);
    connect(fill_, &QSpinBox::valueChanged, this, &ResizeMapDialog::refresh);
    refresh();
    resize(520, 0);
}

int ResizeMapDialog::shiftX() const { return LevelMap::shiftFor(map_.width, width_->value(), anchorX()); }
int ResizeMapDialog::shiftY() const { return LevelMap::shiftFor(map_.height, height_->value(), anchorY()); }

LevelMap ResizeMapDialog::result() const {
    return map_.resized(width_->value(), height_->value(), anchorX(), anchorY(), extend_->isChecked(),
                        static_cast<std::uint8_t>(fill_->value()));
}

void ResizeMapDialog::refresh() {
    // Arrows point the way the map grows (or shrinks) from the anchor.
    static const char* kArrows[9] = {"↖", "↑", "↗", "←", "", "→", "↙", "↓", "↘"};
    const int ax = anchorX(), ay = anchorY();
    for (int i = 0; i < 9; ++i) {
        const int ddx = i % 3 - ax, ddy = i / 3 - ay;
        anchors_[i]->setText(i == anchor_ ? "■"
                             : std::abs(ddx) <= 1 && std::abs(ddy) <= 1 ? kArrows[(ddy + 1) * 3 + ddx + 1] : "");
    }

    const int w = width_->value(), h = height_->value();
    const int left = shiftX(), top = shiftY();
    const int right = w - map_.width - left, bottom = h - map_.height - top;
    QStringList parts;
    if (left) parts << sideText(left, "+", "−") + " columns at the left";
    if (right) parts << sideText(right, "+", "−") + " columns at the right";
    if (top) parts << sideText(top, "+", "−") + " rows at the top";
    if (bottom) parts << sideText(bottom, "+", "−") + " rows at the bottom";
    const bool cuts = left < 0 || right < 0 || top < 0 || bottom < 0;
    change_->setText(parts.isEmpty() ? QString("Same size.")
                                     : QString("%1 x %2 → %3 x %4: %5.%6")
                                           .arg(map_.width).arg(map_.height).arg(w).arg(h).arg(parts.join(", "),
                                               cuts ? " Cut cells are lost." : ""));
    change_->setStyleSheet(cuts ? "color: #e0a030;" : "");

    // What the export would say, so a size the engine can't take shows now.
    const LevelExport e = exportLevel(project_, result(), project_.exports.dynCapacity);
    exportInfo_->setText(e.error.empty() ? "Export: " + QString::fromStdString(e.summary.substr(e.summary.find(':') + 2))
                                         : "Won't export as it stands: " + QString::fromStdString(e.error));
    exportInfo_->setStyleSheet(e.error.empty() ? "color: #888;" : "color: #e05050;");
    buttons_->button(QDialogButtonBox::Ok)->setEnabled(!parts.isEmpty());
}

RenameMapDialog::RenameMapDialog(const Project& project, const LevelMap& map, QWidget* parent)
    : QDialog(parent), project_(project), map_(map) {
    setWindowTitle(QString("Rename %1").arg(QString::fromStdString(map.name)));
    name_ = new QLineEdit(QString::fromStdString(map.name), this);
    name_->setValidator(new QRegularExpressionValidator(kNamePattern, name_));
    name_->selectAll();
    problem_ = new QLabel(this);
    problem_->setWordWrap(true);

    auto* note = new QLabel("Exported files are named after the map (<name>_st, ...), and the game includes "
                            "them by name in demo/src/modes/level/levels.cpp.", this);
    note->setWordWrap(true);
    note->setStyleSheet("color: #888;");

    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons_->button(QDialogButtonBox::Ok)->setText("Rename");
    connect(buttons_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* form = new QFormLayout;
    form->addRow("Name", name_);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(problem_);
    layout->addWidget(note);
    layout->addWidget(buttons_);
    layout->setSizeConstraint(QLayout::SetMinAndMaxSize);
    setMinimumWidth(420);
    connect(name_, &QLineEdit::textChanged, this, &RenameMapDialog::refresh);
    refresh();
}

std::string RenameMapDialog::name() const {
    return name_->text().toStdString();
}

void RenameMapDialog::refresh() {
    const std::string n = name();
    QString issue;
    if (n.empty()) issue = "The map needs a name.";
    else if (n != map_.name && project_.mapIndex(n) >= 0) issue = QString("A map called '%1' already exists.").arg(name_->text());
    problem_->setText(issue);
    problem_->setVisible(!issue.isEmpty());
    problem_->setStyleSheet("color: #e05050;");
    buttons_->button(QDialogButtonBox::Ok)->setEnabled(issue.isEmpty() && n != map_.name);
}
