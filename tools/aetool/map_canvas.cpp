#include "map_canvas.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {
constexpr QRgb kSpawnColours[LevelMap::kPlayers] = {0xFFFF4040, 0xFF40A0FF};
}

MapCanvas::MapCanvas(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
}

void MapCanvas::setMap(LevelMap* map) {
    map_ = map;
    selectedSpawn_ = -1;
    draggingSpawn_ = -1;
    if (!map_) {
        image_ = {};
        setFixedSize(200, 100);
    }
    update();
}

void MapCanvas::setImage(const QImage& image) {
    image_ = image;
    if (!image_.isNull()) setFixedSize(image_.size() * zoom_);
    update();
}

void MapCanvas::setZoom(int zoom) {
    zoom_ = std::clamp(zoom, 1, 8);
    if (!image_.isNull()) setFixedSize(image_.size() * zoom_);
    update();
}

void MapCanvas::setStamp(const QImage& ghost, QSize cells) {
    stamp_ = ghost;
    stampCells_ = cells;
    update();
}

QPoint MapCanvas::cellAt(QPoint levelPx) const {
    return {std::clamp(levelPx.x() / 16, 0, map_->width - 1), std::clamp(levelPx.y() / 16, 0, map_->height - 1)};
}

QRect MapCanvas::stampRect() const {
    if (stamp_.isNull() || hoverCell_.x() < 0 || picking_) return {};
    const int s = 16 * zoom_;
    return {hoverCell_.x() * s, hoverCell_.y() * s, stampCells_.width() * s, stampCells_.height() * s};
}

// From corner to corner, inclusive (QRect::normalized() loses a cell when dragged up or left).
QRect MapCanvas::pickCells() const {
    return QRect(QPoint(std::min(pickFrom_.x(), pickTo_.x()), std::min(pickFrom_.y(), pickTo_.y())),
                 QPoint(std::max(pickFrom_.x(), pickTo_.x()), std::max(pickFrom_.y(), pickTo_.y())));
}

QRect MapCanvas::selectionRect() const {
    if (!picking_) return {};
    const int s = 16 * zoom_;
    const QRect cells = pickCells();
    return {cells.x() * s, cells.y() * s, cells.width() * s, cells.height() * s};
}

void MapCanvas::selectSpawn(int player) {
    selectedSpawn_ = player;
    emit spawnSelected(player);
    update();
}

// Floored, so a drag past the left or top edge reads as outside, not as row/column 0.
QPoint MapCanvas::toLevel(QPointF pos) const {
    return {static_cast<int>(std::floor(pos.x() / zoom_)), static_cast<int>(std::floor(pos.y() / zoom_))};
}

int MapCanvas::spawnAt(QPoint levelPx) const {
    if (!map_) return -1;
    for (int i = LevelMap::kPlayers - 1; i >= 0; --i) {
        const QRect box(map_->spawns[i].x, map_->spawns[i].y, LevelMap::kSpritePx, LevelMap::kSpritePx);
        if (box.contains(levelPx)) return i;
    }
    return -1;
}

void MapCanvas::moveSpawn(int player, int x, int y) {
    Spawn& s = map_->spawns[player];
    const int nx = std::clamp(x, 0, map_->width * 16 - LevelMap::kSpritePx);
    const int ny = std::clamp(y, 0, map_->height * 16 - LevelMap::kSpritePx);
    if (nx == s.x && ny == s.y) return;
    s = {nx, ny};
    emit spawnMoved(player);
    update();
}

// Every cell on the line from the last one painted, so a fast drag leaves no gaps.
void MapCanvas::paintAt(QPoint levelPx, bool erase) {
    const QPoint cell(levelPx.x() >> 4, levelPx.y() >> 4);   // floor: levelPx may be negative
    if (hasLast_ && cell == lastCell_) return;
    const auto emitCell = [&](int x, int y) {
        if (x >= 0 && y >= 0 && x < map_->width && y < map_->height) emit paintCell(x, y, erase);
    };
    if (!hasLast_) {
        emitCell(cell.x(), cell.y());
    } else {
        int x = lastCell_.x(), y = lastCell_.y();
        const int dx = std::abs(cell.x() - x), sx = x < cell.x() ? 1 : -1;
        const int dy = -std::abs(cell.y() - y), sy = y < cell.y() ? 1 : -1;
        int err = dx + dy;
        while (x != cell.x() || y != cell.y()) {
            const int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x += sx; }
            if (e2 <= dx) { err += dx; y += sy; }
            emitCell(x, y);
        }
    }
    lastCell_ = cell;
    hasLast_ = true;
}

