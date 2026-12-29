// Preprocessing + neural network inference. The only file that knows about ONNX Runtime,
// so moving to another accelerator (TensorRT, Movidius, FPGA) means replacing this one.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "frame.hpp"

namespace zenith {

struct ModelInfo {
    std::vector<int> band_indices;      // which raw bands the model uses, in order
    float reflectance_scale = 1e-4f;
    float clip_max = 1.5f;
    int input_size = 512;
    int stride = 8;                     // output cell = stride x stride pixels
    int tile = 64;                      // keep/drop granularity
    std::vector<std::string> classes;
    float keep_threshold = 0.5f;

    int grid() const { return input_size / stride; }   // output cells per side
    static ModelInfo load(const std::string& json_path);
};

class Engine {
public:
    Engine(const std::string& onnx_path, const ModelInfo& info, int threads, bool use_coreml);
    ~Engine();

    // Frame -> class probabilities, layout [class][gy][gx], size classes * grid * grid.
    // Returned buffer is owned by the engine and reused on every call.
    const std::vector<float>& run(const Frame& frame, double& preprocess_ms, double& infer_ms);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace zenith
