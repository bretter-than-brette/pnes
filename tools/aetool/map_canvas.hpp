#pragma once

// A level drawn at a whole-number zoom, with the two players' spawns on top.
// Left button paints, right erases; a spawn under the cursor is dragged
// instead, and the selected one nudges a pixel with the arrow keys.

#include "project.hpp"

#include <QImage>
#include <QWidget>

class MapCanvas final : public QWidget {
    Q_OBJECT

public:
    explicit MapCanvas(QWidget* parent = nullptr);

    void setMap(LevelMap* map);            // null for none
    QImage& image() { return image_; }     // the rendered level; call update() after changing it
    void setImage(const QImage& image);
    void setZoom(int zoom);
    int zoom() const { return zoom_; }
    int selectedSpawn() const { return selectedSpawn_; }
    void selectSpawn(int player);

signals:
    void paintCell(int x, int y, bool erase);
    void spawnMoved(int player);
    void spawnSelected(int player);              // -1 for none
    void hovered(int cellX, int cellY, int px, int py);   // -1s off the level
    void zoomRequested(int delta);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QPoint toLevel(QPointF pos) const;    // widget -> level pixels
    int spawnAt(QPoint levelPx) const;    // -1 for none
    void moveSpawn(int player, int x, int y);
    void paintAt(QPoint levelPx, bool erase);

    LevelMap* map_ = nullptr;
    QImage image_;
    int zoom_ = 2;

    int selectedSpawn_ = -1;
    int draggingSpawn_ = -1;
    QPoint grab_;                         // cursor offset inside the dragged spawn
    int paintButton_ = 0;                 // Qt::MouseButton held for painting, 0 for none
    QPoint lastCell_{-1, -1};
};
