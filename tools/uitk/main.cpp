// 'pnes' UI Toolkit: a scene editor that exports a target-specific .hpp/.cpp
// pair per scene. See the code-export banner further down for what is emitted.

#include <QApplication>
#include <QMainWindow>
#include <QDockWidget>
#include <QWidget>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QScreen>
#include <QCursor>
#include <QIntValidator>
#include <QFontMetrics>
#include <QtGlobal>
#include <QPainter>
#include <QImage>
#include <QFont>
#include <QObject>
#include <QEvent>
#include <algorithm>
#include <functional>
#include <QTimer>
#include <QTreeWidget>
#include <QAbstractItemModel>
#include <QMenu>
#include <QPushButton>
#include <QGroupBox>
#include <QMouseEvent>
#include <QColor>
#include <QVector>
#include <QSplitter>
#include <QComboBox>
#include <QCheckBox>
#include <QSpinBox>
#include <QSignalBlocker>
#include <QFontDatabase>
#include <QMenuBar>
#include <QStatusBar>
#include <QAction>
#include <QKeySequence>
#include <QShortcut>
#include <QFileDialog>
#include <QInputDialog>
#include <QDir>
#include <QMessageBox>
#include <QCloseEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFile>
#include <QFileInfo>
#include <QtAlgorithms>
#include <QRegularExpression>
#include <QSet>
#include <QHash>
#include <QBrush>
#include <QTabWidget>
#include <QStackedWidget>
#include "core/expr.hpp"
#include "core/exporter.hpp"
#include "core/resolve.hpp"
#include "core/scene.hpp"
#include <array>
#include <map>
#include <optional>
#include <utility>
#include <vector>
#include <memory>
#include <cstdio>

namespace {

constexpr double kTilePxAt1080p = 8.0;
constexpr double kReferenceHeight = 1080.0;

constexpr int kMinGridDimensionPx = 100;

constexpr double kSidebarWidthPxAt1080p = 200.0;

constexpr int kWindowChromeMarginPx = 60;


double tilePxForScreen(const QRect& screenGeometry) {
    return kTilePxAt1080p * (screenGeometry.height() / kReferenceHeight);
}

int sidebarWidthForScreen(const QRect& screenGeometry) {
    return qRound(kSidebarWidthPxAt1080p * (screenGeometry.height() / kReferenceHeight));
}

void lockWindowToContents(QMainWindow* window) {
    window->setMinimumSize(0, 0);
    window->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    window->adjustSize();

    QSize size = window->size();
    if (const QScreen* screen = window->screen()) {
        size = size.boundedTo(screen->availableGeometry().size());
    }
    window->setFixedSize(size);
}

class LayoutChangeNotifier : public QObject {
public:
    LayoutChangeNotifier(std::function<void()> callback, QObject* parent)
        : QObject(parent), callback_(std::move(callback)) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::LayoutRequest) {
            callback_();
        }
        return QObject::eventFilter(watched, event);
    }

private:
    std::function<void()> callback_;
};

class UitkMainWindow : public QMainWindow {
public:
    using QMainWindow::QMainWindow;
    std::function<bool()> confirmClose;

protected:
    void closeEvent(QCloseEvent* event) override {
        if (confirmClose && !confirmClose()) {
            event->ignore();
            return;
        }
        QMainWindow::closeEvent(event);
    }
};

constexpr int kKindRole = Qt::UserRole;
constexpr int kTextContentRole = Qt::UserRole + 1;
constexpr int kPosXRole = Qt::UserRole + 2;
constexpr int kPosYRole = Qt::UserRole + 3;
constexpr int kSizeWRole = Qt::UserRole + 4;
constexpr int kSizeHRole = Qt::UserRole + 5;
constexpr int kAlignRole = Qt::UserRole + 6;
constexpr int kPosXExprRole = Qt::UserRole + 7;
constexpr int kPosYExprRole = Qt::UserRole + 8;
constexpr int kSizeWExprRole = Qt::UserRole + 9;
constexpr int kSizeHExprRole = Qt::UserRole + 10;
constexpr int kErrorRole = Qt::UserRole + 11;
constexpr int kLastValidNameRole = Qt::UserRole + 12;
constexpr int kErrorMaskRole = Qt::UserRole + 13;
constexpr int kNegSpaceViolationRole = Qt::UserRole + 14;
constexpr int kSplitterRole = Qt::UserRole + 15;
constexpr int kHideTargetsRole = Qt::UserRole + 16;
constexpr int kDefaultOptionRole = Qt::UserRole + 18;
constexpr int kCharmapOverrideRole = Qt::UserRole + 19;
constexpr int kProvideErasingRole = Qt::UserRole + 20;
constexpr int kButtonDefaultEnabledRole = Qt::UserRole + 21;
constexpr int kButtonToggleableRole = Qt::UserRole + 23;
constexpr int kButtonHasBoxRole = Qt::UserRole + 24;
constexpr int kCanvasVerticalRole = Qt::UserRole + 25;
constexpr int kSingleChoiceVerticalRole = Qt::UserRole + 26;
constexpr int kSingleChoiceHasRectRole = Qt::UserRole + 27;
constexpr int kSliderVerticalRole = Qt::UserRole + 28;

constexpr int kGeomRoles[4] = {kPosXRole, kPosYRole, kSizeWRole, kSizeHRole};
constexpr int kGeomExprRoles[4] = {kPosXExprRole, kPosYExprRole, kSizeWExprRole, kSizeHExprRole};
constexpr char kCtTextBoxKind[] = "ctTextBox";
constexpr char kRtTextBoxKind[] = "rtTextBox";
constexpr char kNegSpaceKind[] = "negspace";
constexpr char kSingleChoiceKind[] = "singlechoice";
constexpr char kButtonKind[] = "button";
constexpr char kSliderKind[] = "slider";
constexpr char kCanvasKind[] = "canvas";
constexpr char kRectKind[] = "rect";
constexpr char kCtTextBoxPrefix[] = "[CT] ";
constexpr char kRtTextBoxPrefix[] = "[RT] ";
constexpr char kNegSpacePrefix[] = "[N] ";
constexpr char kSingleChoicePrefix[] = "[SC] ";
constexpr char kButtonPrefix[] = "[B] ";
constexpr char kSliderPrefix[] = "[S] ";
constexpr char kCanvasPrefix[] = "[C] ";
constexpr char kRectPrefix[] = "[R] ";

// Target tables live in uitk-core; these are the editor's QString views of them.
const QStringList kTargetNames = [] {
    QStringList names;
    for (const std::string& t : uitk::targetNames()) names << QString::fromStdString(t);
    return names;
}();

std::optional<std::pair<int, int>> viewportTilesForTarget(const QString& target) {
    return uitk::viewportTilesForTarget(target.toStdString());
}

std::optional<uitk::PanelTiles> panel1TilesForTarget(const QString& target) {
    return uitk::panel1TilesForTarget(target.toStdString());
}

using TextAlign = uitk::TextAlign;

QStringList wrapTextIntoRows(const QString& text, QChar splitter, int w) {
    const QStringList words = text.split(splitter);
    QStringList rows;
    QString current;
    for (const QString& word : words) {
        if (current.isEmpty()) {
            current = word;
        } else if (current.length() + 1 + word.length() <= w) {
            current += splitter;
            current += word;
        } else {
            rows << current;
            current = word;
        }
    }
    rows << current;
    return rows;
}

bool isCtTextBoxItem(const QTreeWidgetItem* item) {
    return item && item->data(0, kKindRole).toString() == QLatin1String(kCtTextBoxKind);
}

bool isRtTextBoxItem(const QTreeWidgetItem* item) {
    return item && item->data(0, kKindRole).toString() == QLatin1String(kRtTextBoxKind);
}

bool isComponentItem(const QTreeWidgetItem* item) {
    return isCtTextBoxItem(item) || isRtTextBoxItem(item);
}

bool isNegSpaceItem(const QTreeWidgetItem* item) {
    return item && item->data(0, kKindRole).toString() == QLatin1String(kNegSpaceKind);
}

bool isRectItem(const QTreeWidgetItem* item) {
    return item && item->data(0, kKindRole).toString() == QLatin1String(kRectKind);
}

bool isSingleChoiceItem(const QTreeWidgetItem* item) {
    return item && item->data(0, kKindRole).toString() == QLatin1String(kSingleChoiceKind);
}

bool isButtonItem(const QTreeWidgetItem* item) {
    return item && item->data(0, kKindRole).toString() == QLatin1String(kButtonKind);
}

bool isSliderItem(const QTreeWidgetItem* item) {
    return item && item->data(0, kKindRole).toString() == QLatin1String(kSliderKind);
}

bool isCanvasItem(const QTreeWidgetItem* item) {
    return item && item->data(0, kKindRole).toString() == QLatin1String(kCanvasKind);
}

bool isGeometryItem(const QTreeWidgetItem* item) {
    return isComponentItem(item) || isNegSpaceItem(item) || isButtonItem(item) || isSliderItem(item) ||
           isRectItem(item);
}

bool isPrefixedItem(const QTreeWidgetItem* item) {
    return isGeometryItem(item) || isSingleChoiceItem(item) || isCanvasItem(item);
}

QString requiredPrefixFor(const QTreeWidgetItem* item) {
    if (isCtTextBoxItem(item)) return QString(kCtTextBoxPrefix);
    if (isRtTextBoxItem(item)) return QString(kRtTextBoxPrefix);
    if (isNegSpaceItem(item)) return QString(kNegSpacePrefix);
    if (isSingleChoiceItem(item)) return QString(kSingleChoicePrefix);
    if (isButtonItem(item)) return QString(kButtonPrefix);
    if (isSliderItem(item)) return QString(kSliderPrefix);
    if (isCanvasItem(item)) return QString(kCanvasPrefix);
    if (isRectItem(item)) return QString(kRectPrefix);
    return QString();
}

QVector<QTreeWidgetItem*> collectComponentItems(QTreeWidgetItem* node) {
    QVector<QTreeWidgetItem*> result;
    std::function<void(QTreeWidgetItem*)> visit = [&](QTreeWidgetItem* n) {
        for (int i = 0; i < n->childCount(); ++i) {
            QTreeWidgetItem* child = n->child(i);
            if (isGeometryItem(child)) {
                result.push_back(child);
            }
            visit(child);
        }
    };
    visit(node);
    return result;
}

QVector<QTreeWidgetItem*> collectPrefixedItems(QTreeWidgetItem* node) {
    QVector<QTreeWidgetItem*> result;
    std::function<void(QTreeWidgetItem*)> visit = [&](QTreeWidgetItem* n) {
        for (int i = 0; i < n->childCount(); ++i) {
            QTreeWidgetItem* child = n->child(i);
            if (isPrefixedItem(child)) {
                result.push_back(child);
            }
            visit(child);
        }
    };
    visit(node);
    return result;
}

// Build configs listed beside the targets in "Hide on Target".
constexpr const char* kBuildDebug = uitk::kBuildDebug;
constexpr const char* kBuildRelease = uitk::kBuildRelease;

// The editor's view: Debug/Release hide nothing until export.
bool isEffectivelyHidden(const QTreeWidgetItem* item, const QString& target) {
    for (const QTreeWidgetItem* n = item; n && isPrefixedItem(n); n = n->parent()) {
        if (n->data(0, kHideTargetsRole).toStringList().contains(target)) return true;
    }
    return false;
}

QString bareName(const QTreeWidgetItem* item) {
    return item->text(0).mid(requiredPrefixFor(item).length());
}

std::string toStd(const QString& s) { return s.toStdString(); }

// The tree as uitk-core's plain model, for export.
void appendSceneNode(uitk::Node& parent, const QTreeWidgetItem* item) {
    auto node = std::make_unique<uitk::Node>();
    uitk::Node& n = *node;
    n.parent = &parent;
    n.name = toStd(item->text(0));
    const QString kind = item->data(0, kKindRole).toString();
    if (kind == QLatin1String(kCtTextBoxKind)) n.kind = uitk::Kind::CtTextBox;
    else if (kind == QLatin1String(kRtTextBoxKind)) n.kind = uitk::Kind::RtTextBox;
    else if (kind == QLatin1String(kNegSpaceKind)) n.kind = uitk::Kind::NegSpace;
    else if (kind == QLatin1String(kSingleChoiceKind)) n.kind = uitk::Kind::SingleChoice;
    else if (kind == QLatin1String(kButtonKind)) n.kind = uitk::Kind::Button;
    else if (kind == QLatin1String(kSliderKind)) n.kind = uitk::Kind::Slider;
    else if (kind == QLatin1String(kCanvasKind)) n.kind = uitk::Kind::Canvas;
    else if (kind == QLatin1String(kRectKind)) n.kind = uitk::Kind::Rect;

    if (isGeometryItem(item)) {
        n.geomExpr = {toStd(item->data(0, kPosXExprRole).toString()), toStd(item->data(0, kPosYExprRole).toString()),
                      toStd(item->data(0, kSizeWExprRole).toString()), toStd(item->data(0, kSizeHExprRole).toString())};
    }
    n.align = static_cast<uitk::TextAlign>(item->data(0, kAlignRole).toInt());
    n.text = toStd(item->data(0, kTextContentRole).toString());
    n.splitter = toStd(item->data(0, kSplitterRole).toString());
    n.charmapOverride = toStd(item->data(0, kCharmapOverrideRole).toString());
    n.provideErasing = item->data(0, kProvideErasingRole).toBool();
    n.defaultEnabled = item->data(0, kButtonDefaultEnabledRole).toBool();
    n.toggleable = item->data(0, kButtonToggleableRole).toBool();
    n.hasBox = item->data(0, kButtonHasBoxRole).toBool();
    n.sliderVertical = item->data(0, kSliderVerticalRole).toBool();
    n.defaultOption = item->data(0, kDefaultOptionRole).toInt();
    n.choiceVertical = item->data(0, kSingleChoiceVerticalRole).toBool();
    n.provideBounds = item->data(0, kSingleChoiceHasRectRole).toBool();
    n.canvasVertical = item->data(0, kCanvasVerticalRole).toBool();
    if (isPrefixedItem(item)) {
        for (const QString& t : item->data(0, kHideTargetsRole).toStringList()) n.hideTargets.push_back(toStd(t));
    }
    for (int i = 0; i < item->childCount(); ++i) appendSceneNode(n, item->child(i));
    parent.children.push_back(std::move(node));
}


