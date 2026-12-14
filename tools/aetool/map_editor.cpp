#include "map_editor.hpp"

#include "tray_view.hpp"
#include "map_dialogs.hpp"
#include "map_canvas.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {

QString hex(int v) { return "$" + QString("%1").arg(v, 2, 16, QChar('0')).toUpper(); }

bool isBlank(const Metatile& mt) {
    return std::ranges::all_of(mt.tiles, [](std::uint8_t t) { return t == 0; });
}
}

MapEditor::MapEditor(Project& project, const ChrBlob& blob, QWidget* parent)
    : QWidget(parent), project_(project), blob_(blob) {
    // Top: which map, zoom, current brush.
    mapBox_ = new QComboBox(this);
    mapBox_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    connect(mapBox_, &QComboBox::currentIndexChanged, this, [this](int index) {
        map_ = index;
        rebuild();
    });
    auto* newMap = new QPushButton("New Map...", this);
    connect(newMap, &QPushButton::clicked, this, &MapEditor::newMapRequested);
    resize_ = new QPushButton("Resize...", this);
    connect(resize_, &QPushButton::clicked, this, &MapEditor::resizeMap);
    rename_ = new QPushButton("Rename...", this);
    connect(rename_, &QPushButton::clicked, this, &MapEditor::renameMap);
    zoom_ = new QSpinBox(this);
    zoom_->setRange(1, 8);
    zoom_->setValue(2);
    zoom_->setSuffix("x");
    layered_ = new QCheckBox("True multilayering", this);
    layered_->setChecked(true);
    layered_->setToolTip("Off: a dynamic metatile replaces the static one whole, as on the NES");
    connect(layered_, &QCheckBox::toggled, this, [this] { rerender(); });
    brushLabel_ = new QLabel(this);
    brushSwatch_ = new QLabel(this);
    brushSwatch_->setFixedSize(52, 52);
    brushSwatch_->setAlignment(Qt::AlignCenter);
    brushSwatch_->setStyleSheet("background: #2d2d2d; border: 2px solid #ffd200;");

    auto* top = new QHBoxLayout;
    top->addWidget(new QLabel("<b>Map</b>", this));
    top->addWidget(mapBox_);
    top->addWidget(newMap);
    top->addWidget(resize_);
    top->addWidget(rename_);
    top->addSpacing(16);
    top->addWidget(new QLabel("Zoom", this));
    top->addWidget(zoom_);
    top->addSpacing(16);
    top->addWidget(layered_);
    top->addSpacing(16);
    top->addWidget(brushSwatch_);
    top->addWidget(brushLabel_, 1);

    // Left: the two trays, then the spawns.
    staticTray_ = new TrayView(this);
    connect(staticTray_, &TrayView::picked, this, [this](int i) { pickBrush(Layer::Static, i); });
    dynamicTray_ = new TrayView(this);
    connect(dynamicTray_, &TrayView::picked, this, [this](int i) { pickBrush(Layer::Dynamic, i); });
    auto hoverTray = [this](const std::vector<TrayEntry>& entries, int i) {
        if (i >= 0 && i < static_cast<int>(entries.size())) emit status(entryName(entries[i]));
    };
    connect(staticTray_, &TrayView::hovered, this, [this, hoverTray](int i) { hoverTray(staticEntries_, i); });
    connect(dynamicTray_, &TrayView::hovered, this, [this, hoverTray](int i) { hoverTray(dynamicEntries_, i); });

    auto trayBox = [this](const QString& title, TrayView* tray) {
        auto* box = new QGroupBox(title, this);
        auto* scroll = new QScrollArea(box);
        scroll->setWidget(tray);
        scroll->setWidgetResizable(false);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setFixedWidth(tray->width() + 18);
        scroll->setStyleSheet("QScrollArea { background: #2d2d2d; border: none; }");
        (new QVBoxLayout(box))->addWidget(scroll);
        return box;
    };
    auto* staticBox = trayBox("Static draw: click a tile to paint with it", staticTray_);
    auto* dynamicBox = trayBox("Dynamic draw: click a tile to paint with it", dynamicTray_);

    auto* spawnBox = new QGroupBox("Spawns (level pixels, sprite top-left)", this);
    auto* spawnGrid = new QGridLayout(spawnBox);
    for (int i = 0; i < LevelMap::kPlayers; ++i) {
        spawnX_[i] = new QSpinBox(spawnBox);
        spawnY_[i] = new QSpinBox(spawnBox);
        for (QSpinBox* spin : {spawnX_[i], spawnY_[i]}) {
            spin->setRange(0, 65535);
            connect(spin, &QSpinBox::valueChanged, this, [this, i] {
                LevelMap* m = map();
                if (!m) return;
                m->spawns[i] = {spawnX_[i]->value(), spawnY_[i]->value()};
                m->ensureSpawns();   // clamps inside the level
                syncSpawnFields();
                canvas_->update();
                emit edited();
            });
        }
        spawnGrid->addWidget(new QLabel(QString("P%1").arg(i + 1), spawnBox), i, 0);
        spawnGrid->addWidget(new QLabel("x", spawnBox), i, 1);
        spawnGrid->addWidget(spawnX_[i], i, 2);
        spawnGrid->addWidget(new QLabel("y", spawnBox), i, 3);
        spawnGrid->addWidget(spawnY_[i], i, 4);
    }

    auto* hint = new QLabel("Left-click paints the brush's plane; Shift+left erases it (static to $00, "
                            "dynamic to none). Right-drag copies a rectangle as a pattern to stamp with; Esc "
                            "drops it. Drag P1/P2 to move a spawn; arrow keys nudge the selected one a pixel, "
                            "Shift a metatile. Ctrl+wheel zooms.", this);
    hint->setWordWrap(true);
    hint->setStyleSheet("color: #888;");

    auto* left = new QVBoxLayout;
    left->addWidget(staticBox, 3);
    left->addWidget(dynamicBox, 2);
    left->addWidget(spawnBox);
    left->addWidget(hint);
    auto* leftPanel = new QWidget(this);
    leftPanel->setLayout(left);
    leftPanel->setFixedWidth(TrayView::kColumns * (TrayView::kCell + TrayView::kGap) + 60);

    // Centre: the level.
    canvas_ = new MapCanvas(this);
    connect(canvas_, &MapCanvas::paintCell, this, &MapEditor::paintCell);
    connect(canvas_, &MapCanvas::patternPicked, this, &MapEditor::pickPattern);
    connect(canvas_, &MapCanvas::stampDropped, this, &MapEditor::dropPattern);
    connect(canvas_, &MapCanvas::spawnMoved, this, [this] {
        syncSpawnFields();
        emit edited();
    });
    connect(canvas_, &MapCanvas::zoomRequested, this, [this](int d) { zoom_->setValue(zoom_->value() + d); });
    connect(canvas_, &MapCanvas::hovered, this, [this](int cx, int cy, int px, int py) {
        LevelMap* m = map();
        if (!m || cx < 0) {
            emit status({});
            return;
        }
        const std::size_t i = m->index(cx, cy);
        const int d = m->dynamicCells[i];
        emit status(QString("Cell (%1, %2)   static %3   dynamic %4   pixel (%5, %6)")
                        .arg(cx).arg(cy).arg(hex(m->staticCells[i]), d ? hex(d) : QString("none"))
                        .arg(px).arg(py));
    });
    connect(zoom_, &QSpinBox::valueChanged, canvas_, &MapCanvas::setZoom);

    scroll_ = new QScrollArea(this);
    scroll_->setWidget(canvas_);
    scroll_->setAlignment(Qt::AlignCenter);
    scroll_->setBackgroundRole(QPalette::Dark);

    auto* columns = new QHBoxLayout;
    columns->addWidget(leftPanel);
    columns->addWidget(scroll_, 1);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addLayout(columns, 1);

    refresh();
}

