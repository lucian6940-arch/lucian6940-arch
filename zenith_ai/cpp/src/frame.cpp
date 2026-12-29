#include "frame.hpp"

#include <cstring>
#include <fstream>
#include <stdexcept>

namespace zenith {

void read_frame(const std::string& path, Frame& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + path);

    char header[20];
    if (!f.read(header, sizeof header) || std::memcmp(header, "ZFRM", 4) != 0)
        throw std::runtime_error(path + ": not a ZFRM frame");

    uint16_t version;
    std::memcpy(&version, header + 4, 2);
    std::memcpy(&out.bands, header + 6, 2);
    std::memcpy(&out.height, header + 8, 4);
    std::memcpy(&out.width, header + 12, 4);
    if (version != 1) throw std::runtime_error(path + ": unsupported frame version");

    out.pixels.resize(size_t(out.bands) * out.height * out.width);   // no-op if same size
    if (!f.read(reinterpret_cast<char*>(out.pixels.data()), std::streamsize(out.bytes())))
        throw std::runtime_error(path + ": truncated");
}

}  // namespace zenith
