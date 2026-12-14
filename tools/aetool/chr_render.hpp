#pragma once

// CHR to QImage, one image pixel per NES pixel.

#include "chr_windows.hpp"
#include "project.hpp"

#include <QImage>

#include <array>
#include <vector>

class QPainter;

// 128x128 Indexed8 (2-bit colour indices, grey table): all 256 tiles of the
// windowed pattern table, 16 across.
QImage renderPatternTable(const ChrBlob& blob, const WindowOffsets& offsets);

// The pattern table coloured by each palette slot (greys for an empty slot).
using PaletteTables = std::array<QImage, Palettes::kSlots>;
PaletteTables paletteTables(const QImage& table, const Palettes& palettes, const PaletteSession& session);

// The pattern table in one palette.
QImage colourTable(const QImage& table, std::uint8_t backdrop, const Palette* palette);

// 16x16: one metatile, in its palette.
QImage renderMetatile(const PaletteTables& tables, const Metatile& mt);

// 256x256: all 256 metatiles, 16 across.
QImage renderMetatiles(const PaletteTables& tables, const MetatileSet& set);

// 128 x (tiles / 16 * 8): every tile of the blob in order, 16 across, so each
// 1 KiB bank is 4 rows. Greys.
QImage renderBlobTiles(const ChrBlob& blob);

// 4-colour swatch strip, 4 x 1 pixels: backdrop then the palette's three.
QImage paletteSwatch(std::uint8_t backdrop, const Palette* palette);

// 256x256: a whole layout as the metatile editor would show it at this vblank.
// Null without a blob.
QImage renderLayout(const ChrBlob& blob, const Project& project, const MetatileLayout& layout, long vblank);

// The same tables with colour 0 see-through, for drawing over another plane.
PaletteTables overlayTables(const PaletteTables& tables);

// One metatile at (x, y) in pixels.
void drawMetatileAt(QPainter& p, const PaletteTables& tables, const Metatile& mt, int x, int y);

// Both planes of a level, width*16 x height*16. Layered: the dynamic plane's
// colour 0 shows the static plane through. Otherwise a dynamic metatile
// replaces the static one whole, as the NES's single background layer does.
struct MapTables {
    PaletteTables opaque;
    PaletteTables overlay;
    bool layered = true;
};
QImage renderMap(const LevelMap& map, const MetatileSet& set, const MapTables& tables);
void renderMapCell(QImage& image, const LevelMap& map, const MetatileSet& set, const MapTables& tables, int x, int y);

// The listed metatiles, `columns` across, each 16x16.
QImage renderMetatileList(const PaletteTables& tables, const MetatileSet& set, const std::vector<int>& ids,
                          int columns);
