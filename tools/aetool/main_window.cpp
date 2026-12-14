#include "main_window.hpp"

#include "export_dialog.hpp"

#include "chr_render.hpp"
#include "grid_view.hpp"
#include "animated_regions.hpp"
#include "metatile_layouts.hpp"
#include "map_editor.hpp"
#include "new_map.hpp"
#include "palette_editor.hpp"
#include "rules.hpp"

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QListWidget>
#include <QPushButton>
#include <QComboBox>
#include <QCloseEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace {
constexpr auto kProjectFilter = "Area editor projects (*.aet);;All files (*)";
constexpr auto kBlobFilter = "CHR blobs (*.bin *.chr);;All files (*)";
}

namespace {
constexpr const char* kCornerNames[4] = {"Top-left", "Top-right", "Bottom-left", "Bottom-right"};

QString hex(int v, int digits = 2);

// "   smart_terrain_edges: top edge" for each rule covering id.
QString ruleRoles(const MetatileLayout& layout, int id) {
    QString out;
    for (const RulePlacement& r : layout.rules)
        if (const RuleDef* def = findRule(r.type)) {
            if (const RuleCell* c = ruleCellAt(*def, r.column, r.row, id))
                out += QString("   %1: %2").arg(QString::fromStdString(r.type), c->about);
            for (const RuleChild& c : r.children) {
                const int x = id % 16 - (r.column + c.dx), y = id / 16 - (r.row + c.dy);
                if (x >= 0 && y >= 0 && x < c.width && y < c.height)
                    out += QString("   %1: %2 (%3, %4)").arg(QString::fromStdString(r.type),
                                                             QString::fromStdString(c.kind)).arg(x).arg(y);
            }
        }
    return out;
}

QString hex(int v, int digits) { return "$" + QString("%1").arg(v, digits, 16, QChar('0')).toUpper(); }
}

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    sheetView_ = new GridView(this);
    sheetView_->setEmptyText("No CHR blob loaded\nFile \u2192 Open CHR Blob...");
    connect(sheetView_, &GridView::picked, this, &MainWindow::assignTile);
    connect(sheetView_, &GridView::hovered, this,
            [this](int id) { hoverLabel_->setText(describeTile(id)); });

    metatileView_ = new GridView(this);
    metatileView_->setEmptyText("Metatiles appear once a CHR blob is loaded");
    connect(metatileView_, &GridView::picked, this, &MainWindow::selectMetatile);
    connect(metatileView_, &GridView::hovered, this,
            [this](int id) { hoverLabel_->setText(describeMetatile(id)); });

    editorView_ = new GridView(this);
    connect(editorView_, &GridView::picked, this, &MainWindow::selectCorner);
    connect(editorView_, &GridView::hovered, this, [this](int corner) {
        hoverLabel_->setText(corner < 0 ? QString() : QString("%1: %2").arg(
            kCornerNames[corner], describeTile(layout().metatiles[metatile_].tiles[corner])));
    });

    auto* split = new QSplitter(Qt::Horizontal, this);
    split->addWidget(buildWindowsPanel());
    split->addWidget(metatileView_);
    split->addWidget(buildEditorPanel());
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 2);
    split->setStretchFactor(2, 0);

    mapEditor_ = new MapEditor(project_, blob_, this);
    connect(mapEditor_, &MapEditor::edited, this, &MainWindow::markDirty);
    connect(mapEditor_, &MapEditor::newMapRequested, this, &MainWindow::newMap);

    tabs_ = new QTabWidget(this);
    tabs_->addTab(split, "Metatiles");
    tabs_->addTab(mapEditor_, "Map");
    // The map draws from layouts edited on the other tab, so catch up on arrival.
    connect(tabs_, &QTabWidget::currentChanged, this, [this](int index) {
        if (tabs_->widget(index) == mapEditor_) mapEditor_->refresh();
    });
    setCentralWidget(tabs_);

    statusLabel_ = new QLabel(this);
    statusBar()->addWidget(statusLabel_, 1);
    hoverLabel_ = new QLabel(this);
    statusBar()->addPermanentWidget(hoverLabel_);
    connect(mapEditor_, &MapEditor::status, hoverLabel_, &QLabel::setText);

    buildMenus();
    updateTitle();
    syncLayoutBox();
    syncPaletteSlots();
    refreshMetatiles();
    refreshRules();

    // Drives every window showing an animated region.
    auto* timer = new QTimer(this);
    timer->setTimerType(Qt::PreciseTimer);
    connect(timer, &QTimer::timeout, this, &MainWindow::tickAnimation);
    timer->start(1000 / 60);
}

