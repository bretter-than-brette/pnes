#include "map_canvas.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>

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

void MapCanvas::selectSpawn(int player) {
    selectedSpawn_ = player;
    emit spawnSelected(player);
    update();
}

QPoint MapCanvas::toLevel(QPointF pos) const {
    return {static_cast<int>(pos.x()) / zoom_, static_cast<int>(pos.y()) / zoom_};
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

void MapCanvas::paintAt(QPoint levelPx, bool erase) {
    const QPoint cell(levelPx.x() / 16, levelPx.y() / 16);
    if (cell == lastCell_ || cell.x() < 0 || cell.y() < 0 || cell.x() >= map_->width || cell.y() >= map_->height)
        return;
    lastCell_ = cell;
    emit paintCell(cell.x(), cell.y(), erase);
}

void MapCanvas::paintEvent(QPaintEvent* event) {
    QPainter p(this);
    if (!map_ || image_.isNull()) {
        p.fillRect(rect(), palette().window());
        p.drawText(rect(), Qt::AlignCenter, map_ ? "Load a CHR blob" : "No map");
        return;
    }

    p.drawImage(rect(), image_);

    // Metatile grid, faint, once it is big enough to read.
    if (zoom_ >= 2) {
        p.setPen(QColor(255, 255, 255, 28));
        const QRect dirty = event->rect();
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
    if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton) return;
    paintButton_ = event->button();
    lastCell_ = {-1, -1};
    paintAt(at, paintButton_ == Qt::RightButton);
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
    if (paintButton_) paintAt(at, paintButton_ == Qt::RightButton);
    setCursor(spawnAt(at) >= 0 ? Qt::OpenHandCursor : Qt::CrossCursor);
}

void MapCanvas::mouseReleaseEvent(QMouseEvent*) {
    draggingSpawn_ = -1;
    paintButton_ = 0;
}

// Arrows nudge the selected spawn a pixel, Shift a metatile.
void MapCanvas::keyPressEvent(QKeyEvent* event) {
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
}
