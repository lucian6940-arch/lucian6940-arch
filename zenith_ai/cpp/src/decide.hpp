// Turns class probabilities into per-tile scores and keep/drop decisions,
// and packs them into a small fixed-size binary packet for downlink.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "engine.hpp"

namespace zenith {

// One tile's summary: 8 bytes on the wire.
#pragma pack(push, 1)
struct TileRecord {
    uint8_t tx, ty;          // tile column, row
    uint8_t frac[4];         // mean probability of clear, thick, thin, shadow (0..255)
    uint8_t priority;        // 0..255, higher = more worth sending
    uint8_t flags;           // bit0 = kept, bit1 = no data (padding / outside swath)
};
enum : uint8_t { kKept = 1, kNoData = 2 };
#pragma pack(pop)
static_assert(sizeof(TileRecord) == 8, "TileRecord must be 8 bytes");

struct Decision {
    std::vector<TileRecord> tiles;
    int kept = 0;
};

// probs: [class][gy][gx] from Engine::run. Reuses `out`'s memory.
void decide(const std::vector<float>& probs, const Frame& frame, const ModelInfo& info, float threshold,
            Decision& out);

// Writes <stem>.pkt (header + tile records) and <stem>.tiles (all bands of kept tiles).
// Returns total bytes written, i.e. what would go down to Earth.
size_t write_downlink(const std::string& stem, const Frame& frame, const ModelInfo& info, const Decision& d);

}  // namespace zenith
