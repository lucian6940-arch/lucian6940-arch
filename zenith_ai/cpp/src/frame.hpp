// Raw sensor frame: what the camera hands us on board (see python/scripts/make_frames.py).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace zenith {

struct Frame {
    uint16_t bands = 0;
    uint32_t height = 0, width = 0;
    std::vector<uint16_t> pixels;   // [band][row][col]

    const uint16_t* band(int b) const { return pixels.data() + size_t(b) * height * width; }
    size_t bytes() const { return pixels.size() * sizeof(uint16_t); }
};

// Reads a .zf file into `out`. Reuses out.pixels' memory when the size matches,
// so a loop over frames allocates only once. Throws std::runtime_error on bad files.
void read_frame(const std::string& path, Frame& out);

}  // namespace zenith