QWidget* MainWindow::buildWindowsPanel() {
    auto* panel = new QWidget(this);
    auto* col = new QVBoxLayout(panel);

    // Which layout the editor is working on.
    auto* layoutRow = new QHBoxLayout;
    layoutRow->addWidget(new QLabel("<b>Layout</b>", panel));
    layoutBox_ = new QComboBox(panel);
    layoutBox_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    connect(layoutBox_, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index >= 0) switchLayout(layoutBox_->itemText(index).toStdString());
    });
    auto* manage = new QPushButton("Manage...", panel);
    connect(manage, &QPushButton::clicked, this, &MainWindow::openMetatileLayouts);
    layoutRow->addWidget(layoutBox_, 1);
    layoutRow->addWidget(manage);
    col->addLayout(layoutRow);

    auto* box = new QGroupBox("CHR windows (1 KiB each): a bank, or an animated region", panel);
    auto* form = new QFormLayout(box);
    for (int w = 0; w < ChrWindows::kCount; ++w) {
        auto* combo = new QComboBox(box);
        combo->setEnabled(false);
        connect(combo, &QComboBox::currentIndexChanged, this,
                [this, w](int index) { setWindowSource(w, index); });
        form->addRow(QString("W%1  PPU %2").arg(w).arg(hex(w * ChrBlob::kBankBytes, 4)), combo);
        bankBoxes_[w] = combo;
    }
    col->addWidget(box);
    col->addWidget(sheetView_, 1);
    return panel;
}

QWidget* MainWindow::buildEditorPanel() {
    auto* panel = new QWidget(this);
    auto* col = new QVBoxLayout(panel);
    editorTitle_ = new QLabel(panel);
    editorTiles_ = new QLabel(panel);
    editorTiles_->setTextFormat(Qt::RichText);
    editorView_->setMinimumSize(160, 160);
    col->addWidget(editorTitle_);
    col->addWidget(editorView_);
    col->addWidget(editorTiles_);

    // The session's three palettes, chosen from the library. Clicking a slot
    // puts the selected metatile on it.
    auto* palettes = new QGroupBox("Layout palettes", panel);
    auto* paletteGrid = new QGridLayout(palettes);
    paletteButtons_ = new QButtonGroup(this);
    paletteButtons_->setExclusive(true);
    for (int s = 0; s < Palettes::kSlots; ++s) {
        auto* button = new QPushButton(QString("Slot %1").arg(s), palettes);
        button->setCheckable(true);
        button->setIconSize(QSize(64, 16));
        button->setToolTip("Draw the selected metatile with this slot's palette");
        paletteButtons_->addButton(button, s);
        auto* combo = new QComboBox(palettes);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        connect(combo, &QComboBox::currentIndexChanged, this,
                [this, s](int index) { setSlotPalette(s, index); });
        slotBoxes_[s] = combo;
        paletteGrid->addWidget(button, s, 0);
        paletteGrid->addWidget(combo, s, 1);
    }
    connect(paletteButtons_, &QButtonGroup::idClicked, this, &MainWindow::setMetatilePalette);
    col->addWidget(palettes);

    auto* collisionRow = new QHBoxLayout;
    collisionRow->addWidget(new QLabel("Collision", panel));
    collisionBox_ = new QComboBox(panel);
    for (const char* name : kCollisionNames) {
        QString label = name;
        label[0] = label[0].toUpper();
        collisionBox_->addItem(label);
    }
    connect(collisionBox_, &QComboBox::currentIndexChanged, this, &MainWindow::setMetatileCollision);
    collisionRow->addWidget(collisionBox_, 1);
    col->addLayout(collisionRow);

    auto* layerRow = new QHBoxLayout;
    layerRow->addWidget(new QLabel("Layer", panel));
    layerBox_ = new QComboBox(panel);
    for (const char* name : kLayerNames) {
        QString label = name;
        label[0] = label[0].toUpper();
        layerBox_->addItem(label);
    }
    connect(layerBox_, &QComboBox::currentIndexChanged, this, &MainWindow::setMetatileLayer);
    layerRow->addWidget(layerBox_, 1);
    col->addLayout(layerRow);
    col->addWidget(buildRulesBox(panel));
    col->addWidget(new QLabel("Click a corner to target it, then a tile\non the left to place it. "
                              "The target\nmoves on to the next corner.", panel));
    col->addStretch(1);
    return panel;
}

