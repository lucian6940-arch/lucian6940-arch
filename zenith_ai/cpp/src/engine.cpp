#include "engine.hpp"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace zenith {

using Clock = std::chrono::steady_clock;
static double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

ModelInfo ModelInfo::load(const std::string& json_path) {
    std::ifstream f(json_path);
    if (!f) throw std::runtime_error("cannot open " + json_path);
    auto j = nlohmann::json::parse(f);
    ModelInfo m;
    m.band_indices = j.at("band_indices").get<std::vector<int>>();
    m.reflectance_scale = j.at("reflectance_scale").get<float>();
    m.clip_max = j.at("clip_max").get<float>();
    m.input_size = j.at("input_size").get<int>();
    m.stride = j.at("stride").get<int>();
    m.tile = j.at("tile").get<int>();
    m.classes = j.at("classes").get<std::vector<std::string>>();
    m.keep_threshold = j.value("keep_threshold", 0.5f);
    return m;
}

struct Engine::Impl {
    ModelInfo info;
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "zenith"};
    Ort::Session session{nullptr};
    Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    std::vector<float> input;    // [band][row][col], allocated once
    std::vector<float> output;   // [class][gy][gx], allocated once
    Ort::Value in_tensor{nullptr}, out_tensor{nullptr};
};

Engine::Engine(const std::string& onnx_path, const ModelInfo& info, int threads, bool use_coreml)
    : impl_(std::make_unique<Impl>()) {
    auto& I = *impl_;
    I.info = info;

    Ort::SessionOptions so;
    so.SetIntraOpNumThreads(threads);
    so.SetInterOpNumThreads(1);
    so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    if (use_coreml) {
        try {
            so.AppendExecutionProvider("CoreML", {});
        } catch (const Ort::Exception& e) {
            std::cerr << "CoreML not available, using CPU: " << e.what() << "\n";
        }
    }
    I.session = Ort::Session(I.env, onnx_path.c_str(), so);

    const int64_t C = int64_t(info.band_indices.size()), S = info.input_size;
    const int64_t K = int64_t(info.classes.size()), G = info.grid();
    I.input.assign(size_t(C * S * S), 0.f);
    I.output.assign(size_t(K * G * G), 0.f);
    const int64_t in_shape[] = {1, C, S, S}, out_shape[] = {1, K, G, G};
    I.in_tensor = Ort::Value::CreateTensor<float>(I.mem, I.input.data(), I.input.size(), in_shape, 4);
    I.out_tensor = Ort::Value::CreateTensor<float>(I.mem, I.output.data(), I.output.size(), out_shape, 4);
}

Engine::~Engine() = default;

const std::vector<float>& Engine::run(const Frame& frame, double& preprocess_ms, double& infer_ms) {
    auto& I = *impl_;
    const auto& m = I.info;
    const size_t S = size_t(m.input_size);
    if (frame.height != S || frame.width != S)
        throw std::runtime_error("frame size does not match model input");

    // Preprocess: pick the model's bands, convert to reflectance, clamp.
    auto t0 = Clock::now();
    const size_t plane = S * S;
    for (size_t c = 0; c < m.band_indices.size(); ++c) {
        const int b = m.band_indices[c];
        if (b >= frame.bands) throw std::runtime_error("frame is missing a band the model needs");
        const uint16_t* src = frame.band(b);
        float* dst = I.input.data() + c * plane;
        for (size_t i = 0; i < plane; ++i)
            dst[i] = std::min(float(src[i]) * m.reflectance_scale, m.clip_max);
    }
    preprocess_ms = ms_since(t0);

    auto t1 = Clock::now();
    const char* in_names[] = {"frame"};
    const char* out_names[] = {"probs"};
    I.session.Run(Ort::RunOptions{nullptr}, in_names, &I.in_tensor, 1, out_names, &I.out_tensor, 1);
    infer_ms = ms_since(t1);
    return I.output;
}

}  // namespace zenith
