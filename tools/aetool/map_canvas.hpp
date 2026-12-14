#pragma once

// A level drawn at a whole-number zoom, with the two players' spawns on top.
// Left button paints (Shift: erases); right-drag picks a rectangle as a
// pattern, shown as a ghost under the cursor while it's the brush. A spawn
// under the cursor is dragged instead, and the selected one nudges a pixel
// with the arrow keys.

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
    // The pattern brush's look and size in cells; a null image for none.
    void setStamp(const QImage& ghost, QSize cells);

signals:
    void strokeStarted(int x, int y);            // a left press, before its first paintCell
    void paintCell(int x, int y, bool erase);
    void patternPicked(QRect cells);             // right-drag let go
    void stampDropped();                         // Esc with a pattern brush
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
    QPoint cellAt(QPoint levelPx) const;   // clamped into the level
    QRect stampRect() const;               // widget pixels; empty for none
    QRect selectionRect() const;           // widget pixels; empty unless picking
    QRect pickCells() const;               // the right-drag's cells

    LevelMap* map_ = nullptr;
    QImage image_;
    int zoom_ = 2;

    int selectedSpawn_ = -1;
    int draggingSpawn_ = -1;
    QPoint grab_;                         // cursor offset inside the dragged spawn
    int paintButton_ = 0;                 // Qt::MouseButton held for painting, 0 for none
    bool erasing_ = false;
    QPoint lastCell_;
    bool hasLast_ = false;                // lastCell_ holds this stroke's previous cell
    QPoint hoverCell_{-1, -1};

    bool picking_ = false;                // right-drag in progress
    QPoint pickFrom_, pickTo_;            // cells
    QImage stamp_;
    QSize stampCells_;
};