LevelMap* MapEditor::map() {
    return map_ >= 0 && map_ < static_cast<int>(project_.maps.size()) ? &project_.maps[map_] : nullptr;
}

const MetatileLayout* MapEditor::mapLayout() const {
    if (map_ < 0 || map_ >= static_cast<int>(project_.maps.size())) return nullptr;
    const int i = project_.layoutIndex(project_.maps[map_].layout);
    return i >= 0 ? &project_.layouts[i] : nullptr;
}

void MapEditor::refresh() {
    const std::string current = map() ? map()->name : std::string();
    {
        const QSignalBlocker block(mapBox_);
        mapBox_->clear();
        for (const LevelMap& m : project_.maps)
            mapBox_->addItem(QString("%1  (%2 x %3)").arg(QString::fromStdString(m.name)).arg(m.width).arg(m.height));
        const int keep = project_.mapIndex(current);
        map_ = keep >= 0 ? keep : (project_.maps.empty() ? -1 : 0);
        mapBox_->setCurrentIndex(map_);
    }
    rebuild();
}

std::string MapEditor::currentMap() const {
    return map_ >= 0 && map_ < static_cast<int>(project_.maps.size()) ? project_.maps[map_].name : std::string();
}

void MapEditor::selectMap(const std::string& name) {
    refresh();
    const int i = project_.mapIndex(name);
    if (i >= 0) mapBox_->setCurrentIndex(i);
}

