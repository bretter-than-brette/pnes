#include "chr_render.hpp"

#include "nes_palette.hpp"

#include <QPainter>

namespace {
constexpr int kSide = ChrBlob::kTileSide;

// Grey ramp from the NES master palette ($0F,$00,$10,$30).
constexpr QRgb kGreys[4] = {0xFF000000, 0xFF626262, 0xFFABABAB, 0xFFFBFBFB};

void drawMetatileImpl(QPainter& p, const PaletteTables& tables, const Metatile& mt, int ox, int oy) {
    const QImage& table = tables[mt.palette % Palettes::kSlots];
    for (int corner = 0; corner < 4; ++corner) {
        const int id = mt.tiles[corner];
        p.drawImage(ox + (corner & 1) * kSide, oy + (corner >> 1) * kSide, table,
                    (id % 16) * kSide, (id / 16) * kSide, kSide, kSide);
    }
}

void drawTile(QImage& img, const ChrBlob::Tile& tile, int ox, int oy) {
    for (int y = 0; y < kSide; ++y)
        for (int x = 0; x < kSide; ++x)
            img.setPixel(ox + x, oy + y, tile[y * kSide + x]);
}
}

QImage renderPatternTable(const ChrBlob& blob, const WindowOffsets& offsets) {
    QImage img(16 * kSide, 16 * kSide, QImage::Format_Indexed8);
    img.setColorTable({kGreys[0], kGreys[1], kGreys[2], kGreys[3]});
    for (int id = 0; id < ChrWindows::kTiles; ++id)
        drawTile(img, blob.tileAt(offsets[ChrWindows::windowOf(id)] + (id % ChrBlob::kBankTiles) * ChrBlob::kTileBytes),
                 (id % 16) * kSide, (id / 16) * kSide);
    return img;
}

static QList<QRgb> colours(std::uint8_t backdrop, const Palette* palette) {
    QList<QRgb> out{kNesRgb[backdrop & 0x3F]};
    for (int i = 0; i < 3; ++i) out << (palette ? kNesRgb[palette->colours[i] & 0x3F] : kGreys[i + 1]);
    return out;
}

QImage colourTable(const QImage& table, std::uint8_t backdrop, const Palette* palette) {
    QImage out = table.copy();
    out.setColorTable(colours(backdrop, palette));
    return out;
}

PaletteTables paletteTables(const QImage& table, const Palettes& palettes, const PaletteSession& session) {
    PaletteTables out;
    for (int s = 0; s < Palettes::kSlots; ++s)
        out[s] = colourTable(table, palettes.backdrop, palettes.find(session[s]));
    return out;
}

QImage renderMetatile(const PaletteTables& tables, const Metatile& mt) {
    QImage img(2 * kSide, 2 * kSide, QImage::Format_RGB32);
    QPainter p(&img);
    drawMetatileImpl(p, tables, mt, 0, 0);
    return img;
}

QImage renderMetatiles(const PaletteTables& tables, const MetatileSet& set) {
    QImage img(16 * 2 * kSide, 16 * 2 * kSide, QImage::Format_RGB32);
    QPainter p(&img);
    for (int i = 0; i < static_cast<int>(set.size()); ++i)
        drawMetatileImpl(p, tables, set[i], (i % 16) * 2 * kSide, (i / 16) * 2 * kSide);
    return img;
}

QImage renderBlobTiles(const ChrBlob& blob) {
    const int tiles = blob.bankCount() * ChrBlob::kBankTiles;
    if (tiles == 0) return {};
    QImage img(16 * kSide, tiles / 16 * kSide, QImage::Format_Indexed8);
    img.setColorTable({kGreys[0], kGreys[1], kGreys[2], kGreys[3]});
    for (int t = 0; t < tiles; ++t)
        drawTile(img, blob.tile(t / ChrBlob::kBankTiles, t % ChrBlob::kBankTiles), (t % 16) * kSide, (t / 16) * kSide);
    return img.convertToFormat(QImage::Format_RGB32);
}

QImage paletteSwatch(std::uint8_t backdrop, const Palette* palette) {
    const QList<QRgb> c = colours(backdrop, palette);
    QImage img(4, 1, QImage::Format_RGB32);
    for (int i = 0; i < 4; ++i) img.setPixel(i, 0, c[i]);
    return img;
}

QImage renderLayout(const ChrBlob& blob, const Project& project, const MetatileLayout& layout, long vblank) {
    if (blob.empty()) return {};
    const QImage table = renderPatternTable(blob, project.windowOffsets(layout.windows, vblank));
    return renderMetatiles(paletteTables(table, project.palettes, layout.palettes), layout.metatiles);
}

PaletteTables overlayTables(const PaletteTables& tables) {
    PaletteTables out = tables;
    for (QImage& t : out) {
        if (t.isNull()) continue;
        QList<QRgb> colours = t.colorTable();
        colours[0] = qRgba(0, 0, 0, 0);
        t.setColorTable(colours);
    }
    return out;
}

void drawMetatileAt(QPainter& p, const PaletteTables& tables, const Metatile& mt, int x, int y) {
    drawMetatileImpl(p, tables, mt, x, y);
}

static void drawCell(QPainter& p, const LevelMap& map, const MetatileSet& set, const MapTables& tables, int x, int y) {
    const std::size_t i = map.index(x, y);
    const std::uint8_t d = map.dynamicCells[i];
    if (d && !tables.layered) {
        drawMetatileImpl(p, tables.opaque, set[d], x * 16, y * 16);
        return;
    }
    drawMetatileImpl(p, tables.opaque, set[map.staticCells[i]], x * 16, y * 16);
    if (d) drawMetatileImpl(p, tables.overlay, set[d], x * 16, y * 16);
}

QImage renderMap(const LevelMap& map, const MetatileSet& set, const MapTables& tables) {
    QImage img(map.width * 16, map.height * 16, QImage::Format_RGB32);
    QPainter p(&img);
    for (int y = 0; y < map.height; ++y)
        for (int x = 0; x < map.width; ++x) drawCell(p, map, set, tables, x, y);
    return img;
}

void renderMapCell(QImage& image, const LevelMap& map, const MetatileSet& set, const MapTables& tables, int x, int y) {
    QPainter p(&image);
    drawCell(p, map, set, tables, x, y);
}

QImage renderMetatileList(const PaletteTables& tables, const MetatileSet& set, const std::vector<int>& ids,
                          int columns) {
    const int rows = std::max(1, (static_cast<int>(ids.size()) + columns - 1) / columns);
    QImage img(columns * 16, rows * 16, QImage::Format_RGB32);
    img.fill(QColor(40, 40, 40));
    QPainter p(&img);
    for (int i = 0; i < static_cast<int>(ids.size()); ++i)
        drawMetatileImpl(p, tables, set[ids[i]], (i % columns) * 16, (i / columns) * 16);
    return img;
}
