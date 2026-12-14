#pragma once

// Palette Editor: the project's library of named palettes (three colours each)
// and the shared backdrop, picked from the NES master palette.

#include "chr_windows.hpp"

#include <QDialog>
#include <QImage>

#include <array>
#include <string>
#include <utility>
#include <vector>

class GridView;
class QButtonGroup;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

class PaletteEditorDialog final : public QDialog {
    Q_OBJECT

public:
    // table: the current pattern table (Indexed8) for the preview; may be null.
    PaletteEditorDialog(const Palettes& palettes, const QImage& table, QWidget* parent = nullptr);

    const Palettes& palettes() const { return palettes_; }
    // Old name -> new name for every palette that came in and was renamed.
    std::vector<std::pair<std::string, std::string>> renames() const;

private:
    // Colour slots: 0 is the backdrop, 1-3 the selected palette's colours.
    static constexpr int kColourSlots = 4;

    void select(int index);
    void addPalette(const Palette& from);
    void removeSelected();
    void pickColour(int nesIndex);
    void refresh();
    std::uint8_t* colourSlot(int slot);
    std::string unusedName() const;
    QString problem() const;

    Palettes palettes_;
    std::vector<std::string> originals_;   // name each came in with; empty for new ones
    int selected_ = -1;
    QImage table_;

    QListWidget* list_ = nullptr;
    QPushButton* duplicate_ = nullptr;
    QPushButton* remove_ = nullptr;
    QLineEdit* name_ = nullptr;
    std::array<QPushButton*, kColourSlots> slots_{};
    QButtonGroup* group_ = nullptr;
    GridView* grid_ = nullptr;
    QLabel* hover_ = nullptr;
    QLabel* preview_ = nullptr;
    QLabel* problem_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;
};
