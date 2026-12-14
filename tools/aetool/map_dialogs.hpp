#pragma once

// Resize and Rename for an existing map.

#include "project.hpp"

#include <QDialog>

#include <array>

class QButtonGroup;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QRadioButton;
class QSpinBox;
class QToolButton;

class ResizeMapDialog final : public QDialog {
    Q_OBJECT

public:
    ResizeMapDialog(const Project& project, const LevelMap& map, QWidget* parent = nullptr);

    // The map at its new size, cells moved and new ones filled (not yet retiled).
    LevelMap result() const;
    int shiftX() const;   // where old column 0 landed
    int shiftY() const;

private:
    void refresh();
    int anchorX() const { return anchor_ % 3; }
    int anchorY() const { return anchor_ / 3; }

    const Project& project_;
    const LevelMap& map_;
    int anchor_ = 3;   // middle-left: grow to the right

    QSpinBox* width_ = nullptr;
    QSpinBox* height_ = nullptr;
    std::array<QToolButton*, 9> anchors_{};
    QRadioButton* extend_ = nullptr;
    QRadioButton* fillWith_ = nullptr;
    QSpinBox* fill_ = nullptr;
    QLabel* change_ = nullptr;
    QLabel* exportInfo_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;
};

class RenameMapDialog final : public QDialog {
    Q_OBJECT

public:
    RenameMapDialog(const Project& project, const LevelMap& map, QWidget* parent = nullptr);

    std::string name() const;

private:
    void refresh();

    const Project& project_;
    const LevelMap& map_;
    QLineEdit* name_ = nullptr;
    QLabel* problem_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;
};
