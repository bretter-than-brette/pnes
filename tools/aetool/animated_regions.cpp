#include "animated_regions.hpp"

#include "blob_map.hpp"
#include "chr_render.hpp"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace {
constexpr int kMaxBlobBytes = 256 * 1024;   // MMC3's CHR ceiling
constexpr int kPreviewW     = 512;
constexpr int kPreviewH     = 192;

QString hex4(int v) { return "$" + QString("%1").arg(v, 4, 16, QChar('0')).toUpper(); }

QString sizeText(int bytes) {
    return bytes % 1024 == 0 ? QString("%1 KiB").arg(bytes / 1024) : QString("%1 bytes").arg(bytes);
}

QSpinBox* hexSpin(int min, int max, int step, QWidget* parent) {
    auto* spin = new QSpinBox(parent);
    spin->setDisplayIntegerBase(16);
    spin->setPrefix("0x");
    spin->setRange(min, max);
    spin->setSingleStep(step);
    return spin;
}
}

AnimatedRegionsDialog::AnimatedRegionsDialog(const std::vector<AnimatedRegion>& initial, const ChrBlob& blob,
                                             QWidget* parent)
    : QDialog(parent), regions_(initial), tiles_(renderBlobTiles(blob)),
      blobBytes_(blob.empty() ? kMaxBlobBytes : blob.bankCount() * ChrBlob::kBankBytes) {
    setWindowTitle("Animated Regions");

    // Left: the blob.
    map_ = new BlobMap(this);
    map_->setBlob(tiles_);
    connect(map_, &BlobMap::regionDrawn, this, &AnimatedRegionsDialog::addRegion);
    connect(map_, &BlobMap::regionClicked, this, &AnimatedRegionsDialog::select);

    auto* scroll = new QScrollArea(this);
    scroll->setWidget(map_);
    scroll->setWidgetResizable(false);
    scroll->setMinimumWidth(map_->sizeHint().width() + 24);

    auto* hint = new QLabel("Drag across the blob to add a region (snaps to 1 KiB banks, Shift for "
                            "single tiles). Numbers mark each frame; the white one is playing.", this);
    hint->setWordWrap(true);

    auto* left = new QVBoxLayout;
    left->addWidget(hint);
    left->addWidget(scroll, 1);

    // Right: list, details, preview.
    list_ = new QListWidget(this);
    connect(list_, &QListWidget::currentRowChanged, this, &AnimatedRegionsDialog::select);

    auto* add = new QPushButton("Add", this);
    connect(add, &QPushButton::clicked, this, [this] {
        int lma = regions_.empty() ? 0 : regions_.back().lma + regions_.back().size;
        lma = std::min(lma, blobBytes_ - ChrBlob::kBankBytes);
        addRegion(lma, ChrBlob::kBankBytes);
    });
    remove_ = new QPushButton("Remove", this);
    connect(remove_, &QPushButton::clicked, this, &AnimatedRegionsDialog::removeSelected);
    auto* del = new QShortcut(QKeySequence::Delete, list_);
    connect(del, &QShortcut::activated, this, &AnimatedRegionsDialog::removeSelected);

    auto* listButtons = new QHBoxLayout;
    listButtons->addWidget(add);
    listButtons->addWidget(remove_);
    listButtons->addStretch(1);

    auto* regionsBox = new QGroupBox("Regions", this);
    auto* regionsLayout = new QVBoxLayout(regionsBox);
    regionsLayout->addWidget(list_);
    regionsLayout->addLayout(listButtons);

    name_ = new QLineEdit(this);
    name_->setPlaceholderText("e.g. generic_animated");
    name_->setValidator(new QRegularExpressionValidator(QRegularExpression("[A-Za-z_][A-Za-z0-9_]*"), name_));
    lma_ = hexSpin(0, blobBytes_ - 1, ChrBlob::kBankBytes, this);
    size_ = hexSpin(ChrBlob::kTileBytes, blobBytes_, ChrBlob::kBankBytes, this);
    frameSize_ = hexSpin(ChrBlob::kTileBytes, blobBytes_, ChrBlob::kBankBytes, this);
    frames_ = new QLabel(this);
    rate_ = new QSpinBox(this);
    rate_->setRange(1, 255);
    rate_->setSuffix(" vblanks per frame");
    connect(rate_, &QSpinBox::valueChanged, this, &AnimatedRegionsDialog::editSelected);
    connect(name_, &QLineEdit::textEdited, this, &AnimatedRegionsDialog::editSelected);
    connect(lma_, &QSpinBox::valueChanged, this, &AnimatedRegionsDialog::editSelected);
    connect(size_, &QSpinBox::valueChanged, this, &AnimatedRegionsDialog::editSelected);
    connect(frameSize_, &QSpinBox::valueChanged, this, &AnimatedRegionsDialog::editSelected);

    auto* detailBox = new QGroupBox("Selected region", this);
    auto* form = new QFormLayout(detailBox);
    form->addRow("Name", name_);
    form->addRow("Origin (LMA)", lma_);
    form->addRow("Size", size_);
    form->addRow("Frame size", frameSize_);
    form->addRow("Frames", frames_);
    form->addRow("Frame time", rate_);

    preview_ = new QLabel(this);
    preview_->setFixedSize(kPreviewW, kPreviewH);
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setStyleSheet("background: #202020; color: #aaa;");
    frameInfo_ = new QLabel(this);
    play_ = new QCheckBox("Play", this);
    play_->setChecked(true);
    auto* step = new QPushButton("Step", this);
    connect(step, &QPushButton::clicked, this, [this] {
        if (selected_ < 0) return;
        play_->setChecked(false);
        frame_ = (frame_ + 1) % regions_[selected_].frames();
        showFrame();
    });

    auto* controls = new QHBoxLayout;
    controls->addWidget(play_);
    controls->addWidget(step);
    controls->addStretch(1);

    auto* previewBox = new QGroupBox("Preview of the selected region", this);
    auto* previewLayout = new QVBoxLayout(previewBox);
    previewLayout->addWidget(preview_);
    previewLayout->addWidget(frameInfo_);
    previewLayout->addLayout(controls);

    auto* right = new QVBoxLayout;
    right->addWidget(regionsBox, 1);
    right->addWidget(detailBox);
    right->addWidget(previewBox);

    auto* columns = new QHBoxLayout;
    columns->addLayout(left, 1);
    columns->addLayout(right);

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

    // NTSC vblank rate drives the preview.
    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);
    connect(timer_, &QTimer::timeout, this, &AnimatedRegionsDialog::tick);
    timer_->start(1000 / 60);

    for (const AnimatedRegion& r : regions_) originals_.push_back(r.name);
    // Older projects saved regions without names.
    for (AnimatedRegion& r : regions_)
        if (r.name.empty()) r.name = unusedName();

    select(regions_.empty() ? -1 : 0);
    resize(1000, 760);
}

