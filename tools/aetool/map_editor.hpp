#pragma once

// The Map tab: pick a map, pick a brush from the static or dynamic tray, paint.

#include "autotile.hpp"
#include "chr_render.hpp"
#include "project.hpp"

#include <QWidget>

#include <array>
#include <vector>

class TrayView;
class MapCanvas;
class QCheckBox;
class QComboBox;
class QLabel;
class QScrollArea;
class QSpinBox;

class MapEditor final : public QWidget {
    Q_OBJECT

public:
    MapEditor(Project& project, const ChrBlob& blob, QWidget* parent = nullptr);

    // Re-reads maps, layouts and palettes from the project.
    void refresh();
    void selectMap(const std::string& name);
    std::string currentMap() const;   // "" for none
    // Advances animation; re-renders only when one of the map's windows steps.
    void tick(long vblank);

signals:
    void edited();
    void newMapRequested();
    void status(const QString& text);

private:
    LevelMap* map();
    const MetatileLayout* mapLayout() const;
    void rebuild();          // a different map: canvas, spawns, then rerender()
    void rerender();         // tables, trays and the whole map image, keeping selection
    void rebuildTrays();
    void pickBrush(Layer plane, int cell);
    void paintCell(int x, int y, bool erase);
    void syncSpawnFields();
    void drawCells(const std::vector<std::pair<int, int>>& cells);

    Project& project_;
    const ChrBlob& blob_;
    int map_ = -1;
    long vblank_ = 0;
    WindowOffsets offsets_{};
    MapTables tables_;

    // A tray entry: a metatile, or a rule set (set >= 0) that picks its own.
    struct TrayEntry {
        int id;
        int set = -1;
        bool operator==(const TrayEntry&) const = default;
    };
    QImage entryImage(const TrayEntry& e) const;
    QString entryName(const TrayEntry& e) const;

    Layer brushPlane_ = Layer::Static;
    TrayEntry brush_{0};
    std::vector<RuleSet> sets_;
    std::vector<TrayEntry> staticEntries_, dynamicEntries_;

    QComboBox* mapBox_ = nullptr;
    QSpinBox* zoom_ = nullptr;
    QCheckBox* layered_ = nullptr;
    QLabel* brushLabel_ = nullptr;
    QLabel* brushSwatch_ = nullptr;
    TrayView* staticTray_ = nullptr;
    TrayView* dynamicTray_ = nullptr;
    MapCanvas* canvas_ = nullptr;
    QScrollArea* scroll_ = nullptr;
    std::array<QSpinBox*, LevelMap::kPlayers> spawnX_{}, spawnY_{};
};
