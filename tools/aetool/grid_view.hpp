#pragma once

// An image split into equal cells, scaled by whole steps to fill the widget.
// Hover and click report the cell index; one cell can be shown as selected.

#include <QImage>
#include <QStringList>
#include <QWidget>

#include <utility>
#include <vector>

// Tracing paper over the grid: a wash, an outline per block, a label per cell.
struct GridOverlay {
    QColor colour;
    bool emphasised = false;
    std::vector<QRect> blocks;                  // in cells
    std::vector<std::pair<int, QString>> labels;   // cell index, text
};

class GridView final : public QWidget {
    Q_OBJECT

public:
    explicit GridView(QWidget* parent = nullptr);

    void setImage(const QImage& image, int columns, int rows);
    void setSelected(int cell);
    void setEmptyText(const QString& text);
    // Heavier line every rowsPerBand rows, labels drawn at each band's top-left.
    void setBands(int rowsPerBand, const QStringList& labels);
    void setOverlays(std::vector<GridOverlay> overlays);

signals:
    void hovered(int cell);   // -1 when off the grid
    void picked(int cell);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

private:
    QRect gridRect() const;
    QRect cellRect(int cell) const;
    int cellAt(QPoint pos) const;

    QImage image_;
    int columns_ = 1;
    int rows_ = 1;
    int selected_ = -1;
    int hovered_ = -1;
    int bandRows_ = 0;
    QStringList bandLabels_;
    QString emptyText_;
    std::vector<GridOverlay> overlays_;
};