void MapCanvas::paintEvent(QPaintEvent* event) {
    QPainter p(this);
    if (!map_ || image_.isNull()) {
        p.fillRect(rect(), palette().window());
        p.drawText(rect(), Qt::AlignCenter, map_ ? "Load a CHR blob" : "No map");
        return;
    }

    // Only the damaged part, so hover overlays stay cheap on big levels.
    const QRect dirty = event->rect();
    const QRect src = QRect(dirty.left() / zoom_, dirty.top() / zoom_, dirty.width() / zoom_ + 2,
                            dirty.height() / zoom_ + 2).intersected(image_.rect());
    p.drawImage(QRect(src.topLeft() * zoom_, src.size() * zoom_), image_, src);

    // Metatile grid, faint, once it is big enough to read.
    if (zoom_ >= 2) {
        p.setPen(QColor(255, 255, 255, 28));
        const int step = 16 * zoom_;
        for (int x = (dirty.left() / step) * step; x <= dirty.right(); x += step) p.drawLine(x, dirty.top(), x, dirty.bottom());
        for (int y = (dirty.top() / step) * step; y <= dirty.bottom(); y += step) p.drawLine(dirty.left(), y, dirty.right(), y);
    }

    // Spawns: Mary-sized boxes, the selected one solid.
    for (int i = 0; i < LevelMap::kPlayers; ++i) {
        const Spawn& s = map_->spawns[i];
        const QRect box(s.x * zoom_, s.y * zoom_, LevelMap::kSpritePx * zoom_, LevelMap::kSpritePx * zoom_);
        QColor fill(kSpawnColours[i]);
        fill.setAlpha(i == selectedSpawn_ ? 150 : 80);
        p.fillRect(box, fill);
        p.setPen(QPen(QColor(kSpawnColours[i]), i == selectedSpawn_ ? 3 : 2));
        p.drawRect(box.adjusted(0, 0, -1, -1));
        p.setPen(Qt::white);
        p.drawText(box, Qt::AlignCenter, QString("P%1").arg(i + 1));
    }

    // The pattern brush, ghosted where a click would stamp it.
    if (const QRect r = stampRect(); !r.isEmpty()) {
        p.setOpacity(0.6);
        p.drawImage(r, stamp_);
        p.setOpacity(1);
        p.setPen(QPen(QColor(255, 210, 0), 2, Qt::DashLine));
        p.drawRect(r.adjusted(0, 0, -1, -1));
    }
    if (const QRect r = selectionRect(); !r.isEmpty()) {
        p.fillRect(r, QColor(80, 160, 255, 60));
        p.setPen(QPen(QColor(80, 160, 255), 2));
        p.drawRect(r.adjusted(0, 0, -1, -1));
        const QRect cells = pickCells();
        const QString size = QString("%1 x %2").arg(cells.width()).arg(cells.height());
        const QRect tag(r.left(), r.top() - 16 >= 0 ? r.top() - 16 : r.top(), p.fontMetrics().horizontalAdvance(size) + 8, 16);
        p.fillRect(tag, QColor(0, 0, 0, 190));
        p.setPen(Qt::white);
        p.drawText(tag, Qt::AlignCenter, size);
    }
}