std::vector<std::pair<std::string, std::string>> AnimatedRegionsDialog::renames() const {
    std::vector<std::pair<std::string, std::string>> out;
    for (std::size_t i = 0; i < regions_.size(); ++i)
        if (!originals_[i].empty() && originals_[i] != regions_[i].name)
            out.emplace_back(originals_[i], regions_[i].name);
    return out;
}

std::string AnimatedRegionsDialog::unusedName() const {
    for (int n = 1;; ++n) {
        const std::string candidate = "animated_" + std::to_string(n);
        if (std::none_of(regions_.begin(), regions_.end(),
                         [&](const AnimatedRegion& r) { return r.name == candidate; }))
            return candidate;
    }
}

// Names are project-wide globals, so they must be set and unique.
QString AnimatedRegionsDialog::duplicateName() const {
    std::set<std::string> seen;
    for (const AnimatedRegion& r : regions_) {
        if (r.name.empty()) return "Every region needs a name.";
        if (!seen.insert(r.name).second)
            return QString("'%1' is used by more than one region.").arg(QString::fromStdString(r.name));
    }
    return {};
}

void AnimatedRegionsDialog::select(int index) {
    selected_ = (index >= 0 && index < static_cast<int>(regions_.size())) ? index : -1;
    frame_ = 0;
    ticks_ = 0;
    refresh();
}

void AnimatedRegionsDialog::addRegion(int lma, int size) {
    regions_.push_back({unusedName(), lma, size, ChrBlob::kBankBytes});
    originals_.emplace_back();
    select(static_cast<int>(regions_.size()) - 1);
    name_->setFocus();
    name_->selectAll();
}

void AnimatedRegionsDialog::removeSelected() {
    if (selected_ < 0) return;
    regions_.erase(regions_.begin() + selected_);
    originals_.erase(originals_.begin() + selected_);
    select(std::min(selected_, static_cast<int>(regions_.size()) - 1));
}

