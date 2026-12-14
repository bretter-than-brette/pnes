#include "new_map.hpp"

#include "map_limits.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {
constexpr int kPcFrameWidth  = map_limits::kMinWidth;    // metatiles in one 16:9 PC frame
constexpr int kPcFrameHeight = map_limits::kMinHeight;
}

NewMapDialog::NewMapDialog(const Project& project, QWidget* parent) : QDialog(parent), project_(project) {
    setWindowTitle("New Map");

    name_ = new QLineEdit(this);
    // Like the game's level files (1-1_st): digits may lead, hyphens allowed.
    name_->setValidator(new QRegularExpressionValidator(QRegularExpression("[A-Za-z0-9_-]+"), name_));
    for (int n = 1;; ++n) {
        const std::string candidate = "map_" + std::to_string(n);
        if (project.mapIndex(candidate) < 0) {
            name_->setText(QString::fromStdString(candidate));
            break;
        }
    }

    layout_ = new QComboBox(this);
    for (const MetatileLayout& l : project.layouts) layout_->addItem(QString::fromStdString(l.name));
    layout_->setCurrentIndex(std::max(0, project.layoutIndex(project.activeLayout)));

    width_ = new QSpinBox(this);
    width_->setRange(map_limits::kMinWidth, map_limits::kMaxWidth);
    width_->setValue(map_limits::kMinWidth);
    width_->setSuffix(" metatiles");
    height_ = new QSpinBox(this);
    height_->setRange(map_limits::kMinHeight, map_limits::kMaxHeight);
    height_->setValue(map_limits::kMinHeight);
    height_->setSuffix(" metatiles");
    fill_ = new QSpinBox(this);
    fill_->setRange(0, 255);
    fill_->setDisplayIntegerBase(16);
    fill_->setPrefix("$");
    sizeInfo_ = new QLabel(this);

    auto* form = new QFormLayout;
    form->addRow("Name", name_);
    form->addRow("Metatile layout", layout_);
    form->addRow("Width", width_);
    form->addRow("Height", height_);
    form->addRow("Fill static plane with", fill_);
    form->addRow(sizeInfo_);

    auto* limits = new QLabel(QString("Smallest is one 16:9 PC frame (%1 x %2). Largest the engine addresses is "
                                      "%3 x %4, but on NES the whole static plane (width x height bytes) "
                                      "must fit the %5 KiB level-data bank.")
                                  .arg(map_limits::kMinWidth).arg(map_limits::kMinHeight)
                                  .arg(map_limits::kMaxWidth).arg(map_limits::kMaxHeight)
                                  .arg(map_limits::kLevelBankBytes / 1024),
                              this);
    limits->setWordWrap(true);
    limits->setStyleSheet("color: #888;");

    bank_ = new QProgressBar(this);
    bank_->setRange(0, map_limits::kLevelBankBytes);
    bank_->setTextVisible(true);
    bankInfo_ = new QLabel(this);
    bankInfo_->setWordWrap(true);
    auto* budgetBox = new QGroupBox("NES budget", this);
    auto* budget = new QVBoxLayout(budgetBox);
    budget->addWidget(bank_);
    budget->addWidget(bankInfo_);

    problem_ = new QLabel(this);
    problem_->setStyleSheet("color: #e05050;");
    problem_->setWordWrap(true);
    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons_->button(QDialogButtonBox::Ok)->setText("Create");
    connect(buttons_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(limits);
    layout->addWidget(budgetBox);
    layout->addWidget(problem_);
    layout->addWidget(buttons_);

    connect(name_, &QLineEdit::textEdited, this, &NewMapDialog::refresh);
    connect(width_, &QSpinBox::valueChanged, this, &NewMapDialog::refresh);
    connect(height_, &QSpinBox::valueChanged, this, &NewMapDialog::refresh);
    refresh();
    resize(480, 0);
}

QString NewMapDialog::problem() const {
    if (name_->text().isEmpty()) return "The map needs a name.";
    if (project_.mapIndex(name_->text().toStdString()) >= 0)
        return QString("A map called '%1' already exists.").arg(name_->text());
    if (width_->value() * height_->value() > map_limits::kLevelBankBytes)
        return QString("Too big for the NES level-data bank: %1 x %2 = %3 bytes of %4.")
            .arg(width_->value()).arg(height_->value())
            .arg(width_->value() * height_->value()).arg(map_limits::kLevelBankBytes);
    return {};
}

void NewMapDialog::refresh() {
    const int w = width_->value();
    const int h = height_->value();
    sizeInfo_->setText(QString("%1 x %2 px, %3 x %4 PC frames")
                           .arg(w * 16).arg(h * 16)
                           .arg(static_cast<double>(w) / kPcFrameWidth, 0, 'f', 1)
                           .arg(static_cast<double>(h) / kPcFrameHeight, 0, 'f', 1));

    const int bytes = w * h;
    bank_->setValue(std::min(bytes, map_limits::kLevelBankBytes));
    bank_->setFormat(QString("static plane %1 / %2 bytes").arg(bytes).arg(map_limits::kLevelBankBytes));
    bank_->setStyleSheet(bytes > map_limits::kLevelBankBytes ? "QProgressBar::chunk { background: #e05050; }" : "");
    bankInfo_->setText(QString("The dynamic plane's run lengths and the spawns share what's left of the bank "
                               "(%1 bytes). The collision window takes %2 x %3 = %4 bytes of PRG-RAM.")
                           .arg(std::max(0, map_limits::kLevelBankBytes - bytes))
                           .arg(map_limits::kNesColMapColumns).arg(h)
                           .arg(map_limits::kNesColMapColumns * h));

    const QString issue = problem();
    problem_->setText(issue);
    buttons_->button(QDialogButtonBox::Ok)->setEnabled(issue.isEmpty());
}

LevelMap NewMapDialog::map() const {
    LevelMap m{name_->text().toStdString(), layout_->currentText().toStdString(), width_->value(), height_->value()};
    m.staticCells.assign(static_cast<std::size_t>(m.width) * m.height, static_cast<std::uint8_t>(fill_->value()));
    m.dynamicCells.assign(m.staticCells.size(), 0);
    m.ensureSpawns();
    return m;
}