// Rules: tracing paper laid over the metatile grid.
QWidget* MainWindow::buildRulesBox(QWidget* parent) {
    auto* box = new QGroupBox("Rules (tracing paper)", parent);
    auto* col = new QVBoxLayout(box);

    auto* addRow = new QHBoxLayout;
    ruleType_ = new QComboBox(box);
    for (const RuleDef& r : kRules) ruleType_->addItem(QString::fromUtf8(r.name.data(), r.name.size()));
    auto* add = new QPushButton("Add", box);
    connect(add, &QPushButton::clicked, this, &MainWindow::addRule);
    addRow->addWidget(ruleType_, 1);
    addRow->addWidget(add);
    col->addLayout(addRow);

    ruleList_ = new QListWidget(box);
    ruleList_->setMaximumHeight(80);
    connect(ruleList_, &QListWidget::currentRowChanged, this, [this] {
        placeRule_->setChecked(false);
        refreshRules();
    });
    col->addWidget(ruleList_);

    auto* buttons = new QHBoxLayout;
    placeRule_ = new QPushButton("Place...", box);
    placeRule_->setCheckable(true);
    placeRule_->setToolTip("Then click the metatile for the rule's top-left");
    connect(placeRule_, &QPushButton::toggled, this, [this](bool on) {
        statusLabel_->setText(on ? "Click a metatile to put the rule's top-left there" : QString());
    });
    removeRule_ = new QPushButton("Remove", box);
    connect(removeRule_, &QPushButton::clicked, this, &MainWindow::removeRule);
    showRules_ = new QCheckBox("Show", box);
    showRules_->setChecked(true);
    connect(showRules_, &QCheckBox::toggled, this, [this] { refreshRules(); });
    buttons->addWidget(placeRule_);
    buttons->addWidget(removeRule_);
    buttons->addWidget(showRules_);
    col->addLayout(buttons);

    ruleOptions_ = new QWidget(box);
    new QVBoxLayout(ruleOptions_);
    ruleOptions_->layout()->setContentsMargins(0, 0, 0, 0);
    col->addWidget(ruleOptions_);
    return box;
}

// New placements go to the first spot that overlaps no other rule.
void MainWindow::addRule() {
    const RuleDef* def = findRule(ruleType_->currentText().toStdString());
    if (!def) return;
    auto& rules = layout().rules;
    auto overlaps = [&](int c, int r) {
        for (const RulePlacement& p : rules) {
            const RuleDef* o = findRule(p.type);
            if (o && c < p.column + o->width && p.column < c + def->width && r < p.row + o->height
                && p.row < r + def->height)
                return true;
        }
        return false;
    };
    const auto spot = [&]() -> std::pair<int, int> {
        for (int r = 0; r <= 16 - def->height; ++r)
            for (int c = 0; c <= 16 - def->width; ++c)
                if (!overlaps(c, r)) return {c, r};
        return {0, 0};   // grid full: stack on the first spot
    }();
    rules.push_back({std::string(def->name), spot.first, spot.second});
    markDirty();
    refreshRules();
    ruleList_->setCurrentRow(static_cast<int>(rules.size()) - 1);
}

void MainWindow::removeRule() {
    const int i = ruleList_->currentRow();
    auto& rules = layout().rules;
    if (i < 0 || i >= static_cast<int>(rules.size())) return;
    rules.erase(rules.begin() + i);
    markDirty();
    ruleOptionsFor_ = -2;
    refreshRules();
}

void MainWindow::refreshRules() {
    const auto& rules = layout().rules;
    const int keep = ruleList_->currentRow();
    {
        const QSignalBlocker block(ruleList_);
        ruleList_->clear();
        for (const RulePlacement& r : rules)
            ruleList_->addItem(QString("%1  at %2").arg(QString::fromStdString(r.type), hex(r.row * 16 + r.column)));
        ruleList_->setCurrentRow(std::min(keep, static_cast<int>(rules.size()) - 1));
    }
    const int selected = ruleList_->currentRow();
    placeRule_->setEnabled(selected >= 0);
    removeRule_->setEnabled(selected >= 0);
    if (selected != ruleOptionsFor_) rebuildRuleOptions();
    refreshRuleOverlay();
}

void MainWindow::refreshRuleOverlay() {
    const auto& rules = layout().rules;
    const int selected = ruleList_->currentRow();
    std::vector<GridOverlay> overlays;
    if (showRules_->isChecked()) {
        static const QColor kColours[] = {QColor(255, 230, 120), QColor(120, 230, 255), QColor(255, 140, 220),
                                          QColor(160, 255, 140)};
        for (int i = 0; i < static_cast<int>(rules.size()); ++i) {
            const RulePlacement& r = rules[i];
            const RuleDef* def = findRule(r.type);
            if (!def) continue;
            GridOverlay o{kColours[i % 4], i == selected};
            for (const RuleBlock& b : def->blocks) o.blocks.emplace_back(r.column + b.x, r.row + b.y, b.w, b.h);
            for (const RuleCell& c : def->cells) o.labels.emplace_back((r.row + c.dy) * 16 + r.column + c.dx, c.role);
            overlays.push_back(std::move(o));

            // Children: a paler sheet of their own, moving with the rule.
            for (const RuleChild& c : r.children) {
                const RuleChildDef* cd = ::findChild(*def, c.kind);
                if (!cd) continue;
                GridOverlay co{kColours[i % 4].lighter(130), i == selected};
                co.blocks.emplace_back(r.column + c.dx, r.row + c.dy, c.width, c.height);
                for (int y = 0; y < c.height; ++y)
                    for (int x = 0; x < c.width; ++x)
                        co.labels.emplace_back((r.row + c.dy + y) * 16 + r.column + c.dx + x, cd->label);
                overlays.push_back(std::move(co));
            }
        }
    }
    metatileView_->setOverlays(std::move(overlays));
}