void AnimatedRegionsDialog::editSelected() {
    if (selected_ < 0) return;
    AnimatedRegion& r = regions_[selected_];
    r.name = name_->text().toStdString();
    r.lma = lma_->value();
    r.size = size_->value();
    r.frameSize = frameSize_->value();
    r.rate = rate_->value();
    frame_ %= r.frames();
    refresh();
}

void AnimatedRegionsDialog::refresh() {
    {
        const QSignalBlocker block(list_);
        list_->clear();
        for (int i = 0; i < static_cast<int>(regions_.size()); ++i) {
            const AnimatedRegion& r = regions_[i];
            QPixmap swatch(14, 14);
            swatch.fill(map_->regionColour(i));
            list_->addItem(new QListWidgetItem(
                QIcon(swatch), QString("%1\n    %2 – %3   %4 frames of %5")
                                   .arg(QString::fromStdString(r.name), hex4(r.lma), hex4(r.lma + r.size - 1))
                                   .arg(r.frames())
                                   .arg(sizeText(r.frameSize))));
        }
        list_->setCurrentRow(selected_);
    }

    const bool has = selected_ >= 0;
    for (QWidget* w : std::initializer_list<QWidget*>{remove_, name_, lma_, size_, frameSize_, rate_})
        w->setEnabled(has);
    {
        const QSignalBlocker b0(name_), b1(lma_), b2(size_), b3(frameSize_), b4(rate_);
        const AnimatedRegion blank{};
        const AnimatedRegion& r = has ? regions_[selected_] : blank;
        if (name_->text().toStdString() != r.name) name_->setText(QString::fromStdString(r.name));
        lma_->setValue(r.lma);
        size_->setValue(r.size);
        frameSize_->setValue(r.frameSize);
        rate_->setValue(r.rate);
    }
    if (has) {
        const AnimatedRegion& r = regions_[selected_];
        QString text = QString("%1  (size ÷ frame size)").arg(r.frames());
        if (r.size % r.frameSize) text += QString("\n%1 left over at the end").arg(sizeText(r.size % r.frameSize));
        frames_->setText(text);
    } else {
        frames_->setText("-");
    }

    const QString problem = duplicateName();
    problem_->setText(problem);
    buttons_->button(QDialogButtonBox::Ok)->setEnabled(problem.isEmpty());

    showFrame();
}

void AnimatedRegionsDialog::tick() {
    if (selected_ < 0 || !play_->isChecked()) return;
    if (++ticks_ < regions_[selected_].rate) return;
    ticks_ = 0;
    frame_ = (frame_ + 1) % regions_[selected_].frames();
    showFrame();
}

// Frame f is frameSize bytes from lma + f * frameSize, laid out 16 tiles across.
void AnimatedRegionsDialog::showFrame() {
    map_->setRegions(&regions_, selected_, selected_ >= 0 ? frame_ : -1);

    if (selected_ < 0 || tiles_.isNull()) {
        preview_->setPixmap({});
        preview_->setText(selected_ < 0 ? "No region selected" : "No CHR blob loaded");
        frameInfo_->clear();
        return;
    }

    const AnimatedRegion& r = regions_[selected_];
    constexpr int kSide = ChrBlob::kTileSide;
    const int start = r.lma + frame_ * r.frameSize;
    const int count = r.frameSize / ChrBlob::kTileBytes;
    const int totalTiles = (tiles_.width() / kSide) * (tiles_.height() / kSide);

    QImage img(16 * kSide, std::max(1, (count + 15) / 16) * kSide, QImage::Format_RGB32);
    img.fill(QColor(32, 32, 32));
    QPainter p(&img);
    for (int i = 0; i < count; ++i) {
        const int t = start / ChrBlob::kTileBytes + i;
        if (t >= totalTiles) break;
        p.drawImage((i % 16) * kSide, (i / 16) * kSide, tiles_, (t % 16) * kSide, (t / 16) * kSide, kSide, kSide);
    }
    p.end();

    const int zoom = std::max(1, std::min(kPreviewW / img.width(), kPreviewH / img.height()));
    preview_->setPixmap(QPixmap::fromImage(img.scaled(img.size() * zoom)));
    frameInfo_->setText(QString("%1   frame %2 of %3   blob %4 – %5")
                            .arg(QString::fromStdString(r.name))
                            .arg(frame_ + 1).arg(r.frames())
                            .arg(hex4(start), hex4(start + r.frameSize - 1)));
}
