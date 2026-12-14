#pragma once

// A tray of metatiles to paint with: big cells, each labelled with its id, the
// brush boxed in yellow. Lives in a scroll area.

#include <QImage>
#include <QWidget>

#include <vector>

class TrayView final : public QWidget {
    Q_OBJECT

public:
    static constexpr int kColumns = 5;
    static constexpr int kCell    = 48;   // 16px metatile at 3x
    static constexpr int kGap     = 6;

    explicit TrayView(QWidget* parent = nullptr);

    // tiles[i] is drawn to fill its cell, labels[i] on it.
    void setItems(std::vector<QImage> tiles, std::vector<QString> labels);
    void setSelected(int index);   // -1 for none
    void setEmptyText(const QString& text);

signals:
    void picked(int index);
    void hovered(int index);       // -1 off every cell

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    QSize sizeHint() const override;

private:
    QRect cellRect(int index) const;
    int indexAt(QPoint pos) const;

    std::vector<QImage> tiles_;
    std::vector<QString> labels_;
    int selected_ = -1;
    int hovered_ = -1;
    QString emptyText_;
};
