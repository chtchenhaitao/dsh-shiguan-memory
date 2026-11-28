#pragma once
#include <vector>
#include <string>
#include <cstdint>

struct OrtEnv;
struct OrtSession;
struct OrtMemoryInfo;
struct OrtAllocator;
struct OrtApi;

namespace shiguan {

// ONNX Runtime C API 动态加载版（无需 .lib，只需 onnxruntime.dll）。
// 模型：Xenova/bge-small-zh-v1.5 量化导出，输出 last_hidden_state，均值池化 + L2。
struct Embedder {
    bool load(const std::string& dll_path, const std::string& model_path, int threads);
    std::vector<float> embed(const std::vector<int64_t>& ids, int max_len = 512);

    bool ok = false;
    std::string provider = "cpu"; // 实际使用的执行提供者（dml 或 cpu）
    std::string dml_err;          // DML 失败原因（诊断）

private:
    void* dll = nullptr;
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    OrtSession* session = nullptr;
    OrtMemoryInfo* mem_info = nullptr;
    OrtAllocator* alloc = nullptr;
    std::vector<const char*> in_names, out_names;
};

}