// One checkable group per child the selected rule's type offers.
void MainWindow::rebuildRuleOptions() {
    ruleOptionsFor_ = ruleList_->currentRow();
    for (QWidget* w : ruleOptions_->findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) w->deleteLater();

    const int index = ruleOptionsFor_;
    if (index < 0 || index >= static_cast<int>(layout().rules.size())) return;
    const RuleDef* def = findRule(layout().rules[index].type);
    if (!def) return;

    for (const RuleChildDef& cd : def->children) {
        const std::string kind(cd.kind);
        auto* group = new QGroupBox(QString("Customise: %1 (%2)").arg(QString::fromStdString(kind), cd.label),
                                    ruleOptions_);
        group->setCheckable(true);
        auto* form = new QFormLayout(group);
        auto spin = [&](const QString& label, int min, int max) {
            auto* s = new QSpinBox(group);
            s->setRange(min, max);
            form->addRow(label, s);
            return s;
        };
        QSpinBox* dx = spin("Offset x", -15, 15);
        QSpinBox* dy = spin("Offset y", -15, 15);
        QSpinBox* w = spin("Width", 1, cd.maxWidth);
        QSpinBox* h = spin("Height", 1, cd.maxHeight);

        // Pull the placement's child into the fields, as clamped.
        auto load = [this, index, kind, group, dx, dy, w, h] {
            RuleChild* c = layout().rules[index].child(kind);
            const QSignalBlocker b0(group), b1(dx), b2(dy), b3(w), b4(h);
            group->setChecked(c);
            if (!c) return;
            dx->setValue(c->dx);
            dy->setValue(c->dy);
            w->setValue(c->width);
            h->setValue(c->height);
        };
        load();

        connect(group, &QGroupBox::toggled, this, [this, index, kind, cd, load](bool on) {
            RulePlacement& r = layout().rules[index];
            if (on && !r.child(kind)) r.children.push_back({kind, cd.dx, cd.dy, cd.width, cd.height});
            if (!on) std::erase_if(r.children, [&](const RuleChild& c) { return c.kind == kind; });
            r.clampChildren();
            load();
            markDirty();
            refreshRuleOverlay();
        });
        for (QSpinBox* s : {dx, dy, w, h})
            connect(s, &QSpinBox::valueChanged, this, [this, index, kind, dx, dy, w, h, load] {
                RulePlacement& r = layout().rules[index];
                RuleChild* c = r.child(kind);
                if (!c) return;
                *c = {kind, dx->value(), dy->value(), w->value(), h->value()};
                r.clampChildren();
                load();
                markDirty();
                refreshRuleOverlay();
            });
        ruleOptions_->layout()->addWidget(group);
    }
}

void MainWindow::buildMenus() {
    QMenu* file = menuBar()->addMenu("&File");

    QAction* actNew = file->addAction("&New Project", this, &MainWindow::newProject);
    actNew->setShortcut(QKeySequence::New);

    QAction* actOpen = file->addAction("&Open Project...", this, &MainWindow::openProjectDialog);
    actOpen->setShortcut(QKeySequence::Open);

    QAction* actSave = file->addAction("&Save Project", this, &MainWindow::saveProject);
    actSave->setShortcut(QKeySequence::Save);

    QAction* actSaveAs = file->addAction("Save Project &As...", this, &MainWindow::saveProjectAs);
    actSaveAs->setShortcut(QKeySequence::SaveAs);

    file->addSeparator();

    QAction* actMap = file->addAction("New &Map...", this, &MainWindow::newMap);
    actMap->setShortcut(Qt::CTRL | Qt::Key_M);
    file->addAction("Resi&ze Map...", this, [this] {
        tabs_->setCurrentWidget(mapEditor_);
        mapEditor_->resizeMap();
    });
    file->addAction("Rena&me Map...", this, [this] {
        tabs_->setCurrentWidget(mapEditor_);
        mapEditor_->renameMap();
    });

    QAction* actExport = file->addAction("&Export Levels...", this, &MainWindow::exportLevels);
    actExport->setShortcut(Qt::CTRL | Qt::Key_E);

    file->addSeparator();

    QAction* actBlob = file->addAction("Open CHR &Blob...", this, &MainWindow::openBlobDialog);
    actBlob->setShortcut(Qt::CTRL | Qt::Key_B);

    file->addSeparator();

    QAction* actQuit = file->addAction("&Quit", this, &QWidget::close);
    actQuit->setShortcut(QKeySequence::Quit);

    QMenu* edit = menuBar()->addMenu("&Edit");
    QAction* actCopy = edit->addAction("&Copy Metatile", this, &MainWindow::copyMetatile);
    actCopy->setShortcut(QKeySequence::Copy);
    QAction* actPaste = edit->addAction("&Paste Metatile", this, &MainWindow::pasteMetatile);
    actPaste->setShortcut(QKeySequence::Paste);

    QMenu* project = menuBar()->addMenu("&Project");
    QAction* actRegions = project->addAction("&Animated Regions...", this, &MainWindow::openAnimatedRegions);
    actRegions->setShortcut(Qt::CTRL | Qt::Key_R);
    QAction* actLayouts = project->addAction("Metatile &Layouts...", this, &MainWindow::openMetatileLayouts);
    actLayouts->setShortcut(Qt::CTRL | Qt::Key_L);
    QAction* actPalettes = project->addAction("&Palette Editor...", this, &MainWindow::openPaletteEditor);
    actPalettes->setShortcut(Qt::CTRL | Qt::Key_P);

    QMenu* help = menuBar()->addMenu("&Help");
    help->addAction("About &Qt", qApp, &QApplication::aboutQt);
}