QJsonObject serializeNode(const QTreeWidgetItem* item) {
    QJsonObject obj;
    obj["name"] = item->text(0);
    if (isGeometryItem(item)) {
        obj["kind"] = item->data(0, kKindRole).toString();
        obj["posXExpr"] = item->data(0, kPosXExprRole).toString();
        obj["posYExpr"] = item->data(0, kPosYExprRole).toString();
        obj["sizeWExpr"] = item->data(0, kSizeWExprRole).toString();
        obj["sizeHExpr"] = item->data(0, kSizeHExprRole).toString();
        if (isComponentItem(item)) {
            obj["align"] = item->data(0, kAlignRole).toInt();
            obj["text"] = item->data(0, kTextContentRole).toString();
            obj["splitter"] = item->data(0, kSplitterRole).toString();
            obj["charmapOverride"] = item->data(0, kCharmapOverrideRole).toString();
            if (isCtTextBoxItem(item)) {
                obj["provideErasing"] = item->data(0, kProvideErasingRole).toBool();
            }
        }
        if (isButtonItem(item)) {
            obj["defaultEnabled"] = item->data(0, kButtonDefaultEnabledRole).toBool();
            obj["toggleable"] = item->data(0, kButtonToggleableRole).toBool();
            obj["hasBox"] = item->data(0, kButtonHasBoxRole).toBool();
        }
        if (isSliderItem(item)) {
            obj["vertical"] = item->data(0, kSliderVerticalRole).toBool();
        }
    } else if (isSingleChoiceItem(item)) {
        obj["kind"] = QStringLiteral("singlechoice");
        obj["defaultOption"] = item->data(0, kDefaultOptionRole).toInt();
        obj["vertical"] = item->data(0, kSingleChoiceVerticalRole).toBool();
        obj["provideBounds"] = item->data(0, kSingleChoiceHasRectRole).toBool();
    } else if (isCanvasItem(item)) {
        obj["kind"] = QStringLiteral("canvas");
        obj["vertical"] = item->data(0, kCanvasVerticalRole).toBool();
    } else {
        obj["kind"] = QStringLiteral("branch");
    }
    if (isPrefixedItem(item)) {
        obj["hideTargets"] = QJsonArray::fromStringList(item->data(0, kHideTargetsRole).toStringList());
    }
    QJsonArray children;
    for (int i = 0; i < item->childCount(); ++i) {
        children.append(serializeNode(item->child(i)));
    }
    obj["children"] = children;
    return obj;
}

void deserializeNode(QTreeWidgetItem* parent, const QJsonObject& obj) {
    auto* item = new QTreeWidgetItem(parent, QStringList{obj["name"].toString()});
    const QString kind = obj["kind"].toString();
    const bool isCtTextBox = (kind == QLatin1String("ctTextBox"));
    const bool isRtTextBox = (kind == QLatin1String("rtTextBox"));
    const bool isComponent = isCtTextBox || isRtTextBox;
    const bool isNegSpace = (kind == QLatin1String("negspace"));
    const bool isButton = (kind == QLatin1String("button"));
    const bool isSlider = (kind == QLatin1String("slider"));
    const bool isRect = (kind == QLatin1String("rect"));
    if (isComponent || isNegSpace || isButton || isSlider || isRect) {
        item->setFlags(item->flags() | Qt::ItemIsEditable);
        item->setData(0, kKindRole,
                       QString(isCtTextBox   ? kCtTextBoxKind
                               : isRtTextBox ? kRtTextBoxKind
                               : isNegSpace  ? kNegSpaceKind
                               : isButton    ? kButtonKind
                               : isRect      ? kRectKind
                                             : kSliderKind));
        const QString posXExpr = obj["posXExpr"].toString(QStringLiteral("0"));
        const QString posYExpr = obj["posYExpr"].toString(QStringLiteral("0"));
        const QString sizeWExpr = obj["sizeWExpr"].toString(QStringLiteral("1"));
        const QString sizeHExpr = obj["sizeHExpr"].toString(QStringLiteral("1"));
        item->setData(0, kPosXExprRole, posXExpr);
        item->setData(0, kPosYExprRole, posYExpr);
        item->setData(0, kSizeWExprRole, sizeWExpr);
        item->setData(0, kSizeHExprRole, sizeHExpr);
        bool ok = false;
        item->setData(0, kPosXRole, posXExpr.toInt(&ok));
        if (!ok) item->setData(0, kPosXRole, 0);
        ok = false;
        item->setData(0, kPosYRole, posYExpr.toInt(&ok));
        if (!ok) item->setData(0, kPosYRole, 0);
        ok = false;
        item->setData(0, kSizeWRole, sizeWExpr.toInt(&ok));
        if (!ok) item->setData(0, kSizeWRole, 1);
        ok = false;
        item->setData(0, kSizeHRole, sizeHExpr.toInt(&ok));
        if (!ok) item->setData(0, kSizeHRole, 1);
        if (isComponent) {
            item->setData(0, kAlignRole, obj["align"].toInt());
            item->setData(0, kTextContentRole, obj["text"].toString());
            item->setData(0, kSplitterRole, obj["splitter"].toString(QStringLiteral(" ")));
            item->setData(0, kCharmapOverrideRole, obj["charmapOverride"].toString());
            if (isCtTextBox) {
                item->setData(0, kProvideErasingRole, obj["provideErasing"].toBool(false));
            }
        }
        if (isButton) {
            item->setData(0, kButtonDefaultEnabledRole, obj["defaultEnabled"].toBool(true));
            item->setData(0, kButtonToggleableRole, obj["toggleable"].toBool(false));
            item->setData(0, kButtonHasBoxRole, obj["hasBox"].toBool(true));
        }
        if (isSlider) {
            item->setData(0, kSliderVerticalRole, obj["vertical"].toBool(false));
        }
        item->setData(0, kLastValidNameRole, item->text(0));
    } else if (kind == QLatin1String("singlechoice")) {
        item->setFlags(item->flags() | Qt::ItemIsEditable);
        item->setData(0, kKindRole, QString(kSingleChoiceKind));
        item->setData(0, kDefaultOptionRole, obj["defaultOption"].toInt(0));
        item->setData(0, kSingleChoiceVerticalRole, obj["vertical"].toBool(true));
        item->setData(0, kSingleChoiceHasRectRole, obj["provideBounds"].toBool(false));
        item->setData(0, kLastValidNameRole, item->text(0));
    } else if (kind == QLatin1String("canvas")) {
        item->setFlags(item->flags() | Qt::ItemIsEditable);
        item->setData(0, kKindRole, QString(kCanvasKind));
        item->setData(0, kCanvasVerticalRole, obj["vertical"].toBool(true));
        item->setData(0, kLastValidNameRole, item->text(0));
    }
    if (isPrefixedItem(item)) {
        item->setData(0, kHideTargetsRole, obj["hideTargets"].toArray().toVariantList());
    }
    for (const QJsonValue& child : obj["children"].toArray()) {
        deserializeNode(item, child.toObject());
    }
}

bool writeUisFile(const QString& path, const QTreeWidgetItem* rootItem, int quadrant, const QString& target,
                   const QString& linkerPrefix, const QString& bssPrefix,
                   const QString& dataPrefix, const QString& charmap, const QString& specialInclude,
                   bool bssSeparate, const QString& bssSymbolPrefix, bool showTileGrid, int tileGridW,
                   int tileGridH) {
    QJsonArray nodes;
    for (int i = 0; i < rootItem->childCount(); ++i) {
        nodes.append(serializeNode(rootItem->child(i)));
    }
    QJsonObject doc;
    doc["version"] = 1;
    doc["quadrant"] = quadrant;
    doc["target"] = target;
    doc["linker_prefix"] = linkerPrefix;
    doc["bss_prefix"] = bssPrefix;
    doc["data_prefix"] = dataPrefix;
    doc["charmap"] = charmap;
    doc["special_include"] = specialInclude;
    doc["bss_separate"] = bssSeparate;
    doc["bss_symbol_prefix"] = bssSymbolPrefix;
    doc["showTileGrid"] = showTileGrid;
    doc["tileGridW"] = tileGridW;
    doc["tileGridH"] = tileGridH;
    doc["nodes"] = nodes;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    file.write(QJsonDocument(doc).toJson());
    return true;
}

bool parseUisFile(const QString& path, QJsonArray& outNodes, int& outQuadrant, QString& outTarget,
                   QString& outLinkerPrefix, QString& outBssPrefix, QString& outDataPrefix,
                   QString& outCharmap, QString& outSpecialInclude, bool& outBssSeparate,
                   QString& outBssSymbolPrefix, bool& outShowTileGrid, int& outTileGridW, int& outTileGridH) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    outNodes = doc.object()["nodes"].toArray();
    const QJsonObject docObj = doc.object();
    const QJsonValue quadrantVal =
        docObj.contains("quadrant") ? docObj["quadrant"] : docObj["nametable"];
    outQuadrant = std::clamp(quadrantVal.toInt(0), 0, 3);
    outTarget = doc.object()["target"].toString();
    outLinkerPrefix = doc.object()["linker_prefix"].toString();
    outBssPrefix = doc.object()["bss_prefix"].toString();
    outDataPrefix = doc.object()["data_prefix"].toString();
    outCharmap = doc.object()["charmap"].toString();
    outSpecialInclude = doc.object()["special_include"].toString();
    outBssSeparate = doc.object()["bss_separate"].toBool(false);
    outBssSymbolPrefix = doc.object()["bss_symbol_prefix"].toString();
    outShowTileGrid = doc.object()["showTileGrid"].toBool(false);
    outTileGridW = std::max(1, doc.object()["tileGridW"].toInt(1));
    outTileGridH = std::max(1, doc.object()["tileGridH"].toInt(1));
    return true;
}


