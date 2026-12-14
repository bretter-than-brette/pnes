#include "blob_map.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>

namespace {
constexpr int kCell = ChrBlob::kTileSide * BlobMap::kZoom;
constexpr int kBankRows = ChrBlob::kBankTiles / 16;

QString hex4(int v) { return "$" + QString("%1").arg(v, 4, 16, QChar('0')).toUpper(); }
}

BlobMap::BlobMap(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
}

void BlobMap::setBlob(const QImage& tiles) {
    tiles_ = tiles;
    if (tiles_.isNull()) setMinimumSize(kGutter + 16 * kCell, 120);
    else setFixedSize(kGutter + tiles_.width() * kZoom, tiles_.height() * kZoom);
    updateGeometry();
    update();
}

void BlobMap::setRegions(const std::vector<AnimatedRegion>* regions, int selected, int playing) {
    regions_ = regions;
    selected_ = selected;
    playing_ = playing;
    update();
}

QColor BlobMap::regionColour(int index) const {
    return QColor::fromHsv((index * 67 + 20) % 360, 200, 255);
}

int BlobMap::tileAt(QPoint pos) const {
    const int rows = tiles_.height() / ChrBlob::kTileSide;
    const int col = std::clamp((pos.x() - kGutter) / kCell, 0, 15);
    const int row = std::clamp(pos.y() / kCell, 0, std::max(0, rows - 1));
    return row * 16 + col;
}

// Tiles covering bytes [firstByte, endByte), one shape across however many rows.
QPainterPath BlobMap::tilesPath(int firstByte, int endByte) const {
    const int first = firstByte / ChrBlob::kTileBytes;
    const int end = (endByte + ChrBlob::kTileBytes - 1) / ChrBlob::kTileBytes;
    QPainterPath shape;
    for (int t = first; t < end;) {
        const int row = t / 16;
        const int last = std::min(end, (row + 1) * 16);
        shape.addRect(kGutter + (t % 16) * kCell, row * kCell, (last - t) * kCell, kCell);
        t = last;
    }
    return shape.simplified();
}

std::pair<int, int> BlobMap::dragRange() const {
    const int a = std::min(anchor_, current_);
    const int b = std::max(anchor_, current_);
    if (tileSnap_) return {a * ChrBlob::kTileBytes, (b - a + 1) * ChrBlob::kTileBytes};
    const int b0 = a / ChrBlob::kBankTiles;
    const int b1 = b / ChrBlob::kBankTiles;
    return {b0 * ChrBlob::kBankBytes, (b1 - b0 + 1) * ChrBlob::kBankBytes};
}

void BlobMap::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().base());

    if (tiles_.isNull()) {
        p.drawText(rect(), Qt::AlignCenter, "Load a CHR blob to see it here.\nRegions can still be typed in.");
        return;
    }

    p.drawImage(QRect(kGutter, 0, tiles_.width() * kZoom, tiles_.height() * kZoom), tiles_);

    // Bank boundaries and labels.
    const int banks = tiles_.height() / ChrBlob::kTileSide / kBankRows;
    for (int b = 0; b < banks; ++b) {
        const int y = b * kBankRows * kCell;
        p.setPen(QColor(120, 120, 120));
        p.drawLine(0, y, width(), y);
        p.setPen(palette().text().color());
        p.drawText(QRect(4, y + 2, kGutter - 8, kBankRows * kCell - 4), Qt::AlignLeft | Qt::AlignTop,
                   QString("%1\nbank %2").arg(hex4(b * ChrBlob::kBankBytes),
                                               QString("%1").arg(b, 2, 16, QChar('0')).toUpper()));
    }

    if (regions_) {
        for (int i = 0; i < static_cast<int>(regions_->size()); ++i) {
            const AnimatedRegion& r = (*regions_)[i];
            const QColor colour = regionColour(i);
            const bool sel = i == selected_;

            QColor fill = colour;
            fill.setAlpha(sel ? 90 : 50);
            p.fillPath(tilesPath(r.lma, r.lma + r.size), fill);

            // Each frame outlined and numbered; the first also carries the name.
            for (int f = 0; f < r.frames(); ++f) {
                const int start = r.lma + f * r.frameSize;
                const QPainterPath slice = tilesPath(start, start + r.frameSize);
                const bool playing = sel && f == playing_;
                if (playing) {
                    QColor hot = colour;
                    hot.setAlpha(40);
                    p.fillPath(slice, hot);
                }
                p.strokePath(slice, QPen(playing ? QColor(Qt::white) : colour, playing ? 3 : (sel ? 2 : 1)));

                const QString label = f == 0 ? QString("%1  %2").arg(QString::fromStdString(r.name)).arg(f + 1)
                                             : QString::number(f + 1);
                const QRectF at = slice.boundingRect();
                const QRect box = p.fontMetrics().boundingRect(label).adjusted(-3, -1, 3, 1);
                const QRect placed(QPoint(static_cast<int>(at.left()) + 3, static_cast<int>(at.top()) + 3), box.size());
                p.fillRect(placed, QColor(0, 0, 0, 180));
                p.setPen(playing ? QColor(Qt::white) : colour);
                p.drawText(placed, Qt::AlignCenter, label);
            }
        }
    }

    if (dragging_ && moved_) {
        const auto [lma, size] = dragRange();
        const QPainterPath shape = tilesPath(lma, lma + size);
        p.fillPath(shape, QColor(255, 255, 255, 70));
        p.strokePath(shape, QPen(Qt::white, 2, Qt::DashLine));
    }
}

void BlobMap::mousePressEvent(QMouseEvent* event) {
    if (tiles_.isNull() || event->button() != Qt::LeftButton) return;
    dragging_ = true;
    moved_ = false;
    tileSnap_ = event->modifiers() & Qt::ShiftModifier;
    pressPos_ = event->position().toPoint();
    anchor_ = current_ = tileAt(pressPos_);
}

void BlobMap::mouseMoveEvent(QMouseEvent* event) {
    if (!dragging_) return;
    const QPoint pos = event->position().toPoint();
    if ((pos - pressPos_).manhattanLength() > 4) moved_ = true;
    current_ = tileAt(pos);
    update();
}

void BlobMap::mouseReleaseEvent(QMouseEvent* event) {
    if (!dragging_ || event->button() != Qt::LeftButton) return;
    dragging_ = false;
    update();

    if (moved_) {
        const auto [lma, size] = dragRange();
        emit regionDrawn(lma, size);
        return;
    }

    // A click: the topmost region under it, if any.
    const int byte = anchor_ * ChrBlob::kTileBytes;
    int hit = -1;
    if (regions_)
        for (int i = 0; i < static_cast<int>(regions_->size()); ++i)
            if (byte >= (*regions_)[i].lma && byte < (*regions_)[i].lma + (*regions_)[i].size) hit = i;
    emit regionClicked(hit);
}

QSize BlobMap::sizeHint() const {
    return tiles_.isNull() ? QSize(kGutter + 16 * kCell, 120)
                           : QSize(kGutter + tiles_.width() * kZoom, tiles_.height() * kZoom);
}