// Starts over but keeps the loaded blob.
void MainWindow::newProject() {
    if (!confirmDiscard()) return;
    project_ = Project{};
    project_.blob = blob_.path();
    syncLayoutBox();
    syncSession();
    setCurrentFile({});
    statusLabel_->setText("New project");
}

void MainWindow::openProjectDialog() {
    if (!confirmDiscard()) return;
    const QString path = QFileDialog::getOpenFileName(this, "Open Project", {}, kProjectFilter);
    if (!path.isEmpty()) openProject(path);
}

bool MainWindow::openProject(const QString& path) {
    Project next;
    const std::string error = loadProject(path.toStdString(), next);
    if (!error.empty()) {
        QMessageBox::critical(this, "Cannot open project",
                              QString("%1: %2").arg(path, QString::fromStdString(error)));
        return false;
    }
    project_ = std::move(next);
    syncLayoutBox();
    if (!project_.blob.empty())
        openBlob(QString::fromStdString(project_.blob.string()), /*fromProject=*/true);
    syncSession();
    setCurrentFile(path);
    statusLabel_->setText("Opened " + QFileInfo(path).fileName());
    return true;
}

bool MainWindow::saveProject() {
    if (currentFile_.isEmpty()) return saveProjectAs();
    return writeProject(currentFile_);
}

bool MainWindow::saveProjectAs() {
    QString path = QFileDialog::getSaveFileName(this, "Save Project", currentFile_, kProjectFilter);
    if (path.isEmpty()) return false;
    if (!path.endsWith(Project::kExtension, Qt::CaseInsensitive)) path += Project::kExtension;
    return writeProject(path);
}

bool MainWindow::writeProject(const QString& path) {
    const std::string error = ::saveProject(path.toStdString(), project_);
    if (!error.empty()) {
        QMessageBox::critical(this, "Cannot save project",
                              QString("%1: %2").arg(path, QString::fromStdString(error)));
        return false;
    }
    setCurrentFile(path);
    statusLabel_->setText("Saved " + QFileInfo(path).fileName());
    return true;
}

void MainWindow::openAnimatedRegions() {
    AnimatedRegionsDialog dialog(project_.animated, blob_, this);
    if (dialog.exec() != QDialog::Accepted) return;
    project_.animated = dialog.regions();

    // Windows follow renamed regions and drop removed ones back to their bank.
    for (MetatileLayout& l : project_.layouts)
    for (std::string& name : l.windows.animated) {
        for (const auto& [from, to] : dialog.renames())
            if (name == from) { name = to; break; }
        if (!name.empty() && !project_.region(name)) name.clear();
    }
    markDirty();
    if (!blob_.empty()) {
        syncBankBoxes();
        rebuildTable();
    }
    mapEditor_->refresh();
}

void MainWindow::openPaletteEditor() {
    PaletteEditorDialog dialog(project_.palettes, table_, this);
    if (dialog.exec() != QDialog::Accepted) return;
    project_.palettes = dialog.palettes();

    // Slots follow renamed palettes and empty out for removed ones.
    for (MetatileLayout& l : project_.layouts)
    for (std::string& name : l.palettes) {
        for (const auto& [from, to] : dialog.renames())
            if (name == from) { name = to; break; }
        if (!name.empty() && !project_.palettes.find(name)) name.clear();
    }
    markDirty();
    syncPaletteSlots();
    if (!table_.isNull()) tables_ = paletteTables(table_, project_.palettes, layout().palettes);
    refreshMetatiles();
    mapEditor_->refresh();
}

void MainWindow::copyMetatile() {
    clipboard_ = layout().metatiles[metatile_];
    statusLabel_->setText(QString("Copied metatile %1").arg(hex(metatile_)));
}

