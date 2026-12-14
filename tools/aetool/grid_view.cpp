#include "grid_view.hpp"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>

GridView::GridView(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void GridView::setImage(const QImage& image, int columns, int rows) {
    image_ = image;
    columns_ = columns;
    rows_ = rows;
    update();
}

void GridView::setSelected(int cell) {
    selected_ = cell;
    update();
}

void GridView::setEmptyText(const QString& text) {
    emptyText_ = text;
    update();
}

void GridView::setBands(int rowsPerBand, const QStringList& labels) {
    bandRows_ = rowsPerBand;
    bandLabels_ = labels;
    update();
}

void GridView::setOverlays(std::vector<GridOverlay> overlays) {
    overlays_ = std::move(overlays);
    update();
}

// Largest whole-number scale that fits, centred.
QRect GridView::gridRect() const {
    if (image_.isNull()) return {};
    const int scale = std::max(1, std::min(width() / image_.width(), height() / image_.height()));
    const int w = image_.width() * scale;
    const int h = image_.height() * scale;
    return {(width() - w) / 2, (height() - h) / 2, w, h};
}

QRect GridView::cellRect(int cell) const {
    const QRect grid = gridRect();
    const int cw = grid.width() / columns_;
    const int ch = grid.height() / rows_;
    return {grid.x() + (cell % columns_) * cw, grid.y() + (cell / columns_) * ch, cw, ch};
}

int GridView::cellAt(QPoint pos) const {
    const QRect grid = gridRect();
    if (image_.isNull() || !grid.contains(pos)) return -1;
    const int col = (pos.x() - grid.x()) * columns_ / grid.width();
    const int row = (pos.y() - grid.y()) * rows_ / grid.height();
    return row * columns_ + col;
}

void GridView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().window());

    if (image_.isNull()) {
        p.drawText(rect(), Qt::AlignCenter, emptyText_);
        return;
    }

    const QRect grid = gridRect();
    p.drawImage(grid, image_);

    p.setPen(QColor(255, 255, 255, 40));
    for (int c = 1; c < columns_; ++c) {
        const int x = grid.x() + c * grid.width() / columns_;
        p.drawLine(x, grid.top(), x, grid.bottom());
    }
    for (int r = 1; r < rows_; ++r) {
        const int y = grid.y() + r * grid.height() / rows_;
        p.drawLine(grid.left(), y, grid.right(), y);
    }

    if (bandRows_ > 0) {
        p.setPen(QPen(QColor(255, 200, 0), 2));
        for (int r = bandRows_; r < rows_; r += bandRows_) {
            const int y = grid.y() + r * grid.height() / rows_;
            p.drawLine(grid.left(), y, grid.right(), y);
        }
        const QFontMetrics fm(font());
        for (int b = 0; b < bandLabels_.size() && b * bandRows_ < rows_; ++b) {
            const QPoint at = cellRect(b * bandRows_ * columns_).topLeft() + QPoint(2, 2);
            const QRect box = fm.boundingRect(bandLabels_[b]).translated(at - fm.boundingRect(bandLabels_[b]).topLeft())
                                  .adjusted(-2, -1, 2, 1);
            p.fillRect(box, QColor(0, 0, 0, 170));
            p.setPen(QColor(255, 200, 0));
            p.drawText(box, Qt::AlignCenter, bandLabels_[b]);
        }
    }

    // Overlays: wash and labels per cell, then each block's outline.
    for (const GridOverlay& o : overlays_) {
        QColor wash = o.colour;
        wash.setAlpha(o.emphasised ? 70 : 45);
        QFont small = font();
        small.setBold(true);
        small.setPointSizeF(small.pointSizeF() * 0.75);
        p.setFont(small);
        for (const auto& [cell, text] : o.labels) {
            const QRect r = cellRect(cell);
            p.fillRect(r, wash);
            const QRect tag(r.left() + 1, r.top() + 1, p.fontMetrics().horizontalAdvance(text) + 4,
                            p.fontMetrics().height());
            p.fillRect(tag, QColor(0, 0, 0, 170));
            p.setPen(o.colour);
            p.drawText(tag, Qt::AlignCenter, text);
        }
        p.setPen(QPen(o.colour, o.emphasised ? 3 : 2, o.emphasised ? Qt::SolidLine : Qt::DashLine));
        for (const QRect& b : o.blocks) {
            const QRect tl = cellRect(b.top() * columns_ + b.left());
            const QRect br = cellRect(b.bottom() * columns_ + b.right());
            p.drawRect(QRect(tl.topLeft(), br.bottomRight()).adjusted(0, 0, -1, -1));
        }
    }
    p.setFont(font());

    if (hovered_ >= 0 && hovered_ != selected_) {
        p.setPen(QPen(QColor(255, 255, 255, 160), 1));
        p.drawRect(cellRect(hovered_).adjusted(0, 0, -1, -1));
    }
    if (selected_ >= 0) {
        p.setPen(QPen(QColor(255, 64, 64), 2));
        p.drawRect(cellRect(selected_).adjusted(1, 1, -1, -1));
    }
}

void GridView::mouseMoveEvent(QMouseEvent* event) {
    const int cell = cellAt(event->position().toPoint());
    if (cell == hovered_) return;
    hovered_ = cell;
    emit hovered(cell);
    update();
}

void GridView::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const int cell = cellAt(event->position().toPoint());
    if (cell >= 0) emit picked(cell);
}

void GridView::leaveEvent(QEvent*) {
    if (hovered_ < 0) return;
    hovered_ = -1;
    emit hovered(-1);
    update();
}

QSize GridView::sizeHint() const {
    return image_.isNull() ? QSize(256, 256) : image_.size() * 2;
}

QSize GridView::minimumSizeHint() const {
    return image_.isNull() ? QSize(64, 64) : image_.size();
}
