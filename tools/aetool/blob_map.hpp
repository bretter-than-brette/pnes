#pragma once

// The whole blob, 16 tiles across (a 1 KiB bank is 4 rows), with animated
// regions overlaid. Drag to draw a region: snaps to banks, Shift snaps to tiles.

#include "project.hpp"

#include <QImage>
#include <QWidget>

#include <vector>

class BlobMap final : public QWidget {
    Q_OBJECT

public:
    static constexpr int kZoom   = 3;
    static constexpr int kGutter = 72;   // bank labels

    explicit BlobMap(QWidget* parent = nullptr);

    void setBlob(const QImage& tiles);
    // playing: frame of the selected region the preview is showing, -1 for none.
    void setRegions(const std::vector<AnimatedRegion>* regions, int selected, int playing);
    QColor regionColour(int index) const;
    QSize sizeHint() const override;

signals:
    void regionDrawn(int lma, int size);
    void regionClicked(int index);   // -1 for empty space

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    int tileAt(QPoint pos) const;
    class QPainterPath tilesPath(int firstByte, int endByte) const;   // merged outline
    std::pair<int, int> dragRange() const;   // lma, size

    QImage tiles_;
    const std::vector<AnimatedRegion>* regions_ = nullptr;
    int selected_ = -1;
    int playing_ = -1;

    bool dragging_ = false;
    bool moved_ = false;
    bool tileSnap_ = false;
    QPoint pressPos_;
    int anchor_ = 0;
    int current_ = 0;
};