void MapEditor::resizeMap() {
    LevelMap* m = map();
    if (!m) return;
    ResizeMapDialog dialog(project_, *m, this);
    if (dialog.exec() != QDialog::Accepted) return;
    const int oldW = m->width, oldH = m->height;
    *m = dialog.result();
    if (const MetatileLayout* layout = mapLayout())
        retileAfterResize(*m, ruleSets(*layout), dialog.shiftX(), dialog.shiftY(), oldW, oldH);
    refresh();
    emit edited();
    emit status(QString("Resized %1 from %2 x %3 to %4 x %5")
                    .arg(QString::fromStdString(m->name)).arg(oldW).arg(oldH).arg(m->width).arg(m->height));
}

void MapEditor::renameMap() {
    LevelMap* m = map();
    if (!m) return;
    RenameMapDialog dialog(project_, *m, this);
    if (dialog.exec() != QDialog::Accepted) return;
    const QString from = QString::fromStdString(m->name);
    m->name = dialog.name();
    refresh();
    emit edited();
    emit status(QString("Renamed %1 to %2").arg(from, QString::fromStdString(m->name)));
}

void MapEditor::rebuild() {
    pattern_ = {};   // ids belong to the map's layout
    canvas_->setStamp({}, {});
    resize_->setEnabled(map());
    rename_->setEnabled(map());
    canvas_->setMap(map());
    syncSpawnFields();
    rerender();
}

void MapEditor::rerender() {
    LevelMap* m = map();
    const MetatileLayout* layout = mapLayout();
    if (!m || !layout || blob_.empty()) {
        staticTray_->setItems({}, {});
        dynamicTray_->setItems({}, {});
        staticTray_->setEmptyText({});
        dynamicTray_->setEmptyText({});
        brushSwatch_->setPixmap({});
        brushLabel_->setText(!m ? "Create a map to start" : !layout ? "This map's layout is missing" : "Load a CHR blob");
        return;
    }

    offsets_ = project_.windowOffsets(layout->windows, vblank_);
    const QImage table = renderPatternTable(blob_, offsets_);
    tables_.opaque = paletteTables(table, project_.palettes, layout->palettes);
    tables_.overlay = overlayTables(tables_.opaque);
    tables_.layered = layered_->isChecked();
    sets_ = ruleSets(*layout);
    canvas_->setImage(renderMap(*m, layout->metatiles, tables_));
    canvas_->setZoom(zoom_->value());
    rebuildTrays();
}