void MainWindow::pasteMetatile() {
    if (!clipboard_) return;
    layout().metatiles[metatile_] = *clipboard_;
    markDirty();
    statusLabel_->setText(QString("Pasted into metatile %1").arg(hex(metatile_)));
    refreshMetatiles();
}

void MainWindow::openMetatileLayouts() {
    MetatileLayoutsDialog dialog(project_, blob_, this);
    if (dialog.exec() != QDialog::Accepted) return;
    project_.layouts = dialog.layouts();

    // Keep the open layout if it survived (renamed or not), else take the first.
    std::string active = project_.activeLayout;
    for (const auto& [from, to] : dialog.renames())
        if (active == from) { active = to; break; }
    if (!dialog.openRequested().empty()) active = dialog.openRequested();
    if (project_.layoutIndex(active) < 0) active = project_.layouts.front().name;
    project_.activeLayout = active;

    for (LevelMap& m : project_.maps) {
        for (const auto& [from, to] : dialog.renames())
            if (m.layout == from) { m.layout = to; break; }
        if (project_.layoutIndex(m.layout) < 0) m.layout = active;
    }

    markDirty();
    syncLayoutBox();
    metatile_ = 0;
    corner_ = 0;
    syncSession();
}

void MainWindow::newMap() {
    NewMapDialog dialog(project_, this);
    if (dialog.exec() != QDialog::Accepted) return;
    LevelMap map = dialog.map();
    statusLabel_->setText(QString("Created map %1: %2 x %3 metatiles on layout %4")
                              .arg(QString::fromStdString(map.name)).arg(map.width).arg(map.height)
                              .arg(QString::fromStdString(map.layout)));
    const std::string name = map.name;
    project_.maps.push_back(std::move(map));
    markDirty();
    mapEditor_->selectMap(name);
    tabs_->setCurrentWidget(mapEditor_);
}

void MainWindow::exportLevels() {
    if (project_.maps.empty()) {
        statusLabel_->setText("No maps to export: create one with File > New Map");
        return;
    }
    const std::filesystem::path projectDir =
        currentFile_.isEmpty() ? std::filesystem::current_path()
                               : std::filesystem::path(currentFile_.toStdString()).parent_path();
    const ExportSettings before = project_.exports;
    ExportDialog dialog(project_, mapEditor_->currentMap(), projectDir, this);
    if (dialog.exec() != QDialog::Accepted) return;
    statusLabel_->setText(dialog.written());
    if (project_.exports.dir != before.dir || project_.exports.spawnDir != before.spawnDir
        || project_.exports.dynCapacity != before.dynCapacity)
        markDirty();
}

void MainWindow::syncLayoutBox() {
    const QSignalBlocker block(layoutBox_);
    layoutBox_->clear();
    for (const MetatileLayout& l : project_.layouts) layoutBox_->addItem(QString::fromStdString(l.name));
    layoutBox_->setCurrentIndex(project_.layoutIndex(project_.activeLayout));
}

void MainWindow::switchLayout(const std::string& name) {
    if (name == project_.activeLayout || project_.layoutIndex(name) < 0) return;
    project_.activeLayout = name;
    metatile_ = 0;
    corner_ = 0;
    syncSession();
    statusLabel_->setText("Editing layout " + QString::fromStdString(name));
}

// Windows, palettes and metatiles all belong to the active layout.
void MainWindow::syncSession() {
    mapEditor_->refresh();
    ruleOptionsFor_ = -2;   // a different layout's rules
    refreshRules();
    syncPaletteSlots();
    if (blob_.empty()) {
        refreshMetatiles();
        return;
    }
    syncBankBoxes();
    rebuildTable();
}

void MainWindow::openBlobDialog() {
    const QString path = QFileDialog::getOpenFileName(this, "Open CHR Blob", {}, kBlobFilter);
    if (!path.isEmpty()) openBlob(path);
}

bool MainWindow::openBlob(const QString& path, bool fromProject) {
    // Load into a scratch blob so a bad file leaves the current one shown.
    ChrBlob next;
    const std::filesystem::path blobPath = std::filesystem::absolute(path.toStdString());
    const std::string error = next.load(blobPath);
    const QString name = QFileInfo(path).fileName();
    if (!error.empty()) {
        QMessageBox::critical(this, "Cannot load CHR blob",
                              QString("'%1': %2").arg(name, QString::fromStdString(error)));
        statusLabel_->setText("Failed to load " + name);
        return false;
    }
    blob_ = std::move(next);
    project_.blob = blobPath;
    if (!fromProject) markDirty();

    syncBankBoxes();
    rebuildTable();
    mapEditor_->refresh();

    statusLabel_->setText(QString("Loaded %1: %2 KiB, %3 banks")
                              .arg(name).arg(blob_.bankCount()).arg(blob_.bankCount()));
    return true;
}

