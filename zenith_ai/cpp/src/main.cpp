// zenith_triage: the on-board part. For each raw frame:
//   read -> preprocess -> classify -> score tiles -> keep/drop -> write downlink packet + kept tiles
// and report timing, memory, and how much data would go down vs. came in.
//
// Usage: zenith_triage --model m.onnx --meta m.json [--threads 1] [--coreml]
//                      [--threshold 0.5] [--out dir] frame1.zf frame2.zf ...
#include <sys/resource.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <numeric>
#include <string>
#include <vector>

#include "decide.hpp"
#include "engine.hpp"
#include "frame.hpp"

namespace fs = std::filesystem;
using namespace zenith;

static double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

int main(int argc, char** argv) {
    std::string model, meta, out_dir = "out", json_path;
    int threads = 1;
    bool coreml = false;
    float threshold = -1.f;
    std::vector<std::string> frames;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) { std::cerr << "missing value for " << a << "\n"; std::exit(2); }
            return argv[++i];
        };
        if (a == "--model") model = next();
        else if (a == "--meta") meta = next();
        else if (a == "--threads") threads = std::stoi(next());
        else if (a == "--threshold") threshold = std::stof(next());
        else if (a == "--out") out_dir = next();
        else if (a == "--coreml") coreml = true;
        else if (a == "--json") json_path = next();
        else frames.push_back(a);
    }
    if (model.empty() || meta.empty() || frames.empty()) {
        std::cerr << "usage: zenith_triage --model m.onnx --meta m.json [--threads N] [--coreml]"
                     " [--threshold T] [--out dir] frames.zf...\n";
        return 2;
    }

    try {
        const ModelInfo info = ModelInfo::load(meta);
        if (threshold < 0) threshold = info.keep_threshold;
        Engine engine(model, info, threads, coreml);
        fs::create_directories(out_dir);

        Frame frame;            // buffers allocated once, reused for every frame
        Decision decision;
        std::vector<double> pre_ms, inf_ms, dec_ms;
        nlohmann::json per_frame = nlohmann::json::array();
        size_t bytes_in = 0, bytes_out = 0;
        int tiles_total = 0, tiles_kept = 0;

        // Warm-up run so one-time setup cost doesn't pollute the timings.
        read_frame(frames[0], frame);
        { double a, b; engine.run(frame, a, b); }

        std::printf("%-58s %6s %8s %8s\n", "frame", "kept", "infer", "out/in");
        for (const auto& path : frames) {
            read_frame(path, frame);
            double p, n;
            const auto& probs = engine.run(frame, p, n);
            auto t0 = std::chrono::steady_clock::now();
            decide(probs, frame, info, threshold, decision);
            dec_ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            pre_ms.push_back(p); inf_ms.push_back(n);

            const std::string stem = (fs::path(out_dir) / fs::path(path).stem()).string();
            const size_t out = write_downlink(stem, frame, info, decision);
            bytes_in += frame.bytes(); bytes_out += out;
            tiles_total += int(decision.tiles.size()); tiles_kept += decision.kept;
            per_frame.push_back({{"frame", fs::path(path).stem().string()}, {"kept", decision.kept},
                                 {"tiles", decision.tiles.size()}, {"infer_ms", n},
                                 {"bytes_in", frame.bytes()}, {"bytes_out", out}});
            std::printf("%-58s %3d/%-3zu %6.1fms %7.1f%%\n", fs::path(path).filename().c_str(), decision.kept,
                        decision.tiles.size(), n, 100.0 * double(out) / double(frame.bytes()));
        }

        rusage ru{};
        getrusage(RUSAGE_SELF, &ru);
        std::printf("\n== %zu frames | threads %d%s | threshold %.2f ==\n", frames.size(), threads,
                    coreml ? " | CoreML" : "", threshold);
        std::printf("median preprocess %.2f ms | inference %.2f ms | decide %.3f ms\n", median(pre_ms),
                    median(inf_ms), median(dec_ms));
        std::printf("tiles kept %d / %d (%.1f%%)\n", tiles_kept, tiles_total, 100.0 * tiles_kept / tiles_total);
        std::printf("data in %.1f MB -> downlink %.1f MB (%.1f%%)\n", bytes_in / 1e6, bytes_out / 1e6,
                    100.0 * double(bytes_out) / double(bytes_in));
        std::printf("peak memory %.1f MB\n", ru.ru_maxrss / 1e6);   // macOS reports bytes

        if (!json_path.empty()) {                                    // for the dashboard
            nlohmann::json j = {
                {"model", fs::path(model).filename().string()}, {"model_bytes", fs::file_size(model)},
                {"threads", threads}, {"coreml", coreml}, {"threshold", threshold},
                {"frames", frames.size()}, {"median_preprocess_ms", median(pre_ms)},
                {"median_infer_ms", median(inf_ms)}, {"median_decide_ms", median(dec_ms)},
                {"tiles_kept", tiles_kept}, {"tiles_total", tiles_total},
                {"bytes_in", bytes_in}, {"bytes_out", bytes_out},
                {"peak_memory_bytes", ru.ru_maxrss}, {"per_frame", per_frame}};
            std::ofstream(json_path) << j.dump(2);
        }
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