// Each tray: its plane's rule sets first (they pick their own metatile), then
// metatiles. Static: $00 and every used static metatile. Dynamic: every
// metatile tagged Dynamic but $00, which the dynamic plane reads as "none".
void MapEditor::rebuildTrays() {
    const MetatileLayout* layout = mapLayout();
    staticEntries_.clear();
    dynamicEntries_.clear();
    for (int i = 0; i < static_cast<int>(sets_.size()); ++i)
        (sets_[i].plane == Layer::Static ? staticEntries_ : dynamicEntries_).push_back({sets_[i].fillId(), i});
    staticEntries_.push_back({0});
    for (int id = 1; id < static_cast<int>(layout->metatiles.size()); ++id) {
        const Metatile& mt = layout->metatiles[id];
        if (mt.layer == Layer::Dynamic) dynamicEntries_.push_back({id});
        else if (!isBlank(mt)) staticEntries_.push_back({id});
    }

    auto fill = [&](TrayView* tray, const std::vector<TrayEntry>& entries) {
        std::vector<QImage> tiles;
        std::vector<QString> labels;
        for (const TrayEntry& e : entries) {
            tiles.push_back(entryImage(e));
            labels.push_back(e.set >= 0 ? QString("AUTO") : QString("%1").arg(e.id, 2, 16, QChar('0')).toUpper());
        }
        tray->setItems(std::move(tiles), std::move(labels));
    };
    fill(staticTray_, staticEntries_);
    fill(dynamicTray_, dynamicEntries_);
    dynamicTray_->setEmptyText("Nothing to draw yet: tag metatiles Dynamic on the Metatiles tab "
                               "(Layer, under the editor).");

    // Keep the brush if its tray still holds it.
    std::vector<TrayEntry>& entries = brushPlane_ == Layer::Static ? staticEntries_ : dynamicEntries_;
    if (std::ranges::find(entries, brush_) == entries.end()) {
        brushPlane_ = Layer::Static;
        brush_ = {0};
    }
    const auto pos = [](const std::vector<TrayEntry>& v, const TrayEntry& e) {
        const auto i = std::ranges::find(v, e);
        return i == v.end() ? -1 : static_cast<int>(i - v.begin());
    };
    const bool tray = !pattern_.w;
    staticTray_->setSelected(tray && brushPlane_ == Layer::Static ? pos(staticEntries_, brush_) : -1);
    dynamicTray_->setSelected(tray && brushPlane_ == Layer::Dynamic ? pos(dynamicEntries_, brush_) : -1);
    showBrush();
}

void MapEditor::showBrush() {
    if (pattern_.w) {
        brushLabel_->setText(QString("<b>Brush</b>: a %1 x %2 pattern, both planes. Click or drag to stamp it; "
                                     "Esc or a tray tile to go back.").arg(pattern_.w).arg(pattern_.h));
        brushSwatch_->setPixmap(QPixmap::fromImage(
            pattern_.ghost.scaled(48, 48, Qt::KeepAspectRatio, Qt::FastTransformation)));
        return;
    }
    brushLabel_->setText(QString("<b>Brush</b>: %1 on the <b>%2</b> plane")
                             .arg(entryName(brush_), brushPlane_ == Layer::Static ? "static" : "dynamic"));
    brushSwatch_->setPixmap(QPixmap::fromImage(entryImage(brush_).scaled(48, 48)));
}

void MapEditor::pickPattern(QRect cells) {
    const LevelMap* m = map();
    if (!m || canvas_->image().isNull()) return;
    pattern_ = {cells.width(), cells.height()};
    for (int y = cells.top(); y <= cells.bottom(); ++y)
        for (int x = cells.left(); x <= cells.right(); ++x) {
            pattern_.st.push_back(m->staticCells[m->index(x, y)]);
            pattern_.dy.push_back(m->dynamicCells[m->index(x, y)]);
        }
    pattern_.ghost = canvas_->image().copy(cells.x() * 16, cells.y() * 16, cells.width() * 16, cells.height() * 16);
    canvas_->setStamp(pattern_.ghost, cells.size());
    staticTray_->setSelected(-1);
    dynamicTray_->setSelected(-1);
    showBrush();
    emit status(QString("Copied %1 x %2 from (%3, %4)").arg(cells.width()).arg(cells.height())
                    .arg(cells.x()).arg(cells.y()));
}

void MapEditor::dropPattern() {
    if (!pattern_.w) return;
    pattern_ = {};
    canvas_->setStamp({}, {});
    rebuildTrays();
}

// Top-left at (x, y), the ghost's spot, every cell a drag crosses; the newest
// stamp wins. Only the pattern's own cells change, exactly as copied.
void MapEditor::stampAt(int x, int y) {
    LevelMap* m = map();
    const QPoint origin(x, y);

    std::vector<std::pair<int, int>> cells;
    for (int py = 0; py < pattern_.h; ++py)
        for (int px = 0; px < pattern_.w; ++px) {
            const int cx = origin.x() + px, cy = origin.y() + py;
            if (cx < 0 || cy < 0 || cx >= m->width || cy >= m->height) continue;
            m->staticCells[m->index(cx, cy)] = pattern_.st[py * pattern_.w + px];
            m->dynamicCells[m->index(cx, cy)] = pattern_.dy[py * pattern_.w + px];
            cells.emplace_back(cx, cy);
        }
    drawCells(cells);
    emit edited();
}

