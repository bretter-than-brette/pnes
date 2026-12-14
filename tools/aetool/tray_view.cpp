#include "tray_view.hpp"

#include <QMouseEvent>
#include <QPainter>

namespace {
constexpr int kStep = TrayView::kCell + TrayView::kGap;
}

TrayView::TrayView(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setFixedWidth(kColumns * kStep + kGap);
}

void TrayView::setItems(std::vector<QImage> tiles, std::vector<QString> labels) {
    tiles_ = std::move(tiles);
    labels_ = std::move(labels);
    if (selected_ >= static_cast<int>(labels_.size())) selected_ = -1;
    const int rows = std::max(1, (static_cast<int>(labels_.size()) + kColumns - 1) / kColumns);
    setFixedHeight(labels_.empty() ? 80 : rows * kStep + kGap);
    update();
}

void TrayView::setSelected(int index) {
    selected_ = index;
    update();
}

void TrayView::setEmptyText(const QString& text) {
    emptyText_ = text;
    update();
}

QRect TrayView::cellRect(int index) const {
    return {kGap + (index % kColumns) * kStep, kGap + (index / kColumns) * kStep, kCell, kCell};
}

int TrayView::indexAt(QPoint pos) const {
    for (int i = 0; i < static_cast<int>(labels_.size()); ++i)
        if (cellRect(i).adjusted(-kGap / 2, -kGap / 2, kGap / 2, kGap / 2).contains(pos)) return i;
    return -1;
}

void TrayView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(45, 45, 45));

    if (labels_.empty()) {
        p.setPen(QColor(170, 170, 170));
        p.drawText(rect().adjusted(8, 4, -8, -4), Qt::AlignCenter | Qt::TextWordWrap, emptyText_);
        return;
    }

    QFont small = font();
    small.setPointSizeF(small.pointSizeF() * 0.8);
    small.setBold(true);
    p.setFont(small);

    for (int i = 0; i < static_cast<int>(labels_.size()); ++i) {
        const QRect r = cellRect(i);
        if (i == selected_) p.fillRect(r.adjusted(-4, -4, 4, 4), QColor(255, 210, 0));
        p.drawImage(r, tiles_[i]);

        // The id, bottom-left, readable over any tile.
        const QString& label = labels_[i];
        const QRect tag(r.left(), r.bottom() - 13, p.fontMetrics().horizontalAdvance(label) + 6, 14);
        p.fillRect(tag, QColor(0, 0, 0, 190));
        p.setPen(i == selected_ ? QColor(255, 210, 0) : QColor(230, 230, 230));
        p.drawText(tag, Qt::AlignCenter, label);

        if (i == hovered_ && i != selected_) {
            p.setPen(QPen(Qt::white, 2));
            p.drawRect(r.adjusted(-2, -2, 1, 1));
        }
    }
}

void TrayView::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const int i = indexAt(event->position().toPoint());
    if (i >= 0) emit picked(i);
}

void TrayView::mouseMoveEvent(QMouseEvent* event) {
    const int i = indexAt(event->position().toPoint());
    if (i == hovered_) return;
    hovered_ = i;
    setCursor(i >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    emit hovered(i);
    update();
}

void TrayView::leaveEvent(QEvent*) {
    hovered_ = -1;
    emit hovered(-1);
    update();
}

QSize TrayView::sizeHint() const {
    return {width(), height()};
}
