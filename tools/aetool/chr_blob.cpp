#include "chr_blob.hpp"

#include <fstream>
#include <iterator>

std::string ChrBlob::load(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return "Could not open the file.";
    std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(in), {}};

    if (data.empty() || data.size() % kPageBytes != 0)
        return "Size is not a whole number of 4 KiB pattern tables.";

    bytes_ = std::move(data);
    path_ = path;
    return {};
}

ChrBlob::Tile ChrBlob::tile(int bank, int index) const {
    return tileAt(bank * kBankBytes + index * kTileBytes);
}

ChrBlob::Tile ChrBlob::tileAt(int byteOffset) const {
    Tile out{};
    if (byteOffset < 0 || byteOffset + kTileBytes > static_cast<int>(bytes_.size())) return out;
    const std::uint8_t* src = bytes_.data() + byteOffset;
    // NES 2bpp: plane 0 in bytes 0-7, plane 1 in 8-15, MSB is the leftmost pixel.
    for (int y = 0; y < kTileSide; ++y)
        for (int x = 0; x < kTileSide; ++x) {
            const int bit = 7 - x;
            out[y * kTileSide + x] = static_cast<std::uint8_t>(
                ((src[y] >> bit) & 1) | (((src[y + 8] >> bit) & 1) << 1));
        }
    return out;
}