// Fills the window dropdowns: every blob bank, then every animated region.
void MainWindow::syncBankBoxes() {
    for (int w = 0; w < ChrWindows::kCount; ++w) {
        layout().windows.banks[w] = std::min(layout().windows.banks[w], blob_.bankCount() - 1);
        QComboBox* combo = bankBoxes_[w];
        const QSignalBlocker block(combo);
        combo->clear();
        for (int b = 0; b < blob_.bankCount(); ++b)
            combo->addItem(QString("bank %1  (blob %2)").arg(hex(b), hex(b * ChrBlob::kBankBytes, 4)), b);
        if (!project_.animated.empty()) combo->insertSeparator(combo->count());
        for (const AnimatedRegion& r : project_.animated)
            combo->addItem(QString("\u25B6 %1  (%2 frames)").arg(QString::fromStdString(r.name)).arg(r.frames()),
                           QString::fromStdString(r.name));

        const std::string& animated = layout().windows.animated[w];
        const int index = animated.empty() ? combo->findData(layout().windows.banks[w])
                                           : combo->findData(QString::fromStdString(animated));
        combo->setCurrentIndex(index);
        combo->setEnabled(true);
    }
}

void MainWindow::setWindowSource(int window, int comboIndex) {
    if (comboIndex < 0 || blob_.empty()) return;
    const QVariant data = bankBoxes_[window]->itemData(comboIndex);
    if (data.typeId() == QMetaType::QString) {
        layout().windows.animated[window] = data.toString().toStdString();
    } else {
        layout().windows.animated[window].clear();
        layout().windows.banks[window] = data.toInt();
    }
    markDirty();
    rebuildTable();
}

// Re-renders only when some animated window moves to a new frame.
void MainWindow::tickAnimation() {
    ++vblank_;
    mapEditor_->tick(vblank_);
    if (blob_.empty()) return;
    if (project_.windowOffsets(layout().windows, vblank_) != offsets_) rebuildTable();
}

void MainWindow::rebuildTable() {
    if (blob_.empty()) return;
    offsets_ = project_.windowOffsets(layout().windows, vblank_);
    table_ = renderPatternTable(blob_, offsets_);
    tables_ = paletteTables(table_, project_.palettes, layout().palettes);
    QStringList labels;
    for (int w = 0; w < ChrWindows::kCount; ++w) {
        const AnimatedRegion* r = layout().windows.animated[w].empty() ? nullptr
                                                                         : project_.region(layout().windows.animated[w]);
        labels << (r ? QString("W%1 \u2190 %2  %3/%4").arg(w).arg(QString::fromStdString(r->name))
                           .arg(r->frameAt(vblank_) + 1).arg(r->frames())
                     : QString("W%1 \u2190 %2").arg(w).arg(hex(offsets_[w], 4)));
    }
    sheetView_->setBands(ChrBlob::kBankTiles / 16, labels);
    refreshMetatiles();
}

void MainWindow::refreshMetatiles() {
    const Metatile& mt = layout().metatiles[metatile_];
    editorTitle_->setText(QString("<b>Metatile %1</b> of %2").arg(hex(metatile_), QString::fromStdString(layout().name)));
    QString rows;
    for (int c = 0; c < 4; ++c) {
        const QString line = QString("%1: %2").arg(kCornerNames[c], hex(mt.tiles[c]));
        rows += (c == corner_ ? "<b>&#9654; " + line + "</b>" : "&nbsp;&nbsp;&nbsp;" + line) + "<br>";
    }
    editorTiles_->setText(rows);
    if (QAbstractButton* b = paletteButtons_->button(mt.palette)) b->setChecked(true);
    {
        const QSignalBlocker block(collisionBox_);
        collisionBox_->setCurrentIndex(static_cast<int>(mt.collision));
        const QSignalBlocker blockLayer(layerBox_);
        layerBox_->setCurrentIndex(static_cast<int>(mt.layer));
    }

    if (table_.isNull()) return;
    // The sheet shows tiles in the palette of the metatile being built.
    sheetView_->setImage(tables_[mt.palette], 16, 16);
    metatileView_->setImage(renderMetatiles(tables_, layout().metatiles), 16, 16);
    metatileView_->setSelected(metatile_);
    editorView_->setImage(renderMetatile(tables_, mt), 2, 2);
    editorView_->setSelected(corner_);
    sheetView_->setSelected(mt.tiles[corner_]);
}

void MainWindow::setMetatilePalette(int palette) {
    layout().metatiles[metatile_].palette = static_cast<std::uint8_t>(palette);
    markDirty();
    refreshMetatiles();
}

void MainWindow::setMetatileCollision(int collision) {
    if (collision < 0) return;
    layout().metatiles[metatile_].collision = static_cast<Collision>(collision);
    markDirty();
    refreshMetatiles();
}

