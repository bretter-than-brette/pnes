#pragma once

#include "chr_blob.hpp"
#include "chr_windows.hpp"
#include "chr_render.hpp"
#include "project.hpp"

#include <QImage>
#include <QMainWindow>
#include <QString>

#include <array>
#include <optional>

class GridView;
class MapEditor;
class QTabWidget;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QListWidget;
class QLabel;
class QPushButton;

class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);

    bool openProject(const QString& path);
    bool openBlob(const QString& path, bool fromProject = false);
    void markDirty();

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void newProject();
    void openProjectDialog();
    bool saveProject();
    bool saveProjectAs();
    void openBlobDialog();
    void openAnimatedRegions();
    void openPaletteEditor();
    void openMetatileLayouts();
    void newMap();
    void exportLevels();
    void copyMetatile();
    void pasteMetatile();

private:
    void buildMenus();
    QWidget* buildWindowsPanel();
    QWidget* buildEditorPanel();
    bool writeProject(const QString& path);
    void syncBankBoxes();
    bool confirmDiscard();
    void setCurrentFile(const QString& path);
    void updateTitle();

    void setWindowSource(int window, int comboIndex);
    void tickAnimation();
    void rebuildTable();
    void refreshMetatiles();
    void assignTile(int tileId);
    void selectMetatile(int id);
    void selectCorner(int corner);
    void setMetatilePalette(int palette);
    void setMetatileCollision(int collision);
    void setMetatileLayer(int layer);
    void syncPaletteSlots();
    void setSlotPalette(int slot, int comboIndex);
    void syncLayoutBox();
    void switchLayout(const std::string& name);
    void syncSession();   // everything shown for the active layout
    QWidget* buildRulesBox(QWidget* parent);
    void addRule();
    void removeRule();
    void refreshRules();  // list, overlay, and options when the selection changed
    void refreshRuleOverlay();
    void rebuildRuleOptions();

    // The layout open in the editor.
    MetatileLayout& layout() { return project_.layouts[std::max(0, project_.layoutIndex(project_.activeLayout))]; }
    const MetatileLayout& layout() const {
        return project_.layouts[std::max(0, project_.layoutIndex(project_.activeLayout))];
    }

    QString describeTile(int tileId) const;
    QString describeMetatile(int id) const;

    ChrBlob blob_;
    Project project_;           // blob path, layouts, palettes, animated regions
    QImage table_;              // the windowed pattern table, 128x128, colour indices
    PaletteTables tables_;      // table_ in each level palette
    std::optional<Metatile> clipboard_;
    long vblank_ = 0;           // animation clock, 60 Hz
    WindowOffsets offsets_{};   // where each window currently starts in the blob
    int metatile_ = 0;          // being edited
    int corner_ = 0;            // next corner a picked tile lands in

    QTabWidget* tabs_ = nullptr;
    MapEditor* mapEditor_ = nullptr;
    QComboBox* layoutBox_ = nullptr;
    std::array<QComboBox*, ChrWindows::kCount> bankBoxes_{};
    GridView* sheetView_ = nullptr;
    GridView* metatileView_ = nullptr;
    GridView* editorView_ = nullptr;
    QLabel* editorTitle_ = nullptr;
    QLabel* editorTiles_ = nullptr;
    QButtonGroup* paletteButtons_ = nullptr;
    QComboBox* collisionBox_ = nullptr;
    QComboBox* ruleType_ = nullptr;
    QListWidget* ruleList_ = nullptr;
    QPushButton* placeRule_ = nullptr;
    QPushButton* removeRule_ = nullptr;
    QCheckBox* showRules_ = nullptr;
    QWidget* ruleOptions_ = nullptr;   // the selected rule's children, rebuilt per selection
    int ruleOptionsFor_ = -2;
    QComboBox* layerBox_ = nullptr;
    std::array<QComboBox*, Palettes::kSlots> slotBoxes_{};
    QLabel* statusLabel_ = nullptr;
    QLabel* hoverLabel_ = nullptr;
    QString currentFile_;
    bool dirty_ = false;
};