void MapCanvas::mousePressEvent(QMouseEvent* event) {
    if (!map_ || image_.isNull()) return;
    setFocus();
    const QPoint at = toLevel(event->position());

    if (event->button() == Qt::LeftButton) {
        if (const int spawn = spawnAt(at); spawn >= 0) {
            draggingSpawn_ = spawn;
            grab_ = at - QPoint(map_->spawns[spawn].x, map_->spawns[spawn].y);
            selectSpawn(spawn);
            return;
        }
    }
    if (event->button() == Qt::RightButton) {
        picking_ = true;
        pickFrom_ = pickTo_ = cellAt(at);
        update();
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    paintButton_ = Qt::LeftButton;
    erasing_ = event->modifiers() & Qt::ShiftModifier;
    hasLast_ = false;
    if (!erasing_) {
        const QPoint cell = cellAt(at);
        emit strokeStarted(cell.x(), cell.y());
    }
    paintAt(at, erasing_);
}

void MapCanvas::mouseMoveEvent(QMouseEvent* event) {
    if (!map_ || image_.isNull()) return;
    const QPoint at = toLevel(event->position());
    const bool inside = at.x() >= 0 && at.y() >= 0 && at.x() < map_->width * 16 && at.y() < map_->height * 16;
    emit hovered(inside ? at.x() / 16 : -1, inside ? at.y() / 16 : -1, inside ? at.x() : -1, inside ? at.y() : -1);

    if (draggingSpawn_ >= 0) {
        moveSpawn(draggingSpawn_, at.x() - grab_.x(), at.y() - grab_.y());
        return;
    }
    if (picking_) {
        if (const QPoint cell = cellAt(at); cell != pickTo_) {
            const QRect before = selectionRect();
            pickTo_ = cell;
            update(before.united(selectionRect()).adjusted(-2, -18, 2, 2));
        }
        return;
    }
    if (paintButton_) paintAt(at, erasing_);

    const QPoint cell = inside ? QPoint(at.x() / 16, at.y() / 16) : QPoint(-1, -1);
    if (cell != hoverCell_ && !stamp_.isNull()) {
        const QRect before = stampRect();
        hoverCell_ = cell;
        update(before.united(stampRect()).adjusted(-2, -2, 2, 2));
    }
    hoverCell_ = cell;
    setCursor(spawnAt(at) >= 0 ? Qt::OpenHandCursor : Qt::CrossCursor);
}

void MapCanvas::mouseReleaseEvent(QMouseEvent* event) {
    if (picking_ && event->button() == Qt::RightButton) {
        picking_ = false;
        const QRect cells = pickCells();
        hoverCell_ = pickTo_;   // the ghost starts under the cursor
        update();
        emit patternPicked(cells);
        return;
    }
    draggingSpawn_ = -1;
    paintButton_ = 0;
    hasLast_ = false;
}

// Arrows nudge the selected spawn a pixel, Shift a metatile.
void MapCanvas::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape && !stamp_.isNull() && selectedSpawn_ < 0) {
        emit stampDropped();
        return;
    }
    if (!map_ || selectedSpawn_ < 0) {
        QWidget::keyPressEvent(event);
        return;
    }
    const int step = (event->modifiers() & Qt::ShiftModifier) ? 16 : 1;
    const Spawn& s = map_->spawns[selectedSpawn_];
    switch (event->key()) {
        case Qt::Key_Left:   moveSpawn(selectedSpawn_, s.x - step, s.y); break;
        case Qt::Key_Right:  moveSpawn(selectedSpawn_, s.x + step, s.y); break;
        case Qt::Key_Up:     moveSpawn(selectedSpawn_, s.x, s.y - step); break;
        case Qt::Key_Down:   moveSpawn(selectedSpawn_, s.x, s.y + step); break;
        case Qt::Key_Escape: selectSpawn(-1); break;
        default:             QWidget::keyPressEvent(event); break;
    }
}

void MapCanvas::wheelEvent(QWheelEvent* event) {
    if (event->modifiers() & Qt::ControlModifier) {
        emit zoomRequested(event->angleDelta().y() > 0 ? 1 : -1);
        event->accept();
        return;
    }
    event->ignore();   // let the scroll area scroll
}

void MapCanvas::leaveEvent(QEvent*) {
    emit hovered(-1, -1, -1, -1);
    if (!stamp_.isNull()) {
        const QRect before = stampRect();
        hoverCell_ = {-1, -1};
        update(before.adjusted(-2, -2, 2, 2));
    }
}