// A metatile at 16x16, or a rule set as its first 3x3 cells: 48x48, a whole cell.
QImage MapEditor::entryImage(const TrayEntry& e) const {
    const MetatileLayout* layout = mapLayout();
    if (e.set < 0) return renderMetatile(tables_.opaque, layout->metatiles[e.id]);
    QImage img(48, 48, QImage::Format_RGB32);
    QPainter p(&img);
    for (int i = 0; i < 9 && i < static_cast<int>(sets_[e.set].ids.size()); ++i)
        drawMetatileAt(p, tables_.opaque, layout->metatiles[sets_[e.set].ids[i]], (i % 3) * 16, (i / 3) * 16);
    return img;
}

QString MapEditor::entryName(const TrayEntry& e) const {
    if (e.set < 0) return "metatile " + hex(e.id);
    const RulePlacement& r = mapLayout()->rules[sets_[e.set].placement];
    return QString("%1 at %2 (auto: picks edges from its neighbours)")
        .arg(QString::fromStdString(r.type), hex(r.row * 16 + r.column));
}

void MapEditor::pickBrush(Layer plane, int index) {
    const std::vector<TrayEntry>& entries = plane == Layer::Static ? staticEntries_ : dynamicEntries_;
    if (index < 0 || index >= static_cast<int>(entries.size())) return;
    brushPlane_ = plane;
    brush_ = entries[index];
    pattern_ = {};
    canvas_->setStamp({}, {});
    rebuildTrays();
}

// A rule brush lays its fill metatile, then it and every set member around it
// re-pick from their neighbours; any other paint re-picks just the neighbours.
void MapEditor::paintCell(int x, int y, bool erase) {
    LevelMap* m = map();
    const MetatileLayout* layout = mapLayout();
    if (!m || !layout || blob_.empty()) return;
    if (pattern_.w && !erase) {
        stampAt(x, y);
        return;
    }
    const bool rule = brush_.set >= 0 && brush_.set < static_cast<int>(sets_.size());
    std::vector<std::uint8_t>& plane = brushPlane_ == Layer::Static ? m->staticCells : m->dynamicCells;
    const std::uint8_t value = erase ? 0 : static_cast<std::uint8_t>(rule ? sets_[brush_.set].fillId() : brush_.id);

    std::uint8_t& cell = plane[m->index(x, y)];
    std::vector<std::pair<int, int>> changed;
    if (cell != value) {
        cell = value;
        changed.emplace_back(x, y);
    }
    if (changed.empty() && !rule) return;
    // Only the AUTO terrain brush touches neighbours; anything else paints exactly its cell.
    if (rule && !erase)
        for (const auto& c : retileAround(*m, brushPlane_, sets_, x, y, true)) changed.push_back(c);
    if (changed.empty()) return;
    drawCells(changed);
    emit edited();
}

void MapEditor::drawCells(const std::vector<std::pair<int, int>>& cells) {
    const LevelMap* m = map();
    const MetatileLayout* layout = mapLayout();
    const int z = canvas_->zoom();
    for (const auto& [cx, cy] : cells) {
        renderMapCell(canvas_->image(), *m, layout->metatiles, tables_, cx, cy);
        canvas_->update(cx * 16 * z, cy * 16 * z, 16 * z, 16 * z);
    }
}

void MapEditor::syncSpawnFields() {
    LevelMap* m = map();
    for (int i = 0; i < LevelMap::kPlayers; ++i) {
        const QSignalBlocker bx(spawnX_[i]), by(spawnY_[i]);
        spawnX_[i]->setEnabled(m);
        spawnY_[i]->setEnabled(m);
        if (!m) continue;
        spawnX_[i]->setMaximum(m->width * 16 - LevelMap::kSpritePx);
        spawnY_[i]->setMaximum(m->height * 16 - LevelMap::kSpritePx);
        spawnX_[i]->setValue(m->spawns[i].x);
        spawnY_[i]->setValue(m->spawns[i].y);
    }
}

void MapEditor::tick(long vblank) {
    vblank_ = vblank;
    const MetatileLayout* layout = mapLayout();
    if (!layout || blob_.empty() || !isVisible()) return;
    if (project_.windowOffsets(layout->windows, vblank_) != offsets_) rerender();
}
