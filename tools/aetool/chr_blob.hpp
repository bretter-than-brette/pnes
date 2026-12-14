#pragma once

// The packed CHR blob blobman writes (demo/chr/chr.bin). Qt-free.

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

class ChrBlob {
public:
    static constexpr int kTileBytes = 16;
    static constexpr int kTileSide  = 8;
    static constexpr int kBankBytes = 0x400;                     // one MMC3 1 KiB CHR bank
    static constexpr int kBankTiles = kBankBytes / kTileBytes;   // 64
    static constexpr int kPageBytes = 0x1000;                    // a full pattern table

    using Tile = std::array<std::uint8_t, kTileSide * kTileSide>;   // 2-bit indices

    // Empty string on success, otherwise why it failed.
    std::string load(const std::filesystem::path& path);

    bool empty() const { return bytes_.empty(); }
    int bankCount() const { return static_cast<int>(bytes_.size() / kBankBytes); }
    Tile tile(int bank, int index) const;   // index within the bank, 0-63
    Tile tileAt(int byteOffset) const;      // blank past the end
    const std::filesystem::path& path() const { return path_; }

private:
    std::vector<std::uint8_t> bytes_;
    std::filesystem::path path_;
};
