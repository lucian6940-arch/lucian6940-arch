#include "decide.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace zenith {

static uint8_t to_u8(float p) { return uint8_t(std::clamp(p, 0.f, 1.f) * 255.f + 0.5f); }

// A tile is "no data" if more than half its pixels are zero in the first model band.
static bool tile_is_empty(const Frame& f, int band, int tx, int ty, int tile) {
    const uint16_t* p = f.band(band);
    int zeros = 0;
    for (int y = ty * tile; y < (ty + 1) * tile; ++y)
        for (int x = tx * tile; x < (tx + 1) * tile; ++x)
            zeros += p[size_t(y) * f.width + x] == 0;
    return zeros > tile * tile / 2;
}

void decide(const std::vector<float>& probs, const Frame& frame, const ModelInfo& info, float threshold,
            Decision& out) {
    const int G = info.grid(), K = int(info.classes.size());
    const int cells = info.tile / info.stride;              // output cells per tile side
    const int T = info.input_size / info.tile;              // tiles per side
    out.tiles.resize(size_t(T) * T);
    out.kept = 0;

    for (int ty = 0; ty < T; ++ty)
        for (int tx = 0; tx < T; ++tx) {
            float mean[4] = {0, 0, 0, 0};
            for (int k = 0; k < std::min(K, 4); ++k) {
                const float* pk = probs.data() + size_t(k) * G * G;
                float s = 0;
                for (int gy = ty * cells; gy < (ty + 1) * cells; ++gy)
                    for (int gx = tx * cells; gx < (tx + 1) * cells; ++gx) s += pk[gy * G + gx];
                mean[k] = s / float(cells * cells);
            }
            // v0 priority: how likely the tile is clear ground. Later: + event classes (fire, flood).
            const float priority = mean[0];

            TileRecord& r = out.tiles[size_t(ty) * T + tx];
            r.tx = uint8_t(tx); r.ty = uint8_t(ty);
            for (int k = 0; k < 4; ++k) r.frac[k] = to_u8(mean[k]);
            r.priority = to_u8(priority);
            r.flags = 0;
            if (tile_is_empty(frame, info.band_indices[0], tx, ty, info.tile)) {
                r.flags |= kNoData;
                r.priority = 0;
            } else if (priority >= threshold) {
                r.flags |= kKept;
                ++out.kept;
            }
        }
}

size_t write_downlink(const std::string& stem, const Frame& frame, const ModelInfo& info, const Decision& d) {
    // Packet: "ZPKT" | u16 version | u16 tile size | u16 tiles per side | u16 kept | records...
    std::ofstream pkt(stem + ".pkt", std::ios::binary);
    if (!pkt) throw std::runtime_error("cannot write " + stem + ".pkt");
    const uint16_t hdr[4] = {1, uint16_t(info.tile), uint16_t(info.input_size / info.tile), uint16_t(d.kept)};
    pkt.write("ZPKT", 4);
    pkt.write(reinterpret_cast<const char*>(hdr), sizeof hdr);
    pkt.write(reinterpret_cast<const char*>(d.tiles.data()), std::streamsize(d.tiles.size() * sizeof(TileRecord)));
    size_t bytes = 4 + sizeof hdr + d.tiles.size() * sizeof(TileRecord);

    // Kept tiles: every band, row by row, in the same order as the records.
    std::ofstream tiles(stem + ".tiles", std::ios::binary);
    const int t = info.tile;
    for (const auto& r : d.tiles) {
        if (!(r.flags & kKept)) continue;
        for (int b = 0; b < frame.bands; ++b)
            for (int y = r.ty * t; y < (r.ty + 1) * t; ++y) {
                const uint16_t* row = frame.band(b) + size_t(y) * frame.width + size_t(r.tx) * t;
                tiles.write(reinterpret_cast<const char*>(row), std::streamsize(t * sizeof(uint16_t)));
            }
        bytes += size_t(frame.bands) * t * t * sizeof(uint16_t);
    }
    return bytes;
}

}  // namespace zenith