class TileGridWidget : public QWidget {
    static constexpr double kGlyphSupersample = 4.0;

public:
    TileGridWidget(double tilePx, QTreeWidget* tree, QComboBox* targetCombo,
                   QCheckBox* showTileGridCheck, QSpinBox* tileGridWSpin, QSpinBox* tileGridHSpin,
                   QWidget* parent = nullptr)
        : QWidget(parent), tilePx_(tilePx), tree_(tree), targetCombo_(targetCombo),
          showTileGridCheck_(showTileGridCheck), tileGridWSpin_(tileGridWSpin), tileGridHSpin_(tileGridHSpin) {
        glyphFont_ = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        glyphFont_.setPixelSize(std::max(1, qRound(tilePx_ * 0.75 * kGlyphSupersample)));
        naturalGlyphWidthPx_ = std::max(1, QFontMetrics(glyphFont_).horizontalAdvance(QLatin1Char('M')));
        naturalGlyphHeightPx_ = std::max(1, QFontMetrics(glyphFont_).height());
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.fillRect(rect(), Qt::black);

        for (QTreeWidgetItem* item : collectComponents()) {
            if (!isNegSpaceItem(item)) {
                continue;
            }
            const int x = item->data(0, kPosXRole).toInt();
            const int y = item->data(0, kPosYRole).toInt();
            const int w = std::max(1, item->data(0, kSizeWRole).toInt());
            const int h = std::max(1, item->data(0, kSizeHRole).toInt());
            for (int row = 0; row < h; ++row) {
                for (int col = 0; col < w; ++col) {
                    painter.fillRect(tileRect(x + col, y + row), QColor(200, 0, 0));
                }
            }
        }

        for (QTreeWidgetItem* item : collectComponents()) {
            if (!isComponentItem(item)) {
                continue;
            }
            const int x = item->data(0, kPosXRole).toInt();
            const int y = item->data(0, kPosYRole).toInt();
            const int w = std::max(1, item->data(0, kSizeWRole).toInt());
            const int h = std::max(1, item->data(0, kSizeHRole).toInt());
            const QRect region = componentRect(x, y, w, h);

            painter.fillRect(region, QColor(70, 130, 180));

            const QString text = item->data(0, kTextContentRole).toString();
            if (!text.isEmpty()) {
                painter.setFont(glyphFont_);
                painter.setPen(Qt::white);

                const auto align = static_cast<TextAlign>(item->data(0, kAlignRole).toInt());
                const QString splitterStr = item->data(0, kSplitterRole).toString();
                const QChar splitter = splitterStr.isEmpty() ? QLatin1Char(' ') : splitterStr.at(0);
                const QStringList rows = wrapTextIntoRows(text, splitter, w);
                for (int row = 0; row < h && row < rows.size(); ++row) {
                    const QString& rowText = rows.at(row);
                    if (rowText.isEmpty()) {
                        break;
                    }
                    const int slack = w - rowText.length();
                    const int startCol = (align == TextAlign::Left)    ? 0
                                          : (align == TextAlign::Right) ? slack
                                                                         : slack / 2;
                    for (int i = 0; i < rowText.length(); ++i) {
                        drawCellGlyph(painter, tileRect(x + startCol + i, y + row), rowText.at(i));
                    }
                }
            }
        }

        for (QTreeWidgetItem* item : collectComponents()) {
            if (!isButtonItem(item)) {
                continue;
            }
            const int x = item->data(0, kPosXRole).toInt();
            const int y = item->data(0, kPosYRole).toInt();
            const int w = std::max(1, item->data(0, kSizeWRole).toInt());
            const int h = std::max(1, item->data(0, kSizeHRole).toInt());

            for (int row = 0; row < h; ++row) {
                const bool edgeRow = (row == 0 || row == h - 1);
                for (int col = 0; col < w; ++col) {
                    const bool edgeCol = (col == 0 || col == w - 1);
                    if (!edgeRow && !edgeCol) {
                        continue;  // interior -- left hollow
                    }
                    painter.fillRect(tileRect(x + col, y + row), QColor(120, 90, 20));
                }
            }

            painter.setFont(glyphFont_);
            painter.setPen(Qt::white);
            const QString name = bareName(item);
            for (int i = 0; i < name.length() && i < w; ++i) {
                drawCellGlyph(painter, tileRect(x + i, y), name.at(i));
            }
        }

        for (QTreeWidgetItem* item : collectComponents()) {
            if (!isSliderItem(item)) {
                continue;
            }
            const int x = item->data(0, kPosXRole).toInt();
            const int y = item->data(0, kPosYRole).toInt();
            const int w = std::max(1, item->data(0, kSizeWRole).toInt());
            const int h = std::max(1, item->data(0, kSizeHRole).toInt());

            for (int row = 0; row < h; ++row) {
                for (int col = 0; col < w; ++col) {
                    painter.fillRect(tileRect(x + col, y + row), QColor(60, 100, 60));
                }
            }

            painter.setFont(glyphFont_);
            painter.setPen(Qt::white);
            const QString name = bareName(item);
            for (int i = 0; i < name.length() && i < w; ++i) {
                drawCellGlyph(painter, tileRect(x + i, y), name.at(i));
            }
        }

        for (QTreeWidgetItem* item : collectComponents()) {
            if (!isRectItem(item)) {
                continue;
            }
            const int x = item->data(0, kPosXRole).toInt();
            const int y = item->data(0, kPosYRole).toInt();
            const int w = std::max(1, item->data(0, kSizeWRole).toInt());
            const int h = std::max(1, item->data(0, kSizeHRole).toInt());

            const QRect region = tileRect(x, y).united(tileRect(x + w - 1, y + h - 1));
            painter.setPen(QPen(QColor(150, 110, 200), 1, Qt::DashLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(region.adjusted(0, 0, -1, -1));

            painter.setFont(glyphFont_);
            painter.setPen(QColor(190, 160, 230));
            const QString name = bareName(item);
            for (int i = 0; i < name.length() && i < w; ++i) {
                drawCellGlyph(painter, tileRect(x + i, y), name.at(i));
            }
        }

        if (showTileGridCheck_ && showTileGridCheck_->isChecked()) {
            const int cols = std::max(1, qRound(width() / tilePx_));
            const int rows = std::max(1, qRound(height() / tilePx_));
            const int stepX = std::max(1, tileGridWSpin_->value());
            const int stepY = std::max(1, tileGridHSpin_->value());
            painter.setPen(QPen(QColor(255, 255, 0, 160), 1));
            for (int col = stepX; col < cols; col += stepX) {
                const int lineX = tileRect(col, 0).left();
                painter.drawLine(lineX, 0, lineX, height());
            }
            for (int row = stepY; row < rows; row += stepY) {
                const int lineY = tileRect(0, row).top();
                painter.drawLine(0, lineY, width(), lineY);
            }
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            QTreeWidgetItem* hit = hitTest(event->pos());
            dragItem_ = hit;
            if (hit) {
                tree_->setCurrentItem(hit);
                dragAnchorCell_ = cellAt(event->pos());
                dragOriginX_ = hit->data(0, kPosXRole).toInt();
                dragOriginY_ = hit->data(0, kPosYRole).toInt();
            }
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (dragItem_ && (event->buttons() & Qt::LeftButton)) {
            const QPoint cell = cellAt(event->pos());
            const int newX = std::max(0, dragOriginX_ + (cell.x() - dragAnchorCell_.x()));
            const int newY = std::max(0, dragOriginY_ + (cell.y() - dragAnchorCell_.y()));
            dragItem_->setData(0, kPosXExprRole, QString::number(newX));
            dragItem_->setData(0, kPosYExprRole, QString::number(newY));
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        dragItem_ = nullptr;
        QWidget::mouseReleaseEvent(event);
    }


private:
    const QImage& glyphImage(QChar ch) const {
        auto it = glyphCache_.find(ch);
        if (it != glyphCache_.end()) {
            return it.value();
        }
        QImage image(naturalGlyphWidthPx_, naturalGlyphHeightPx_, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(glyphFont_);
        p.setPen(Qt::white);
        p.drawText(image.rect(), Qt::AlignCenter, QString(ch));
        p.end();
        return glyphCache_.insert(ch, image).value();
    }

    void drawCellGlyph(QPainter& painter, const QRect& cell, QChar ch) const {
        painter.drawImage(cell, glyphImage(ch));
    }

    QRect tileRect(int col, int row) const {
        const int cols = std::max(1, qRound(width() / tilePx_));
        const int rows = std::max(1, qRound(height() / tilePx_));
        const int left = qRound(col * tilePx_);
        const int top = qRound(row * tilePx_);
        const int right = (col >= cols - 1) ? width() : qRound((col + 1) * tilePx_);
        const int bottom = (row >= rows - 1) ? height() : qRound((row + 1) * tilePx_);
        return QRect(left, top, right - left, bottom - top);
    }

    QRect componentRect(int x, int y, int w, int h) const {
        return tileRect(x, y).united(tileRect(x + w - 1, y + h - 1));
    }

    QPoint cellAt(const QPoint& pos) const {
        const int cols = std::max(1, qRound(width() / tilePx_));
        const int rows = std::max(1, qRound(height() / tilePx_));
        const int col = std::clamp(static_cast<int>(pos.x() / tilePx_), 0, cols - 1);
        const int row = std::clamp(static_cast<int>(pos.y() / tilePx_), 0, rows - 1);
        return {col, row};
    }

    QVector<QTreeWidgetItem*> collectComponents() const {
        const QString target = targetCombo_->currentText();
        QVector<QTreeWidgetItem*> result;
        for (QTreeWidgetItem* item : collectComponentItems(tree_->invisibleRootItem())) {
            if (!isEffectivelyHidden(item, target)) {
                result.push_back(item);
            }
        }
        return result;
    }

    QTreeWidgetItem* hitTest(const QPoint& pos) const {
        const QPoint cell = cellAt(pos);
        auto contains = [&cell](QTreeWidgetItem* item) {
            const int x = item->data(0, kPosXRole).toInt();
            const int y = item->data(0, kPosYRole).toInt();
            const int w = std::max(1, item->data(0, kSizeWRole).toInt());
            const int h = std::max(1, item->data(0, kSizeHRole).toInt());
            return cell.x() >= x && cell.x() < x + w && cell.y() >= y && cell.y() < y + h;
        };
        QTreeWidgetItem* componentMatch = nullptr;
        QTreeWidgetItem* negSpaceMatch = nullptr;
        QTreeWidgetItem* rectMatch = nullptr;
        for (QTreeWidgetItem* item : collectComponents()) {
            if (!contains(item)) {
                continue;
            }
            if (isComponentItem(item)) {
                componentMatch = item;
            } else if (isRectItem(item)) {
                rectMatch = item;
            } else {
                negSpaceMatch = item;
            }
        }
        if (componentMatch) return componentMatch;
        return negSpaceMatch ? negSpaceMatch : rectMatch;
    }

    double tilePx_;
    QTreeWidget* tree_;
    QComboBox* targetCombo_;
    QCheckBox* showTileGridCheck_;
    QSpinBox* tileGridWSpin_;
    QSpinBox* tileGridHSpin_;
    QFont glyphFont_;
    int naturalGlyphWidthPx_ = 1;
    int naturalGlyphHeightPx_ = 1;
    mutable QHash<QChar, QImage> glyphCache_;
    QTreeWidgetItem* dragItem_ = nullptr;
    QPoint dragAnchorCell_;
    int dragOriginX_ = 0;
    int dragOriginY_ = 0;
};

struct Sidebar {
    QWidget* content;
    QTreeWidget* tree;
    QLineEdit* xEdit;
    QLineEdit* yEdit;
    QComboBox* targetCombo;

    QCheckBox* showTileGridCheck;
    QSpinBox* tileGridWSpin;
    QSpinBox* tileGridHSpin;

    std::function<QString()> sceneName;
    std::function<bool(const QString&)> loadScene;
    std::function<bool()> hasUnresolvedErrors;
    std::function<bool(const QString&, const QString&)> exportOneTarget;

    std::function<bool()> save;
    std::function<bool()> saveAs;
    std::function<bool()> confirmDiscard;

    std::function<QString()> displayName;
};

Sidebar createSidebar(UitkMainWindow* window, int maxTilesX, int maxTilesY, double tilePx,
                       std::function<void()> onTitleChanged) {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);

    auto* tree = new QTreeWidget(content);
    tree->setHeaderHidden(true);

    auto* rootItem = new QTreeWidgetItem(tree, QStringList{"scene"});
    tree->addTopLevelItem(rootItem);
    tree->expandItem(rootItem);
    tree->setCurrentItem(rootItem);

    QObject::connect(tree, &QTreeWidget::itemChanged, [](QTreeWidgetItem* item, int column) {
        if (column != 0 || !isPrefixedItem(item)) {
            return;
        }
        const QString prefix = requiredPrefixFor(item);
        QString text = item->text(0);
        if (!text.startsWith(prefix)) {
            text = prefix + text;
        }
        const QString base = text.mid(prefix.length());
        static const QRegularExpression kIdentRe(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
        bool valid = kIdentRe.match(base).hasMatch();
        if (valid) {
            for (QTreeWidgetItem* other : collectPrefixedItems(item->treeWidget()->invisibleRootItem())) {
                if (other != item && other->text(0) == text) {
                    valid = false;
                    break;
                }
            }
        }
        if (!valid) {
            const QString last = item->data(0, kLastValidNameRole).toString();
            if (item->text(0) != last) {
                item->setText(0, last);
            }
            return;
        }
        if (item->text(0) != text) {
            item->setText(0, text);
        }
        item->setData(0, kLastValidNameRole, text);
    });

    auto* quadrantCombo = new QComboBox(content);
    quadrantCombo->addItems({"UL", "UR", "BL", "BR"});
    quadrantCombo->setToolTip("Which quadrant of the 2x2 world grid the whole scene's tile positions "
                                "resolve into in-game: UR shifts every position one viewport width "
                                "right, BL one viewport height down, BR both. Ensuring the game's "
                                "VRAM and mirroring state matches is the caller's job.");

    auto* targetCombo = new QComboBox(content);
    targetCombo->addItems(kTargetNames);
    targetCombo->setToolTip("Which pnes backend this scene targets.");

    auto* linkerPrefixEdit = new QLineEdit(content);
    linkerPrefixEdit->setToolTip("Emitted immediately before every generated function definition that "
                                  "isn't marked AI -- e.g. a linker-section attribute -- so codegen places "
                                  "it wherever the linker expects it. Left empty, nothing is emitted. "
                                  "Only ever emitted when exporting for NES -- every other target's "
                                  "generated code never references it.");

    auto* bssPrefixEdit = new QLineEdit(content);
    bssPrefixEdit->setToolTip("Emitted immediately before a SingleChoice's own instance storage (and, on a "
                               "variadic-viewport target, its mutable options array), and before every "
                               "Slider's <Name>_amount byte -- e.g. a RAM-section "
                               "placement attribute. Left empty, nothing is emitted. Only ever emitted when "
                               "exporting for NES.");

    auto* dataPrefixEdit = new QLineEdit(content);
    dataPrefixEdit->setToolTip("Emitted immediately before a ctTextBox's own charmap-encoded row data -- e.g. "
                                "a ROM-section placement attribute (see demo/src/graphics/strings.hpp's "
                                "TITLE_DATA for the hand-written equivalent). Left empty, nothing is emitted. "
                                "Only ever emitted when exporting for NES.");

    auto* charmapEdit = new QLineEdit(content);
    charmapEdit->setToolTip("Default mapname of the charmap (tech::nes_str::charmap, technology.hpp) every "
                             "ctTextBox's row text -- and every rtTextBox's splitter byte -- is encoded "
                             "through, e.g. \"generic\" for "
                             "charmap_generic. charmap_<name> must already be defined and in scope wherever "
                             "the generated header is included. Left empty, text is emitted as a plain, "
                             "unencoded C string instead (unless a node's own Charmap Override sets one). "
                             "A textbox's Charmap Override property replaces this default for that node.");

    auto* specialIncludeEdit = new QLineEdit(content);
    specialIncludeEdit->setPlaceholderText("#include <game/saveData.hpp>");
    specialIncludeEdit->setToolTip("One line of C++ emitted verbatim as the last include in the generated "
                                    "header -- e.g. the header declaring whatever a split-out BSS block's "
                                    "Symbol Prefix names. Written as-is, never parsed. Left empty, nothing "
                                    "is emitted.");

    auto* bssSeparateCheck = new QCheckBox(content);
    bssSeparateCheck->setToolTip("Moves every Slider amount, SingleChoice option and the scene's button_state "
                                  "mask into a separate bss.hpp (no namespace, no include guards) that the "
                                  "project includes wherever that storage should live. The generated header "
                                  "declares a reference to each in its place, reached through Symbol Prefix.\n\n"
                                  "Every declaration in that file is `atomic`, and keeping it that way is what "
                                  "stops LTO folding a save struct in uncleared memory down to its zero "
                                  "initializer -- see the note bss.hpp carries.");

    auto* bssSymbolPrefixEdit = new QLineEdit(content);
    bssSymbolPrefixEdit->setPlaceholderText("saveData.config.");
    bssSymbolPrefixEdit->setEnabled(false);
    bssSymbolPrefixEdit->setToolTip("Pasted verbatim ahead of every split-out symbol's flattened name -- e.g. "
                                     "\"saveData.config.\" puts this scene's state at "
                                     "saveData.config.<scene>_<node>_<name>. Trailing dot (or ::, or nothing "
                                     "at all for plain globals) included as written.");
    QObject::connect(bssSeparateCheck, &QCheckBox::toggled, bssSymbolPrefixEdit, &QLineEdit::setEnabled);

    auto* showTileGridCheck = new QCheckBox(content);
    showTileGridCheck->setToolTip("Overlays grid lines on the canvas every N tiles (set below) -- an editor-only "
                                   "aid with no effect on exported code.");
    auto* tileGridWSpin = new QSpinBox(content);
    tileGridWSpin->setRange(1, std::max(1, maxTilesX));
    tileGridWSpin->setValue(1);
    tileGridWSpin->setSuffix(" tiles");
    tileGridWSpin->setToolTip("Grid overlay spacing, in tiles, along X.");
    auto* tileGridHSpin = new QSpinBox(content);
    tileGridHSpin->setRange(1, std::max(1, maxTilesY));
    tileGridHSpin->setValue(1);
    tileGridHSpin->setSuffix(" tiles");
    tileGridHSpin->setToolTip("Grid overlay spacing, in tiles, along Y.");

    auto currentPath = std::make_shared<QString>();
    auto dirty = std::make_shared<bool>(false);
    auto loading = std::make_shared<bool>(false);

    auto resolveAllPtr = std::make_shared<std::function<void()>>([] {});

    auto sceneName = [currentPath] {
        return currentPath->isEmpty() ? QStringLiteral("scene") : QFileInfo(*currentPath).completeBaseName();
    };

    auto displayName = [currentPath, dirty] {
        const QString name =
            currentPath->isEmpty() ? QStringLiteral("Untitled") : QFileInfo(*currentPath).fileName();
        return name + (*dirty ? QStringLiteral("*") : QString());
    };

    auto updateTitle = [rootItem, tree, sceneName, onTitleChanged] {
        {
            const QSignalBlocker blocker(tree);
            rootItem->setText(0, sceneName());
        }
        onTitleChanged();
    };
    updateTitle();

    QObject::connect(tree, &QTreeWidget::itemChanged, [dirty, loading, updateTitle](QTreeWidgetItem*, int) {
        if (!*loading) {
            *dirty = true;
            updateTitle();
        }
    });

    QObject::connect(tree, &QTreeWidget::itemChanged, [resolveAllPtr, loading](QTreeWidgetItem*, int) {
        if (!*loading) {
            (*resolveAllPtr)();
        }
    });

    auto doSaveAs = [window, rootItem, currentPath, dirty, updateTitle, quadrantCombo, targetCombo,
                     linkerPrefixEdit, bssPrefixEdit, dataPrefixEdit, charmapEdit, specialIncludeEdit,
                     bssSeparateCheck, bssSymbolPrefixEdit, showTileGridCheck,
                     tileGridWSpin, tileGridHSpin]() {
        QString path = QFileDialog::getSaveFileName(window, "Save Scene", QString(), "UI Scene (*.uis)");
        if (path.isEmpty()) {
            return false;
        }
        if (!path.endsWith(".uis", Qt::CaseInsensitive)) {
            path += ".uis";
        }
        if (!writeUisFile(path, rootItem, quadrantCombo->currentIndex(), targetCombo->currentText(),
                           linkerPrefixEdit->text(), bssPrefixEdit->text(),
                           dataPrefixEdit->text(), charmapEdit->text(), specialIncludeEdit->text(),
                           bssSeparateCheck->isChecked(), bssSymbolPrefixEdit->text(),
                           showTileGridCheck->isChecked(),
                           tileGridWSpin->value(), tileGridHSpin->value())) {
            QMessageBox::warning(window, "Save Failed", "Could not write file:\n" + path);
            return false;
        }
        *currentPath = path;
        *dirty = false;
        updateTitle();
        return true;
    };

    auto doSave = [rootItem, currentPath, dirty, updateTitle, doSaveAs, window, quadrantCombo, targetCombo,
                   linkerPrefixEdit, bssPrefixEdit, dataPrefixEdit, charmapEdit, specialIncludeEdit,
                   bssSeparateCheck, bssSymbolPrefixEdit, showTileGridCheck,
                   tileGridWSpin, tileGridHSpin]() {
        if (currentPath->isEmpty()) {
            return doSaveAs();
        }
        if (!writeUisFile(*currentPath, rootItem, quadrantCombo->currentIndex(), targetCombo->currentText(),
                           linkerPrefixEdit->text(), bssPrefixEdit->text(),
                           dataPrefixEdit->text(), charmapEdit->text(), specialIncludeEdit->text(),
                           bssSeparateCheck->isChecked(), bssSymbolPrefixEdit->text(),
                           showTileGridCheck->isChecked(),
                           tileGridWSpin->value(), tileGridHSpin->value())) {
            QMessageBox::warning(window, "Save Failed", "Could not write file:\n" + *currentPath);
            return false;
        }
        *dirty = false;
        updateTitle();
        return true;
    };

    auto confirmDiscard = [window, currentPath, dirty, doSave]() {
        if (!*dirty) {
            return true;
        }
        const QString name =
            currentPath->isEmpty() ? QStringLiteral("Untitled") : QFileInfo(*currentPath).fileName();
        const auto choice = QMessageBox::question(
            window, "Unsaved Changes", QString("Save changes to \"%1\" before continuing?").arg(name),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        if (choice == QMessageBox::Cancel) {
            return false;
        }
        return choice == QMessageBox::Discard || doSave();
    };

    auto loadSceneFromFile = [tree, rootItem, currentPath, dirty, loading, updateTitle, resolveAllPtr,
                               quadrantCombo, targetCombo, linkerPrefixEdit, bssPrefixEdit,
                               dataPrefixEdit, charmapEdit, specialIncludeEdit, bssSeparateCheck,
                               bssSymbolPrefixEdit, showTileGridCheck, tileGridWSpin,
                               tileGridHSpin](const QString& path) -> bool {
        QJsonArray nodes;
        int quadrant = 0;
        QString target;
        QString linkerPrefix;
        QString bssPrefix;
        QString dataPrefix;
        QString charmap;
        QString specialInclude;
        bool bssSeparate = false;
        QString bssSymbolPrefix;
        bool showTileGrid = false;
        int tileGridW = 8;
        int tileGridH = 8;
        if (!parseUisFile(path, nodes, quadrant, target, linkerPrefix, bssPrefix, dataPrefix, charmap,
                           specialInclude, bssSeparate, bssSymbolPrefix, showTileGrid, tileGridW,
                           tileGridH)) {
            return false;
        }
        const int targetIndex = std::max(0, static_cast<int>(kTargetNames.indexOf(target)));
        *loading = true;
        qDeleteAll(rootItem->takeChildren());
        for (const QJsonValue& node : nodes) {
            deserializeNode(rootItem, node.toObject());
        }
        quadrantCombo->setCurrentIndex(quadrant);
        targetCombo->setCurrentIndex(targetIndex);
        linkerPrefixEdit->setText(linkerPrefix);
        bssPrefixEdit->setText(bssPrefix);
        dataPrefixEdit->setText(dataPrefix);
        charmapEdit->setText(charmap);
        specialIncludeEdit->setText(specialInclude);
        bssSeparateCheck->setChecked(bssSeparate);
        bssSymbolPrefixEdit->setText(bssSymbolPrefix);
        showTileGridCheck->setChecked(showTileGrid);
        tileGridWSpin->setValue(std::min(tileGridW, tileGridWSpin->maximum()));
        tileGridHSpin->setValue(std::min(tileGridH, tileGridHSpin->maximum()));
        *loading = false;
        (*resolveAllPtr)();
        tree->expandItem(rootItem);
        *currentPath = path;
        *dirty = false;
        updateTitle();
        return true;
    };

    auto hasUnresolvedErrors = [rootItem]() {
        for (const QTreeWidgetItem* item : collectComponentItems(rootItem)) {
            if (item->data(0, kErrorRole).toBool()) return true;
        }
        return false;
    };

    // Export goes through uitk-core, the same code the uitk CLI runs.
    auto exportOneTarget = [rootItem, quadrantCombo, targetCombo, linkerPrefixEdit, bssPrefixEdit,
                             dataPrefixEdit, charmapEdit, specialIncludeEdit, bssSeparateCheck,
                             bssSymbolPrefixEdit, sceneName](const QString& dir, const QString& target) -> bool {
        uitk::Scene scene;
        for (int i = 0; i < rootItem->childCount(); ++i) appendSceneNode(*scene.root, rootItem->child(i));
        scene.quadrant = quadrantCombo->currentIndex();
        scene.target = toStd(targetCombo->currentText());
        scene.linkerPrefix = toStd(linkerPrefixEdit->text());
        scene.bssPrefix = toStd(bssPrefixEdit->text());
        scene.dataPrefix = toStd(dataPrefixEdit->text());
        scene.charmap = toStd(charmapEdit->text());
        scene.specialInclude = toStd(specialIncludeEdit->text());
        scene.bssSeparate = bssSeparateCheck->isChecked();
        scene.bssSymbolPrefix = toStd(bssSymbolPrefixEdit->text());
        const uitk::EditorResolve editor = uitk::resolveForEditor(scene);
        return uitk::exportTarget(scene, toStd(dir), toStd(target), toStd(sceneName()), editor.values);
    };


    auto markDirtyFromCombo = [dirty, loading, updateTitle] {
        if (!*loading) {
            *dirty = true;
            updateTitle();
        }
    };
    QObject::connect(quadrantCombo, qOverload<int>(&QComboBox::currentIndexChanged),
                      [markDirtyFromCombo](int) { markDirtyFromCombo(); });
    QObject::connect(targetCombo, qOverload<int>(&QComboBox::currentIndexChanged),
                      [markDirtyFromCombo](int) { markDirtyFromCombo(); });
    QObject::connect(linkerPrefixEdit, &QLineEdit::textChanged,
                      [markDirtyFromCombo](const QString&) { markDirtyFromCombo(); });
    QObject::connect(bssPrefixEdit, &QLineEdit::textChanged,
                      [markDirtyFromCombo](const QString&) { markDirtyFromCombo(); });
    QObject::connect(dataPrefixEdit, &QLineEdit::textChanged,
                      [markDirtyFromCombo](const QString&) { markDirtyFromCombo(); });
    QObject::connect(charmapEdit, &QLineEdit::textChanged,
                      [markDirtyFromCombo](const QString&) { markDirtyFromCombo(); });
    QObject::connect(specialIncludeEdit, &QLineEdit::textChanged,
                      [markDirtyFromCombo](const QString&) { markDirtyFromCombo(); });
    QObject::connect(bssSeparateCheck, &QCheckBox::toggled, [markDirtyFromCombo](bool) { markDirtyFromCombo(); });
    QObject::connect(bssSymbolPrefixEdit, &QLineEdit::textChanged,
                      [markDirtyFromCombo](const QString&) { markDirtyFromCombo(); });
    QObject::connect(showTileGridCheck, &QCheckBox::toggled, [markDirtyFromCombo](bool) { markDirtyFromCombo(); });
    QObject::connect(tileGridWSpin, qOverload<int>(&QSpinBox::valueChanged),
                      [markDirtyFromCombo](int) { markDirtyFromCombo(); });
    QObject::connect(tileGridHSpin, qOverload<int>(&QSpinBox::valueChanged),
                      [markDirtyFromCombo](int) { markDirtyFromCombo(); });

    auto* properties = new QWidget(content);
    auto* posXEdit = new QLineEdit(properties);
    auto* posYEdit = new QLineEdit(properties);
    auto* sizeWEdit = new QLineEdit(properties);
    auto* sizeHEdit = new QLineEdit(properties);
    auto* alignCombo = new QComboBox(properties);
    auto* textEdit = new QLineEdit(properties);
    auto* splitterEdit = new QLineEdit(properties);
    auto* charmapOverrideEdit = new QLineEdit(properties);
    auto* provideErasingCheck = new QCheckBox(properties);
    auto* defaultOptionSpin = new QSpinBox(properties);
    defaultOptionSpin->setRange(0, 255);
    defaultOptionSpin->setToolTip("Which option (0-based, in tree order) this SingleChoice starts on.\n"
                                    "Clamped to the number of option children it actually has on export.");

    auto* buttonDefaultEnabledCheck = new QCheckBox(properties);
    auto* buttonToggleableCheck = new QCheckBox(properties);
    auto* buttonHasBoxCheck = new QCheckBox(properties);
    buttonDefaultEnabledCheck->setToolTip("Whether the scene starts with this button Enabled or Disabled.");
    buttonToggleableCheck->setToolTip("Also generate a Toggle_<Name>() that flips and returns the enabled flag.");
    buttonHasBoxCheck->setToolTip("Also generate a <Name>_box (vec2<u8>) constant with this button's Size X/Y.\n"
                                   "Leave unchecked if your Draw()/etc. implementation has "
                                   "no use for its own footprint (e.g. a fixed-size sprite).");

    auto* choiceVerticalCheck = new QCheckBox(properties);
    choiceVerticalCheck->setToolTip("Vertical: the options are a stacked list, stepped with UP/DOWN.\n"
                                     "Unchecked: a row, stepped with LEFT/RIGHT. Inside a Canvas, set this\n"
                                     "to the opposite of the Canvas's own axis so both can be moved.");

    auto* choiceHasRectCheck = new QCheckBox(properties);
    choiceHasRectCheck->setToolTip("Also generate a <Name>::rect covering every option this target shows.\n"
                                    "Leave unchecked unless something measures the menu as a whole -- on a\n"
                                    "runtime-viewport target it costs six bytes and a fold in Make(). Implied,\n"
                                    "whatever this says, when the menu sits inside a Canvas.");

    auto* canvasVerticalCheck = new QCheckBox(properties);
    canvasVerticalCheck->setToolTip("Vertical: focus steps with UP/DOWN and everything else (including\n"
                                     "LEFT/RIGHT) reaches the focused component. Unchecked: focus steps\n"
                                     "with LEFT/RIGHT instead, and UP/DOWN fall through. Either way, a\n"
                                     "component nested here wants the opposite axis to this one.");

    auto* sliderVerticalCheck = new QCheckBox(properties);
    sliderVerticalCheck->setToolTip("Vertical: the handle moves with UP/DOWN, a track down a column --\n"
                                     "your Draw()/DrawChange() measure the range off Size Y. Unchecked:\n"
                                     "LEFT/RIGHT along a row, measured off Size X. Inside a Canvas, set\n"
                                     "this to the opposite of the Canvas's own axis so both can be moved.");

    auto* hideTargetsButton = new QPushButton(properties);
    auto* hideTargetsMenu = new QMenu(hideTargetsButton);
    QVector<QAction*> hideTargetActions;
    for (const QString& name : kTargetNames) {
        QAction* action = hideTargetsMenu->addAction(name);
        action->setCheckable(true);
        hideTargetActions.push_back(action);
    }
    hideTargetsMenu->addSeparator();
    for (const char* build : {kBuildDebug, kBuildRelease}) {
        QAction* action = hideTargetsMenu->addAction(build);
        action->setCheckable(true);
        hideTargetActions.push_back(action);
    }
    hideTargetsButton->setMenu(hideTargetsMenu);
    hideTargetsButton->setToolTip("Hide this node (and its children) whenever the scene's current "
                                   "Target is one of the checked platforms.\n"
                                   "Debug/Release gate its generated code behind #ifndef/#ifdef NDEBUG;\n"
                                   "both checked emits nothing. The editor canvas ignores them.");

    auto updateHideButtonSummary = [](QPushButton* button, const QVector<QAction*>& actions) {
        QStringList checked;
        for (QAction* action : actions) {
            if (action->isChecked()) checked << action->text();
        }
        button->setText(checked.isEmpty() ? QStringLiteral("(none)") : checked.join(QStringLiteral(", ")));
    };
    auto suppressHideWrite = std::make_shared<bool>(false);

    const QString exprHint = "A number, or a formula like Other.pos.x + 1.\n"
                              "Operators: + - * / << >> and parentheses.\n"
                              "VIEWPORT_TX/TY = viewport size in tiles, VIEWPORT_PX/PY = in pixels.\n"
                              "PANEL1_X/Y/TX/TY = the lower panel's rect in tiles (dual-screen targets).\n"
                              "Other.textSize / this.textSize = that textbox's text length in tiles.\n"
                              "'this' refers to the node the formula is on, e.g. this.textSize.";
    posXEdit->setToolTip(exprHint);
    posYEdit->setToolTip(exprHint);
    sizeWEdit->setToolTip(exprHint);
    sizeHEdit->setToolTip(exprHint);
    alignCombo->addItems({"Left", "Center", "Right"});
    splitterEdit->setMaxLength(1);
    splitterEdit->setToolTip("The single character that marks a word boundary when wrapping text "
                              "onto the next row (default: space).");
    charmapOverrideEdit->setToolTip("Charmap mapname (tech::nes_str::charmap, technology.hpp) to encode this "
                                     "node's row text/splitter through, in place of the scene's Default "
                                     "Charmap.\n"
                                     "Leave blank to use the scene's Default Charmap.");
    provideErasingCheck->setToolTip("Also generate an Erase_<Name>() function that blanks this box's whole "
                                     "footprint with its charmap's ' ' tile, via ppu::WriteRepeatedToNameTable.");

    auto* propertiesLayout = new QVBoxLayout(properties);
    propertiesLayout->setContentsMargins(0, 0, 0, 0);

    auto* geometryGroup = new QGroupBox("Geometry", properties);
    auto* geometryForm = new QFormLayout(geometryGroup);
    geometryForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    geometryForm->addRow("Position X", posXEdit);
    geometryForm->addRow("Position Y", posYEdit);
    geometryForm->addRow("Size X", sizeWEdit);
    geometryForm->addRow("Size Y", sizeHEdit);

    auto* componentGroup = new QGroupBox("Properties", properties);
    auto* componentForm = new QFormLayout(componentGroup);
    componentForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    componentForm->addRow("Alignment", alignCombo);
    componentForm->addRow("Text", textEdit);
    componentForm->addRow("Splitter", splitterEdit);
    componentForm->addRow("Charmap Override", charmapOverrideEdit);

    auto* choiceGroup = new QGroupBox("Choice", properties);
    auto* choiceForm = new QFormLayout(choiceGroup);
    choiceForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    choiceForm->addRow("Default Option", defaultOptionSpin);
    choiceForm->addRow("Vertical", choiceVerticalCheck);
    choiceForm->addRow("Provide Bounds", choiceHasRectCheck);

    auto* canvasGroup = new QGroupBox("Canvas", properties);
    auto* canvasForm = new QFormLayout(canvasGroup);
    canvasForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    canvasForm->addRow("Vertical", canvasVerticalCheck);

    auto* sliderGroup = new QGroupBox("Slider", properties);
    auto* sliderForm = new QFormLayout(sliderGroup);
    sliderForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    sliderForm->addRow("Vertical", sliderVerticalCheck);

    auto* buttonGroup = new QGroupBox("Button", properties);
    auto* buttonForm = new QFormLayout(buttonGroup);
    buttonForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    buttonForm->addRow("Default Enabled", buttonDefaultEnabledCheck);
    buttonForm->addRow("Toggleable", buttonToggleableCheck);
    buttonForm->addRow("Has Box", buttonHasBoxCheck);

    auto* erasingGroup = new QGroupBox("Erasing", properties);
    auto* erasingForm = new QFormLayout(erasingGroup);
    erasingForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    erasingForm->addRow("Provide Erasing", provideErasingCheck);

    auto* visibilityGroup = new QGroupBox("Visibility", properties);
    auto* visibilityForm = new QFormLayout(visibilityGroup);
    visibilityForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    visibilityForm->addRow("Hide on Target", hideTargetsButton);

    propertiesLayout->addWidget(geometryGroup);
    propertiesLayout->addWidget(componentGroup);
    propertiesLayout->addWidget(erasingGroup);
    propertiesLayout->addWidget(choiceGroup);
    propertiesLayout->addWidget(canvasGroup);
    propertiesLayout->addWidget(sliderGroup);
    propertiesLayout->addWidget(buttonGroup);
    propertiesLayout->addWidget(visibilityGroup);
    properties->setVisible(false);

    auto populateFrom = [posXEdit, posYEdit, sizeWEdit, sizeHEdit, alignCombo, textEdit, splitterEdit,
                         charmapOverrideEdit, provideErasingCheck, defaultOptionSpin, choiceVerticalCheck,
                         choiceHasRectCheck, canvasVerticalCheck, sliderVerticalCheck,
                         buttonDefaultEnabledCheck,
                         buttonToggleableCheck, buttonHasBoxCheck, hideTargetsButton,
                         hideTargetActions, updateHideButtonSummary,
                         suppressHideWrite](QTreeWidgetItem* item) {
        const QSignalBlocker bx(posXEdit);
        const QSignalBlocker by(posYEdit);
        const QSignalBlocker bw(sizeWEdit);
        const QSignalBlocker bh(sizeHEdit);
        const QSignalBlocker ba(alignCombo);
        const QSignalBlocker bt(textEdit);
        const QSignalBlocker bs(splitterEdit);
        const QSignalBlocker bc(charmapOverrideEdit);
        const QSignalBlocker be(provideErasingCheck);
        const QSignalBlocker bd(defaultOptionSpin);
        const QSignalBlocker bscv(choiceVerticalCheck);
        const QSignalBlocker bscr(choiceHasRectCheck);
        const QSignalBlocker bcv(canvasVerticalCheck);
        const QSignalBlocker bsv(sliderVerticalCheck);
        const QSignalBlocker bbe(buttonDefaultEnabledCheck);
        const QSignalBlocker bbt(buttonToggleableCheck);
        const QSignalBlocker bbb(buttonHasBoxCheck);
        auto exprOr = [item](int exprRole, int fallback) {
            const QString s = item->data(0, exprRole).toString();
            return s.isEmpty() ? QString::number(fallback) : s;
        };
        posXEdit->setText(exprOr(kPosXExprRole, 0));
        posYEdit->setText(exprOr(kPosYExprRole, 0));
        sizeWEdit->setText(exprOr(kSizeWExprRole, 1));
        sizeHEdit->setText(exprOr(kSizeHExprRole, 1));
        alignCombo->setCurrentIndex(item->data(0, kAlignRole).toInt());
        textEdit->setText(item->data(0, kTextContentRole).toString());
        const QString splitter = item->data(0, kSplitterRole).toString();
        splitterEdit->setText(splitter.isEmpty() ? QStringLiteral(" ") : splitter);
        charmapOverrideEdit->setText(item->data(0, kCharmapOverrideRole).toString());
        provideErasingCheck->setChecked(item->data(0, kProvideErasingRole).toBool());
        defaultOptionSpin->setValue(item->data(0, kDefaultOptionRole).toInt());
        choiceVerticalCheck->setChecked(item->data(0, kSingleChoiceVerticalRole).toBool());
        choiceHasRectCheck->setChecked(item->data(0, kSingleChoiceHasRectRole).toBool());
        canvasVerticalCheck->setChecked(item->data(0, kCanvasVerticalRole).toBool());
        sliderVerticalCheck->setChecked(item->data(0, kSliderVerticalRole).toBool());
        buttonDefaultEnabledCheck->setChecked(item->data(0, kButtonDefaultEnabledRole).toBool());
        buttonToggleableCheck->setChecked(item->data(0, kButtonToggleableRole).toBool());
        buttonHasBoxCheck->setChecked(item->data(0, kButtonHasBoxRole).toBool());

        *suppressHideWrite = true;
        const QStringList hideTargets = item->data(0, kHideTargetsRole).toStringList();
        for (QAction* action : hideTargetActions) {
            action->setChecked(hideTargets.contains(action->text()));
        }
        *suppressHideWrite = false;
        updateHideButtonSummary(hideTargetsButton, hideTargetActions);
    };

    auto updateErrorHighlight = [posXEdit, posYEdit, sizeWEdit, sizeHEdit](QTreeWidgetItem* item) {
        const int mask = item ? item->data(0, kErrorMaskRole).toInt() : 0;
        static const QString kErrorStyle = QStringLiteral("border: 1px solid red;");
        posXEdit->setStyleSheet((mask & 1) ? kErrorStyle : QString());
        posYEdit->setStyleSheet((mask & 2) ? kErrorStyle : QString());
        sizeWEdit->setStyleSheet((mask & 4) ? kErrorStyle : QString());
        sizeHEdit->setStyleSheet((mask & 8) ? kErrorStyle : QString());
    };

    QObject::connect(
        tree, &QTreeWidget::currentItemChanged,
        [properties, geometryGroup, componentGroup, erasingGroup, choiceGroup, canvasGroup, sliderGroup,
         buttonGroup, visibilityGroup, populateFrom,
         updateErrorHighlight](QTreeWidgetItem* current, QTreeWidgetItem*) {
            const bool selected = isPrefixedItem(current);
            properties->setVisible(selected);
            geometryGroup->setVisible(isGeometryItem(current));
            componentGroup->setVisible(isComponentItem(current));
            erasingGroup->setVisible(isCtTextBoxItem(current));
            choiceGroup->setVisible(isSingleChoiceItem(current));
            canvasGroup->setVisible(isCanvasItem(current));
            sliderGroup->setVisible(isSliderItem(current));
            buttonGroup->setVisible(isButtonItem(current));
            visibilityGroup->setVisible(selected);
            if (selected) {
                populateFrom(current);
                updateErrorHighlight(current);
            }
        });

    QObject::connect(
        tree, &QTreeWidget::itemChanged,
        [tree, populateFrom, updateErrorHighlight, posXEdit, posYEdit, sizeWEdit, sizeHEdit, textEdit,
         splitterEdit, charmapOverrideEdit, provideErasingCheck, defaultOptionSpin, choiceVerticalCheck,
         choiceHasRectCheck, canvasVerticalCheck, sliderVerticalCheck, buttonDefaultEnabledCheck,
         buttonToggleableCheck, buttonHasBoxCheck](QTreeWidgetItem* item, int column) {
            if (column != 0 || item != tree->currentItem() || !isPrefixedItem(item)) {
                return;
            }
            updateErrorHighlight(item);
            if (posXEdit->hasFocus() || posYEdit->hasFocus() || sizeWEdit->hasFocus() || sizeHEdit->hasFocus() ||
                textEdit->hasFocus() || splitterEdit->hasFocus() || charmapOverrideEdit->hasFocus() ||
                provideErasingCheck->hasFocus() || defaultOptionSpin->hasFocus() ||
                choiceVerticalCheck->hasFocus() || choiceHasRectCheck->hasFocus() ||
                canvasVerticalCheck->hasFocus() || sliderVerticalCheck->hasFocus() ||
                buttonDefaultEnabledCheck->hasFocus() ||
                buttonToggleableCheck->hasFocus() || buttonHasBoxCheck->hasFocus()) {
                return;
            }
            populateFrom(item);
        });

    auto writeToSelection = [tree](int exprRole, const QString& value) {
        QTreeWidgetItem* item = tree->currentItem();
        if (isGeometryItem(item)) {
            item->setData(0, exprRole, value);
        }
    };
    QObject::connect(posXEdit, &QLineEdit::editingFinished,
                      [writeToSelection, posXEdit] { writeToSelection(kPosXExprRole, posXEdit->text()); });
    QObject::connect(posYEdit, &QLineEdit::editingFinished,
                      [writeToSelection, posYEdit] { writeToSelection(kPosYExprRole, posYEdit->text()); });
    QObject::connect(sizeWEdit, &QLineEdit::editingFinished,
                      [writeToSelection, sizeWEdit] { writeToSelection(kSizeWExprRole, sizeWEdit->text()); });
    QObject::connect(sizeHEdit, &QLineEdit::editingFinished,
                      [writeToSelection, sizeHEdit] { writeToSelection(kSizeHExprRole, sizeHEdit->text()); });
    QObject::connect(alignCombo, qOverload<int>(&QComboBox::currentIndexChanged), [tree](int v) {
        QTreeWidgetItem* item = tree->currentItem();
        if (isComponentItem(item)) {
            item->setData(0, kAlignRole, v);
        }
    });
    QObject::connect(textEdit, &QLineEdit::editingFinished, [tree, textEdit] {
        QTreeWidgetItem* item = tree->currentItem();
        if (isComponentItem(item)) {
            item->setData(0, kTextContentRole, textEdit->text());
        }
    });
    QObject::connect(splitterEdit, &QLineEdit::editingFinished, [tree, splitterEdit] {
        QTreeWidgetItem* item = tree->currentItem();
        if (isComponentItem(item)) {
            const QString text = splitterEdit->text();
            item->setData(0, kSplitterRole, text.isEmpty() ? QStringLiteral(" ") : text);
        }
    });
    QObject::connect(charmapOverrideEdit, &QLineEdit::editingFinished, [tree, charmapOverrideEdit] {
        QTreeWidgetItem* item = tree->currentItem();
        if (isComponentItem(item)) {
            item->setData(0, kCharmapOverrideRole, charmapOverrideEdit->text().trimmed());
        }
    });
    QObject::connect(provideErasingCheck, &QCheckBox::toggled, [tree](bool checked) {
        QTreeWidgetItem* item = tree->currentItem();
        if (isCtTextBoxItem(item)) {
            item->setData(0, kProvideErasingRole, checked);
        }
    });
    QObject::connect(defaultOptionSpin, qOverload<int>(&QSpinBox::valueChanged), [tree](int v) {
        QTreeWidgetItem* item = tree->currentItem();
        if (isSingleChoiceItem(item)) {
            item->setData(0, kDefaultOptionRole, v);
        }
    });
    QObject::connect(choiceVerticalCheck, &QCheckBox::toggled, [tree](bool checked) {
        QTreeWidgetItem* item = tree->currentItem();
        if (isSingleChoiceItem(item)) {
            item->setData(0, kSingleChoiceVerticalRole, checked);
        }
    });
    QObject::connect(choiceHasRectCheck, &QCheckBox::toggled, [tree](bool checked) {
        QTreeWidgetItem* item = tree->currentItem();
        if (isSingleChoiceItem(item)) {
            item->setData(0, kSingleChoiceHasRectRole, checked);
        }
    });
    QObject::connect(canvasVerticalCheck, &QCheckBox::toggled, [tree](bool checked) {
        QTreeWidgetItem* item = tree->currentItem();
        if (isCanvasItem(item)) {
            item->setData(0, kCanvasVerticalRole, checked);
        }
    });
    QObject::connect(sliderVerticalCheck, &QCheckBox::toggled, [tree](bool checked) {
        QTreeWidgetItem* item = tree->currentItem();
        if (isSliderItem(item)) {
            item->setData(0, kSliderVerticalRole, checked);
        }
    });
    QObject::connect(buttonDefaultEnabledCheck, &QCheckBox::toggled, [tree](bool checked) {
        QTreeWidgetItem* item = tree->currentItem();
        if (isButtonItem(item)) {
            item->setData(0, kButtonDefaultEnabledRole, checked);
        }
    });
    QObject::connect(buttonToggleableCheck, &QCheckBox::toggled, [tree](bool checked) {
        QTreeWidgetItem* item = tree->currentItem();
        if (isButtonItem(item)) {
            item->setData(0, kButtonToggleableRole, checked);
        }
    });
    QObject::connect(buttonHasBoxCheck, &QCheckBox::toggled, [tree](bool checked) {
        QTreeWidgetItem* item = tree->currentItem();
        if (isButtonItem(item)) {
            item->setData(0, kButtonHasBoxRole, checked);
        }
    });
    auto writeHideSelection = [tree, suppressHideWrite](int role, QPushButton* button,
                                                          const QVector<QAction*>& actions,
                                                          const std::function<void(QPushButton*, const QVector<QAction*>&)>& updateSummary) {
        if (*suppressHideWrite) {
            return;
        }
        QTreeWidgetItem* item = tree->currentItem();
        if (!isPrefixedItem(item)) {
            return;
        }
        QStringList checked;
        for (QAction* action : actions) {
            if (action->isChecked()) checked << action->text();
        }
        item->setData(0, role, checked);
        updateSummary(button, actions);
    };
    for (QAction* action : hideTargetActions) {
        QObject::connect(action, &QAction::toggled, [writeHideSelection, hideTargetsButton, hideTargetActions,
                                                       updateHideButtonSummary](bool) {
            writeHideSelection(kHideTargetsRole, hideTargetsButton, hideTargetActions, updateHideButtonSummary);
        });
    }
    auto textBoxCounter = std::make_shared<int>(1);
    auto addTextBoxNode = [textBoxCounter](QTreeWidgetItem* parent, const char* kind, const QString& prefix) {
        const QString name = prefix + "Textbox" + QString::number((*textBoxCounter)++);
        auto* child = new QTreeWidgetItem(parent, QStringList{name});
        child->setFlags(child->flags() | Qt::ItemIsEditable);
        child->setData(0, kKindRole, QString(kind));
        child->setData(0, kTextContentRole, QString());
        child->setData(0, kPosXExprRole, QStringLiteral("0"));
        child->setData(0, kPosYExprRole, QStringLiteral("0"));
        child->setData(0, kSizeWExprRole, QStringLiteral("1"));
        child->setData(0, kSizeHExprRole, QStringLiteral("1"));
        child->setData(0, kPosXRole, 0);
        child->setData(0, kPosYRole, 0);
        child->setData(0, kSizeWRole, 1);
        child->setData(0, kSizeHRole, 1);
        child->setData(0, kAlignRole, static_cast<int>(TextAlign::Left));
        child->setData(0, kSplitterRole, QStringLiteral(" "));
        child->setData(0, kLastValidNameRole, name);
        parent->setExpanded(true);
        return child;
    };
    auto addCtTextBoxNode = [addTextBoxNode](QTreeWidgetItem* parent) {
        return addTextBoxNode(parent, kCtTextBoxKind, QString(kCtTextBoxPrefix));
    };
    auto addRtTextBoxNode = [addTextBoxNode](QTreeWidgetItem* parent) {
        return addTextBoxNode(parent, kRtTextBoxKind, QString(kRtTextBoxPrefix));
    };

    auto negSpaceCounter = std::make_shared<int>(1);
    auto addNegativeSpaceNode = [negSpaceCounter](QTreeWidgetItem* parent) {
        const QString name = QString(kNegSpacePrefix) + "NegativeSpace" + QString::number((*negSpaceCounter)++);
        auto* child = new QTreeWidgetItem(parent, QStringList{name});
        child->setFlags(child->flags() | Qt::ItemIsEditable);
        child->setData(0, kKindRole, QString(kNegSpaceKind));
        child->setData(0, kPosXExprRole, QStringLiteral("0"));
        child->setData(0, kPosYExprRole, QStringLiteral("0"));
        child->setData(0, kSizeWExprRole, QStringLiteral("1"));
        child->setData(0, kSizeHExprRole, QStringLiteral("1"));
        child->setData(0, kPosXRole, 0);
        child->setData(0, kPosYRole, 0);
        child->setData(0, kSizeWRole, 1);
        child->setData(0, kSizeHRole, 1);
        child->setData(0, kLastValidNameRole, name);
        parent->setExpanded(true);
        return child;
    };

    auto rectCounter = std::make_shared<int>(1);
    auto addRectNode = [rectCounter](QTreeWidgetItem* parent) {
        const QString name = QString(kRectPrefix) + "Rect" + QString::number((*rectCounter)++);
        auto* child = new QTreeWidgetItem(parent, QStringList{name});
        child->setFlags(child->flags() | Qt::ItemIsEditable);
        child->setData(0, kKindRole, QString(kRectKind));
        child->setData(0, kPosXExprRole, QStringLiteral("0"));
        child->setData(0, kPosYExprRole, QStringLiteral("0"));
        child->setData(0, kSizeWExprRole, QStringLiteral("1"));
        child->setData(0, kSizeHExprRole, QStringLiteral("1"));
        child->setData(0, kPosXRole, 0);
        child->setData(0, kPosYRole, 0);
        child->setData(0, kSizeWRole, 1);
        child->setData(0, kSizeHRole, 1);
        child->setData(0, kLastValidNameRole, name);
        parent->setExpanded(true);
        return child;
    };

    auto singleChoiceCounter = std::make_shared<int>(1);
    auto addSingleChoiceNode = [singleChoiceCounter](QTreeWidgetItem* parent) {
        const QString name = QString(kSingleChoicePrefix) + "SingleChoice" + QString::number((*singleChoiceCounter)++);
        auto* child = new QTreeWidgetItem(parent, QStringList{name});
        child->setFlags(child->flags() | Qt::ItemIsEditable);
        child->setData(0, kKindRole, QString(kSingleChoiceKind));
        child->setData(0, kSingleChoiceVerticalRole, true);
        child->setData(0, kSingleChoiceHasRectRole, false);
        child->setData(0, kLastValidNameRole, name);
        parent->setExpanded(true);
        return child;
    };

    auto canvasCounter = std::make_shared<int>(1);
    auto addCanvasNode = [canvasCounter](QTreeWidgetItem* parent) {
        const QString name = QString(kCanvasPrefix) + "Canvas" + QString::number((*canvasCounter)++);
        auto* child = new QTreeWidgetItem(parent, QStringList{name});
        child->setFlags(child->flags() | Qt::ItemIsEditable);
        child->setData(0, kKindRole, QString(kCanvasKind));
        child->setData(0, kCanvasVerticalRole, true);
        child->setData(0, kLastValidNameRole, name);
        parent->setExpanded(true);
        return child;
    };

    auto buttonCounter = std::make_shared<int>(1);
    auto addButtonNode = [buttonCounter](QTreeWidgetItem* parent) {
        const QString name = QString(kButtonPrefix) + "Button" + QString::number((*buttonCounter)++);
        auto* child = new QTreeWidgetItem(parent, QStringList{name});
        child->setFlags(child->flags() | Qt::ItemIsEditable);
        child->setData(0, kKindRole, QString(kButtonKind));
        child->setData(0, kPosXExprRole, QStringLiteral("0"));
        child->setData(0, kPosYExprRole, QStringLiteral("0"));
        child->setData(0, kSizeWExprRole, QStringLiteral("1"));
        child->setData(0, kSizeHExprRole, QStringLiteral("1"));
        child->setData(0, kPosXRole, 0);
        child->setData(0, kPosYRole, 0);
        child->setData(0, kSizeWRole, 1);
        child->setData(0, kSizeHRole, 1);
        child->setData(0, kButtonDefaultEnabledRole, true);
        child->setData(0, kButtonToggleableRole, false);
        child->setData(0, kButtonHasBoxRole, true);
        child->setData(0, kLastValidNameRole, name);
        parent->setExpanded(true);
        return child;
    };

    auto sliderCounter = std::make_shared<int>(1);
    auto addSliderNode = [sliderCounter](QTreeWidgetItem* parent) {
        const QString name = QString(kSliderPrefix) + "Slider" + QString::number((*sliderCounter)++);
        auto* child = new QTreeWidgetItem(parent, QStringList{name});
        child->setFlags(child->flags() | Qt::ItemIsEditable);
        child->setData(0, kKindRole, QString(kSliderKind));
        child->setData(0, kSliderVerticalRole, false);
        child->setData(0, kPosXExprRole, QStringLiteral("0"));
        child->setData(0, kPosYExprRole, QStringLiteral("0"));
        child->setData(0, kSizeWExprRole, QStringLiteral("1"));
        child->setData(0, kSizeHExprRole, QStringLiteral("1"));
        child->setData(0, kPosXRole, 0);
        child->setData(0, kPosYRole, 0);
        child->setData(0, kSizeWRole, 1);
        child->setData(0, kSizeHRole, 1);
        child->setData(0, kLastValidNameRole, name);
        parent->setExpanded(true);
        return child;
    };

    auto deleteNode = [rootItem, dirty, updateTitle, resolveAllPtr](QTreeWidgetItem* item) {
        if (!item || item == rootItem) {
            return;
        }
        delete item;
        *dirty = true;
        updateTitle();
        (*resolveAllPtr)();
    };

    auto* deleteShortcut = new QShortcut(QKeySequence::Delete, tree);
    deleteShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(deleteShortcut, &QShortcut::activated,
                      [tree, deleteNode] { deleteNode(tree->currentItem()); });

    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(
        tree, &QTreeWidget::customContextMenuRequested,
        [tree, rootItem, addCtTextBoxNode, addRtTextBoxNode, addNegativeSpaceNode, addRectNode,
         addSingleChoiceNode, addCanvasNode, addButtonNode, addSliderNode, deleteNode](const QPoint& pos) {
            QTreeWidgetItem* clicked = tree->itemAt(pos);
            const bool onSingleChoice = isSingleChoiceItem(clicked);
            const bool onButton = isButtonItem(clicked);
            const bool onSlider = isSliderItem(clicked);
            const bool onTextBoxContainer = onSingleChoice || onButton || onSlider;
            const bool onCanvas = isCanvasItem(clicked);
            QTreeWidgetItem* textBoxParent = (onTextBoxContainer || onCanvas) ? clicked : rootItem;
            QTreeWidgetItem* interactableParent = onCanvas ? clicked : rootItem;
            QMenu menu;
            QAction* addCtTextboxAction = menu.addAction("Add Compile-Time Textbox");
            QAction* addRtTextboxAction = menu.addAction("Add Runtime Textbox");
            QAction* addRectAction = menu.addAction("Add Rect");
            QAction* addNegSpaceAction =
                (onTextBoxContainer || onCanvas) ? nullptr : menu.addAction("Add Negative Space");
            QAction* addSingleChoiceAction = onTextBoxContainer ? nullptr : menu.addAction("Add Single Choice");
            QAction* addButtonAction = onTextBoxContainer ? nullptr : menu.addAction("Add Button");
            QAction* addSliderAction = onTextBoxContainer ? nullptr : menu.addAction("Add Slider");
            QAction* addCanvasAction =
                (onTextBoxContainer || onCanvas) ? nullptr : menu.addAction("Add Canvas");
            QAction* deleteAction = nullptr;
            if (clicked && clicked != rootItem) {
                menu.addSeparator();
                deleteAction = menu.addAction("Delete");
            }
            QAction* chosen = menu.exec(tree->viewport()->mapToGlobal(pos));
            if (chosen == addCtTextboxAction) {
                tree->setCurrentItem(addCtTextBoxNode(textBoxParent));
            } else if (chosen == addRtTextboxAction) {
                tree->setCurrentItem(addRtTextBoxNode(textBoxParent));
            } else if (chosen && chosen == addRectAction) {
                tree->setCurrentItem(addRectNode(textBoxParent));
            } else if (chosen && chosen == addNegSpaceAction) {
                tree->setCurrentItem(addNegativeSpaceNode(rootItem));
            } else if (chosen && chosen == addSingleChoiceAction) {
                tree->setCurrentItem(addSingleChoiceNode(interactableParent));
            } else if (chosen && chosen == addButtonAction) {
                tree->setCurrentItem(addButtonNode(interactableParent));
            } else if (chosen && chosen == addSliderAction) {
                tree->setCurrentItem(addSliderNode(interactableParent));
            } else if (chosen && chosen == addCanvasAction) {
                tree->setCurrentItem(addCanvasNode(rootItem));
            } else if (chosen && chosen == deleteAction) {
                deleteNode(clicked);
            }
        });

    auto* splitter = new QSplitter(Qt::Vertical, content);
    splitter->addWidget(tree);
    splitter->addWidget(properties);
    layout->addWidget(splitter, /*stretch=*/1);

    auto* xEdit = new QLineEdit(content);
    auto* yEdit = new QLineEdit(content);
    xEdit->setValidator(new QIntValidator(1, maxTilesX, xEdit));
    yEdit->setValidator(new QIntValidator(1, maxTilesY, yEdit));
    auto clamp = [](QLineEdit* edit, const QString& text, int maxTiles) {
        const int value = text.toInt();
        if (value < 1) {
            edit->setText("1");
        } else if (value > maxTiles) {
            edit->setText(QString::number(maxTiles));
        }
    };
    QObject::connect(xEdit, &QLineEdit::textChanged, [xEdit, clamp, maxTilesX](const QString& text) {
        clamp(xEdit, text, maxTilesX);
    });
    QObject::connect(yEdit, &QLineEdit::textChanged, [yEdit, clamp, maxTilesY](const QString& text) {
        clamp(yEdit, text, maxTilesY);
    });

    const int digitsWidth = xEdit->fontMetrics().horizontalAdvance(QLatin1String("9999"));
    const int fieldWidth = digitsWidth + 16;
    xEdit->setFixedWidth(fieldWidth);
    yEdit->setFixedWidth(fieldWidth);

    xEdit->setText(QString::number(std::min(32, maxTilesX)));
    yEdit->setText(QString::number(std::min(30, maxTilesY)));

    QObject::connect(targetCombo, &QComboBox::currentTextChanged, [xEdit, yEdit, maxTilesX, maxTilesY](const QString& target) {
        const auto tiles = viewportTilesForTarget(target);
        if (!tiles) {
            return;
        }
        xEdit->setText(QString::number(std::min(tiles->first, maxTilesX)));
        yEdit->setText(QString::number(std::min(tiles->second, maxTilesY)));
    });

    auto resolving = std::make_shared<bool>(false);
    *resolveAllPtr = [window, rootItem, xEdit, yEdit, tilePx, resolving, targetCombo]() {
        if (*resolving) {
            return;
        }
        *resolving = true;

        const long long viewportTilesX = xEdit->text().toInt();
        const long long viewportTilesY = yEdit->text().toInt();
        const long long viewportPixelsX = qRound(viewportTilesX * tilePx);
        const long long viewportPixelsY = qRound(viewportTilesY * tilePx);

        const QVector<QTreeWidgetItem*> components = collectComponentItems(rootItem);

        QHash<QString, QTreeWidgetItem*> byName;
        QSet<QString> duplicateNames;
        for (QTreeWidgetItem* item : components) {
            const QString base = item->text(0).mid(requiredPrefixFor(item).length());
            if (byName.contains(base)) {
                duplicateNames.insert(base);
            }
            byName.insert(base, item);
        }

        struct Pending {
            QTreeWidgetItem* item;
            int prop;
            uitk::ExprPtr ast;
        };

        QVector<Pending> pending;
        std::map<std::pair<QTreeWidgetItem*, int>, long long> resolved;
        QHash<QTreeWidgetItem*, int> errorMask;

        for (QTreeWidgetItem* item : components) {
            for (int prop = 0; prop < 4; ++prop) {
                QString src = item->data(0, kGeomExprRoles[prop]).toString().trimmed();
                if (src.isEmpty()) {
                    src = QString::number(uitk::kGeomDefaults[prop]);
                }
                uitk::ExprPtr ast = uitk::parseExpr(src.toStdString());
                if (!ast) {
                    errorMask[item] |= (1 << prop);
                    continue;
                }
                pending.push_back({item, prop, ast});
            }
        }

        std::function<std::optional<long long>(const QString&, int)> resolveIdent =
            [&](const QString& name, int prop) -> std::optional<long long> {
            if (prop < 0) {
                if (name == QLatin1String("VIEWPORT_TX")) return viewportTilesX;
                if (name == QLatin1String("VIEWPORT_TY")) return viewportTilesY;
                if (name == QLatin1String("VIEWPORT_PX")) return viewportPixelsX;
                if (name == QLatin1String("VIEWPORT_PY")) return viewportPixelsY;
                if (name.startsWith(QLatin1String("PANEL1_"))) {
                    const auto panel = panel1TilesForTarget(targetCombo->currentText());
                    if (name == QLatin1String("PANEL1_X")) return panel ? panel->x : 0;
                    if (name == QLatin1String("PANEL1_Y")) return panel ? panel->y : 0;
                    if (name == QLatin1String("PANEL1_TX")) return panel ? panel->tx : viewportTilesX;
                    if (name == QLatin1String("PANEL1_TY")) return panel ? panel->ty : viewportTilesY;
                }
                return std::nullopt;
            }
            if (duplicateNames.contains(name)) {
                return std::nullopt;
            }
            const auto it = byName.find(name);
            if (it == byName.end()) {
                return std::nullopt;
            }
            if (prop == 4) {
                return isComponentItem(it.value())
                           ? std::optional<long long>(it.value()->data(0, kTextContentRole).toString().length())
                           : std::nullopt;
            }
            if (prop == 5) {
                return isEffectivelyHidden(it.value(), targetCombo->currentText())
                           ? 0
                           : 1;
            }
            const auto found = resolved.find({it.value(), prop});
            return found != resolved.end() ? std::optional<long long>(found->second) : std::nullopt;
        };

        auto resolveIdentFor = [&resolveIdent](QTreeWidgetItem* self) {
            const QString selfName = self->text(0).mid(requiredPrefixFor(self).length());
            return [&resolveIdent, selfName](const std::string& raw, int prop) {
                const QString name = QString::fromStdString(raw);
                return resolveIdent(name == QLatin1String("this") ? selfName : name, prop);
            };
        };

        bool progress = true;
        while (progress && !pending.isEmpty()) {
            progress = false;
            for (int i = pending.size() - 1; i >= 0; --i) {
                const auto v = uitk::evalExpr(pending[i].ast, resolveIdentFor(pending[i].item));
                if (v) {
                    resolved[{pending[i].item, pending[i].prop}] = *v;
                    pending.removeAt(i);
                    progress = true;
                }
            }
        }
        for (const Pending& p : pending) {
            errorMask[p.item] |= (1 << p.prop);
        }
        for (const QString& dup : duplicateNames) {
            if (QTreeWidgetItem* item = byName.value(dup)) {
                errorMask[item] |= 0xF;  // ambiguous which property -- flag all of them
            }
        }

        QHash<QTreeWidgetItem*, QRect> rects;
        for (QTreeWidgetItem* item : components) {
            long long values[4];
            for (int prop = 0; prop < 4; ++prop) {
                const auto it = resolved.find({item, prop});
                long long value = (it != resolved.end()) ? it->second : uitk::kGeomDefaults[prop];
                value = (prop >= 2) ? std::max<long long>(1, value) : std::max<long long>(0, value);
                values[prop] = value;
                if (item->data(0, kGeomRoles[prop]).toLongLong() != value) {
                    item->setData(0, kGeomRoles[prop], static_cast<int>(value));
                }
            }
            rects[item] = QRect(static_cast<int>(values[0]), static_cast<int>(values[1]),
                                 static_cast<int>(values[2]), static_cast<int>(values[3]));
        }

        QHash<QTreeWidgetItem*, QStringList> violationPartners;
        for (QTreeWidgetItem* negItem : components) {
            if (!isNegSpaceItem(negItem)) {
                continue;
            }
            for (QTreeWidgetItem* other : components) {
                if (other == negItem || isNegSpaceItem(other)) {
                    continue;
                }
                if (rects.value(negItem).intersects(rects.value(other))) {
                    violationPartners[negItem] << other->text(0).mid(requiredPrefixFor(other).length());
                    violationPartners[other] << negItem->text(0).mid(requiredPrefixFor(negItem).length());
                }
            }
        }

        QStringList errorNames;
        QStringList violationDescriptions;
        for (QTreeWidgetItem* item : components) {
            const int mask = errorMask.value(item, 0);
            const bool hasExprError = mask != 0;
            const bool hasViolation = violationPartners.contains(item);
            const bool hasProblem = hasExprError || hasViolation;
            const bool maskChanged = item->data(0, kErrorMaskRole).toInt() != mask;
            const bool violationChanged = item->data(0, kNegSpaceViolationRole).toBool() != hasViolation;
            if (maskChanged || violationChanged) {
                item->setData(0, kErrorMaskRole, mask);
                item->setData(0, kNegSpaceViolationRole, hasViolation);
                item->setData(0, kErrorRole, hasProblem);
                QFont font = item->font(0);
                font.setBold(hasProblem);
                item->setFont(0, font);
                item->setForeground(0, hasProblem ? QBrush(Qt::red) : QBrush());
                item->setBackground(0, hasProblem ? QBrush(QColor(90, 20, 20)) : QBrush());
                QStringList tooltipLines;
                if (hasExprError) {
                    tooltipLines << QStringLiteral(
                        "Cannot resolve one or more properties -- check for typos, unknown/duplicate names, or a "
                        "dependency cycle.");
                }
                if (hasViolation) {
                    tooltipLines << QStringLiteral("Violated negative space: overlaps %1")
                                        .arg(violationPartners.value(item).join(QStringLiteral(", ")));
                }
                item->setToolTip(0, tooltipLines.join(QStringLiteral("\n")));
            }
            if (hasExprError) {
                errorNames << item->text(0).mid(requiredPrefixFor(item).length());
            }
            if (hasViolation && isNegSpaceItem(item)) {
                violationDescriptions << QStringLiteral("%1 overlaps %2")
                                             .arg(item->text(0).mid(requiredPrefixFor(item).length()),
                                                  violationPartners.value(item).join(QStringLiteral(", ")));
            }
        }

        QStringList bannerParts;
        if (!errorNames.isEmpty()) {
            bannerParts << QStringLiteral("Cannot resolve: %1").arg(errorNames.join(QStringLiteral(", ")));
        }
        if (!violationDescriptions.isEmpty()) {
            bannerParts << QStringLiteral("Violated negative space: %1")
                                .arg(violationDescriptions.join(QStringLiteral("; ")));
        }
        if (bannerParts.isEmpty()) {
            window->statusBar()->clearMessage();
            window->statusBar()->setStyleSheet(QString());
        } else {
            window->statusBar()->setStyleSheet(
                QStringLiteral("QStatusBar{background:#7a1f1f;color:white;font-weight:bold;}"));
            window->statusBar()->showMessage(QStringLiteral("⚠ %1").arg(bannerParts.join(QStringLiteral(" | "))));
        }

        *resolving = false;
    };
    (*resolveAllPtr)();

    QObject::connect(xEdit, &QLineEdit::textChanged, [resolveAllPtr](const QString&) { (*resolveAllPtr)(); });
    QObject::connect(yEdit, &QLineEdit::textChanged, [resolveAllPtr](const QString&) { (*resolveAllPtr)(); });

    QObject::connect(targetCombo, qOverload<int>(&QComboBox::currentIndexChanged),
                      [resolveAllPtr](int) { (*resolveAllPtr)(); });

    auto* globalGroup = new QGroupBox("Global", content);
    auto* globalForm = new QFormLayout(globalGroup);
    globalForm->addRow("Viewport X (tx):", xEdit);
    globalForm->addRow("Viewport Y (tx):", yEdit);
    globalForm->addRow("Target:", targetCombo);
    layout->addWidget(globalGroup);

    auto* sceneGroup = new QGroupBox("Scene", content);
    auto* sceneForm = new QFormLayout(sceneGroup);
    sceneForm->addRow("Quadrant:", quadrantCombo);
    sceneForm->addRow("Linker Prefix:", linkerPrefixEdit);
    sceneForm->addRow("BSS Prefix:", bssPrefixEdit);
    sceneForm->addRow("Data Prefix:", dataPrefixEdit);
    sceneForm->addRow("Default Charmap:", charmapEdit);
    sceneForm->addRow("Special Include:", specialIncludeEdit);
    sceneForm->addRow("Generate BSS Separately:", bssSeparateCheck);
    sceneForm->addRow("Symbol Prefix:", bssSymbolPrefixEdit);
    layout->addWidget(sceneGroup);

    auto* editorGroup = new QGroupBox("Editor", content);
    auto* editorForm = new QFormLayout(editorGroup);
    editorForm->addRow("Show Tile Grid:", showTileGridCheck);
    editorForm->addRow("Grid Width:", tileGridWSpin);
    editorForm->addRow("Grid Height:", tileGridHSpin);
    layout->addWidget(editorGroup);

    auto updateGlobalSceneVisibility = [globalGroup, sceneGroup, editorGroup, rootItem](QTreeWidgetItem* current) {
        const bool onRoot = (current == rootItem);
        globalGroup->setVisible(onRoot);
        sceneGroup->setVisible(onRoot);
        editorGroup->setVisible(onRoot);
    };
    QObject::connect(tree, &QTreeWidget::currentItemChanged,
                      [updateGlobalSceneVisibility](QTreeWidgetItem* current, QTreeWidgetItem*) {
                          updateGlobalSceneVisibility(current);
                      });
    updateGlobalSceneVisibility(tree->currentItem());

    return {content, tree, xEdit, yEdit, targetCombo,
             showTileGridCheck, tileGridWSpin, tileGridHSpin,
             sceneName, loadSceneFromFile, hasUnresolvedErrors, exportOneTarget,
             doSave, doSaveAs, confirmDiscard, displayName};
}

struct ViewportPanel {
    TileGridWidget* grid;
    std::function<void()> sync;
};

ViewportPanel createViewportPanel(QMainWindow* window, double tilePx, QTreeWidget* tree, QLineEdit* xEdit,
                                   QLineEdit* yEdit, QComboBox* targetCombo,
                                   QCheckBox* showTileGridCheck, QSpinBox* tileGridWSpin, QSpinBox* tileGridHSpin) {
    auto* grid = new TileGridWidget(tilePx, tree, targetCombo, showTileGridCheck, tileGridWSpin,
                                     tileGridHSpin);

    QObject::connect(tree, &QTreeWidget::itemChanged, grid, [grid](QTreeWidgetItem*, int) { grid->update(); });

    QObject::connect(targetCombo, qOverload<int>(&QComboBox::currentIndexChanged), grid, [grid](int) { grid->update(); });

    QObject::connect(showTileGridCheck, &QCheckBox::toggled, grid, [grid](bool) { grid->update(); });
    QObject::connect(tileGridWSpin, qOverload<int>(&QSpinBox::valueChanged), grid, [grid](int) { grid->update(); });
    QObject::connect(tileGridHSpin, qOverload<int>(&QSpinBox::valueChanged), grid, [grid](int) { grid->update(); });

    QObject::connect(tree->model(), &QAbstractItemModel::rowsRemoved, grid, [grid] { grid->update(); });
    QObject::connect(tree->model(), &QAbstractItemModel::rowsInserted, grid, [grid] { grid->update(); });
    QObject::connect(tree->model(), &QAbstractItemModel::modelReset, grid, [grid] { grid->update(); });

    auto sync = std::make_shared<std::function<void()>>();
    *sync = [grid, tilePx, xEdit, yEdit, window] {
        const int tilesX = std::max(1, xEdit->text().toInt());
        const int tilesY = std::max(1, yEdit->text().toInt());
        const int gridWidth = std::max(kMinGridDimensionPx, qRound(tilesX * tilePx));
        const int gridHeight = std::max(kMinGridDimensionPx, qRound(tilesY * tilePx));
        grid->setFixedSize(gridWidth, gridHeight);
        lockWindowToContents(window);
    };

    auto* debounce = new QTimer(window);
    debounce->setSingleShot(true);
    debounce->setInterval(0);
    QObject::connect(debounce, &QTimer::timeout, window, [sync] { (*sync)(); });
    QObject::connect(xEdit, &QLineEdit::textChanged, debounce, [debounce] { debounce->start(); });
    QObject::connect(yEdit, &QLineEdit::textChanged, debounce, [debounce] { debounce->start(); });

    return {grid, [sync] { (*sync)(); }};
}

struct TabManager {
    UitkMainWindow* window;
    QTabWidget* tabs;
    QStackedWidget* sidebarStack;
    double tilePx;
    int maxTilesX;
    int maxTilesY;

    std::vector<std::shared_ptr<Sidebar>> sidebars;
    std::vector<std::shared_ptr<ViewportPanel>> viewports;

    Sidebar* active() { return sidebars[tabs->currentIndex()].get(); }

    Sidebar* newTab() {
        auto sidebarBox = std::make_shared<std::shared_ptr<Sidebar>>();
        Sidebar sidebar = createSidebar(window, maxTilesX, maxTilesY, tilePx, [this, sidebarBox] {
            if (!*sidebarBox) return;
            const int i = sidebarStack->indexOf((*sidebarBox)->content);
            if (i < 0) return;
            tabs->setTabText(i, (*sidebarBox)->displayName());
        });
        auto sidebarPtr = std::make_shared<Sidebar>(sidebar);
        *sidebarBox = sidebarPtr;

        auto viewportPtr = std::make_shared<ViewportPanel>(
            createViewportPanel(window, tilePx, sidebar.tree, sidebar.xEdit, sidebar.yEdit, sidebar.targetCombo,
                                 sidebar.showTileGridCheck, sidebar.tileGridWSpin,
                                 sidebar.tileGridHSpin));

        sidebars.push_back(sidebarPtr);
        viewports.push_back(viewportPtr);

        sidebarStack->addWidget(sidebarPtr->content);
        const int index = tabs->addTab(viewportPtr->grid, sidebarPtr->displayName());
        tabs->setCurrentIndex(index);
        return sidebarPtr.get();
    }

    void openTab() {
        const QString path = QFileDialog::getOpenFileName(window, "Open Scene", QString(), "UI Scene (*.uis)");
        if (path.isEmpty()) return;
        const int index = tabs->count();
        Sidebar* sidebar = newTab();
        if (!sidebar->loadScene(path)) {
            QMessageBox::warning(window, "Open Failed", "Could not read file:\n" + path);
            removeTabAt(index);
        }
    }

    bool closeTabAt(int index) {
        if (index < 0 || index >= static_cast<int>(sidebars.size())) return false;
        if (sidebars.size() <= 1) return false;
        if (!sidebars[index]->confirmDiscard()) return false;
        removeTabAt(index);
        return true;
    }
    bool closeActive() { return closeTabAt(tabs->currentIndex()); }

    bool confirmCloseAll() {
        for (const auto& sidebar : sidebars) {
            if (!sidebar->confirmDiscard()) return false;
        }
        return true;
    }

private:
    void removeTabAt(int index) {
        QWidget* grid = viewports[index]->grid;
        QWidget* content = sidebars[index]->content;
        {
            const QSignalBlocker blocker(tabs);
            tabs->removeTab(index);
            sidebarStack->removeWidget(content);
        }
        grid->deleteLater();
        content->deleteLater();
        sidebars.erase(sidebars.begin() + index);
        viewports.erase(viewports.begin() + index);

        const int current = tabs->currentIndex();
        if (current >= 0) {
            sidebarStack->setCurrentIndex(current);
            viewports[current]->sync();
        }
    }
};

void createFileMenu(UitkMainWindow* window, TabManager& tabManager) {
    auto* fileMenu = window->menuBar()->addMenu("&File");
    auto addFileAction = [fileMenu](const QString& text, QKeySequence::StandardKey key, auto&& handler) {
        QAction* action = fileMenu->addAction(text);
        action->setShortcut(key);
        QObject::connect(action, &QAction::triggered, handler);
    };
    addFileAction("New", QKeySequence::New, [&tabManager] { tabManager.newTab(); });
    addFileAction("Open...", QKeySequence::Open, [&tabManager] { tabManager.openTab(); });
    fileMenu->addSeparator();
    addFileAction("Save", QKeySequence::Save, [&tabManager] { tabManager.active()->save(); });
    addFileAction("Save As...", QKeySequence::SaveAs, [&tabManager] { tabManager.active()->saveAs(); });
    addFileAction("Close Tab", QKeySequence::Close, [&tabManager] { tabManager.closeActive(); });

    auto showExportFailed = [window] {
        QMessageBox::warning(window, "Export Failed",
                              "Cannot export: one or more components have unresolved properties. "
                              "Fix the errors flagged in the sidebar first.");
    };

    auto doExportTarget = [window, &tabManager, showExportFailed] {
        Sidebar* sidebar = tabManager.active();
        if (sidebar->hasUnresolvedErrors()) {
            showExportFailed();
            return;
        }
        bool ok = false;
        const QString target =
            QInputDialog::getItem(window, "Export Target", "Target:", kTargetNames, 0, false, &ok);
        if (!ok) return;
        const QString dir = QFileDialog::getExistingDirectory(window, "Export Target To (gen/ root)");
        if (dir.isEmpty()) return;
        if (!sidebar->exportOneTarget(dir, target)) {
            QMessageBox::warning(window, "Export Failed", "Could not write generated files to:\n" + dir);
        }
    };

    auto doExportAll = [window, &tabManager, showExportFailed] {
        Sidebar* sidebar = tabManager.active();
        if (sidebar->hasUnresolvedErrors()) {
            showExportFailed();
            return;
        }
        const QString dir = QFileDialog::getExistingDirectory(window, "Export All To (gen/ root)");
        if (dir.isEmpty()) return;
        QStringList failed;
        for (const QString& target : kTargetNames) {
            if (!sidebar->exportOneTarget(dir, target)) failed << target;
        }
        if (!failed.isEmpty()) {
            QMessageBox::warning(window, "Export Failed",
                                  "Could not write generated files for:\n" + failed.join(", "));
        }
    };

    fileMenu->addSeparator();
    QObject::connect(fileMenu->addAction("Export Target..."), &QAction::triggered, doExportTarget);
    QObject::connect(fileMenu->addAction("Export All..."), &QAction::triggered, doExportAll);
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    UitkMainWindow window;
    window.setWindowTitle("uitk");

    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) {
        screen = app.primaryScreen();
    }
    const double tilePx = tilePxForScreen(screen->geometry());
    const int sidebarWidthPx = sidebarWidthForScreen(screen->geometry());

    const QRect available = screen->availableGeometry();
    const int maxTilesX = std::max(
        1, static_cast<int>((available.width() - sidebarWidthPx - kWindowChromeMarginPx) / tilePx));
    const int maxTilesY =
        std::max(1, static_cast<int>((available.height() - kWindowChromeMarginPx) / tilePx));

    auto* sidebarDock = new QDockWidget("Sidebar", &window);
    sidebarDock->setFeatures(QDockWidget::NoDockWidgetFeatures);
    sidebarDock->setFixedWidth(sidebarWidthPx);
    QObject::connect(sidebarDock, &QDockWidget::visibilityChanged, sidebarDock, [sidebarDock](bool visible) {
        if (!visible) {
            QTimer::singleShot(0, sidebarDock, [sidebarDock] { sidebarDock->setVisible(true); });
        }
    });
    auto* sidebarStack = new QStackedWidget(sidebarDock);
    sidebarDock->setWidget(sidebarStack);

    auto* tabs = new QTabWidget(&window);
    tabs->setTabsClosable(true);
    window.setCentralWidget(tabs);
    window.addDockWidget(Qt::RightDockWidgetArea, sidebarDock);

    TabManager tabManager{&window, tabs, sidebarStack, tilePx, maxTilesX, maxTilesY};
    createFileMenu(&window, tabManager);
    window.confirmClose = [&tabManager] { return tabManager.confirmCloseAll(); };

    window.installEventFilter(new LayoutChangeNotifier([&window] { lockWindowToContents(&window); }, &window));

    QObject::connect(tabs, &QTabWidget::currentChanged, &window, [&tabManager](int index) {
        if (index < 0) return;
        tabManager.sidebarStack->setCurrentIndex(index);
        tabManager.viewports[index]->sync();
    });
    QObject::connect(tabs, &QTabWidget::tabCloseRequested, &window,
                      [&tabManager](int index) { tabManager.closeTabAt(index); });

    tabManager.newTab();

    window.show();

    auto* captureTimer = new QTimer(&window);
    QObject::connect(captureTimer, &QTimer::timeout, [&window, screen] {
        screen->grabWindow(window.winId()).save("/tmp/uitk_capture.png");
    });
    captureTimer->start(200);

    return app.exec();
}
