#pragma once

// New Map: name, metatile layout, size and fill, held to what the pnes engine
// can load (see map_limits.hpp).

#include "project.hpp"

#include <QDialog>

class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QSpinBox;

class NewMapDialog final : public QDialog {
    Q_OBJECT

public:
    NewMapDialog(const Project& project, QWidget* parent = nullptr);

    // The map as set up, cells filled.
    LevelMap map() const;

private:
    void refresh();
    QString problem() const;

    const Project& project_;
    QLineEdit* name_ = nullptr;
    QComboBox* layout_ = nullptr;
    QSpinBox* width_ = nullptr;
    QSpinBox* height_ = nullptr;
    QSpinBox* fill_ = nullptr;
    QLabel* sizeInfo_ = nullptr;
    QProgressBar* bank_ = nullptr;
    QLabel* bankInfo_ = nullptr;
    QLabel* problem_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;
};