void MainWindow::setMetatileLayer(int layer) {
    if (layer < 0) return;
    layout().metatiles[metatile_].layer = static_cast<Layer>(layer);
    markDirty();
    refreshMetatiles();
}

// Fills the slot dropdowns from the library and the slot buttons' swatches.
void MainWindow::syncPaletteSlots() {
    const Palettes& pal = project_.palettes;
    for (int s = 0; s < Palettes::kSlots; ++s) {
        QComboBox* combo = slotBoxes_[s];
        const QSignalBlocker block(combo);
        combo->clear();
        combo->addItem("(none)", QString());
        for (const Palette& p : pal.library)
            combo->addItem(QIcon(QPixmap::fromImage(paletteSwatch(pal.backdrop, &p).scaled(48, 12))),
                           QString::fromStdString(p.name), QString::fromStdString(p.name));
        combo->setCurrentIndex(std::max(0, combo->findData(QString::fromStdString(layout().palettes[s]))));
        paletteButtons_->button(s)->setIcon(QPixmap::fromImage(paletteSwatch(pal.backdrop, pal.find(layout().palettes[s])).scaled(64, 16)));
    }
}

void MainWindow::setSlotPalette(int slot, int comboIndex) {
    if (comboIndex < 0) return;
    layout().palettes[slot] = slotBoxes_[slot]->itemData(comboIndex).toString().toStdString();
    markDirty();
    syncPaletteSlots();
    if (!table_.isNull()) tables_ = paletteTables(table_, project_.palettes, layout().palettes);
    refreshMetatiles();
}

void MainWindow::assignTile(int tileId) {
    layout().metatiles[metatile_].tiles[corner_] = static_cast<std::uint8_t>(tileId);
    markDirty();
    corner_ = (corner_ + 1) % 4;
    refreshMetatiles();
}

void MainWindow::selectMetatile(int id) {
    if (placeRule_->isChecked()) {
        auto& rules = layout().rules;
        const int i = ruleList_->currentRow();
        if (i >= 0 && i < static_cast<int>(rules.size()))
            if (const RuleDef* def = findRule(rules[i].type)) {
                // Kept whole on the grid.
                rules[i].column = std::min(id % 16, 16 - def->width);
                rules[i].row = std::min(id / 16, 16 - def->height);
                rules[i].clampChildren();
                markDirty();
            }
        placeRule_->setChecked(false);
        refreshRules();
        return;
    }
    metatile_ = id;
    corner_ = 0;
    refreshMetatiles();
}

void MainWindow::selectCorner(int corner) {
    corner_ = corner;
    refreshMetatiles();
}

QString MainWindow::describeTile(int tileId) const {
    if (tileId < 0 || blob_.empty()) return {};
    const int w = ChrWindows::windowOf(tileId);
    const int offset = offsets_[w] + (tileId % ChrBlob::kBankTiles) * ChrBlob::kTileBytes;
    const std::string& animated = layout().windows.animated[w];
    const QString source = animated.empty() ? QString("bank %1").arg(hex(layout().windows.banks[w]))
                                            : QString::fromStdString(animated) + " (animated)";
    return QString("Tile %1   W%2 \u2190 %3   blob %4").arg(hex(tileId)).arg(w).arg(source, hex(offset, 4));
}

QString MainWindow::describeMetatile(int id) const {
    if (id < 0) return {};
    const auto& t = layout().metatiles[id].tiles;
    const int slot = layout().metatiles[id].palette;
    const std::string& name = layout().palettes[slot];
    return QString("Metatile %1   %2 %3 / %4 %5   slot %6 (%7)   collision %8   %9")
        .arg(hex(id), hex(t[0]), hex(t[1]), hex(t[2]), hex(t[3]))
        .arg(slot)
        .arg(name.empty() ? QString("none") : QString::fromStdString(name))
        .arg(kCollisionNames[static_cast<int>(layout().metatiles[id].collision)])
        .arg(kLayerNames[static_cast<int>(layout().metatiles[id].layer)])
        + ruleRoles(layout(), id);
}

void MainWindow::markDirty() {
    if (dirty_) return;
    dirty_ = true;
    updateTitle();
}

bool MainWindow::confirmDiscard() {
    if (!dirty_) return true;
    const auto choice = QMessageBox::warning(
        this, "Unsaved changes", "The project has unsaved changes. Save them?",
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (choice == QMessageBox::Save) return saveProject();
    return choice == QMessageBox::Discard;
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (confirmDiscard()) event->accept();
    else event->ignore();
}

void MainWindow::setCurrentFile(const QString& path) {
    currentFile_ = path;
    dirty_ = false;
    updateTitle();
}

void MainWindow::updateTitle() {
    const QString name = currentFile_.isEmpty() ? QString("Untitled") + Project::kExtension
                                                : QFileInfo(currentFile_).fileName();
    setWindowFilePath(currentFile_);
    setWindowModified(dirty_);
    setWindowTitle(name + "[*]");
}
