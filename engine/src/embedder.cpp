#define ORT_API_MANUAL_INIT 1
#include "onnxruntime_c_api.h"
#include "embedder.h"
#include <windows.h>
#include <algorithm>
#include <cmath>

namespace shiguan {

bool Embedder::load(const std::string& dll_path, const std::string& model_path, int threads) {
    dll = LoadLibraryA(dll_path.c_str());
    if (!dll) return false;
    auto OrtGetApiBase = (const OrtApiBase*(ORT_API_CALL*)(void))
        GetProcAddress((HMODULE)dll, "OrtGetApiBase");
    if (!OrtGetApiBase) return false;
    api = OrtGetApiBase()->GetApi(ORT_API_VERSION);
    if (!api) return false;

    if (api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "shiguan", &env) != nullptr) return false;

    std::wstring wpath(model_path.begin(), model_path.end());
    OrtStatus* st = nullptr;

    // 执行提供者回退链：优先 DirectML（本机任意 DX12 显卡，含核显），失败回 CPU
    OrtSessionOptions* so = nullptr;
    api->CreateSessionOptions(&so);
    api->SetIntraOpNumThreads(so, threads > 0 ? threads : 2);
    api->SetSessionGraphOptimizationLevel(so, ORT_ENABLE_ALL);
    if (api->SessionOptionsAppendExecutionProvider) {
        const char* dml_keys[] = {"device_id"};
        const char* dml_vals[] = {"0"};
        api->SessionOptionsAppendExecutionProvider(so, "DmlExecutionProvider",
                                                   dml_keys, dml_vals, 1);
        st = api->CreateSession(env, wpath.c_str(), so, &session);
        if (st == nullptr) {
            provider = "dml";
        } else {
            const char* msg = api->GetErrorMessage(st);
            dml_err = msg ? msg : "unknown";
            api->ReleaseStatus(st);
            api->ReleaseSessionOptions(so);
            so = nullptr;
            api->CreateSessionOptions(&so);
            api->SetIntraOpNumThreads(so, threads > 0 ? threads : 2);
            api->SetSessionGraphOptimizationLevel(so, ORT_ENABLE_ALL);
            st = api->CreateSession(env, wpath.c_str(), so, &session);
        }
    } else {
        st = api->CreateSession(env, wpath.c_str(), so, &session);
    }
    api->ReleaseSessionOptions(so);
    if (st != nullptr) { api->ReleaseStatus(st); return false; }

    api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info);
    api->GetAllocatorWithDefaultOptions(&alloc);

    size_t nin = 0, nout = 0;
    api->SessionGetInputCount(session, &nin);
    api->SessionGetOutputCount(session, &nout);
    for (size_t i = 0; i < nin; i++) {
        char* name = nullptr;
        api->SessionGetInputName(session, i, alloc, &name);
        in_names.push_back(name);
    }
    for (size_t i = 0; i < nout; i++) {
        char* name = nullptr;
        api->SessionGetOutputName(session, i, alloc, &name);
        out_names.push_back(name);
    }
    ok = true;
    return true;
}

std::vector<float> Embedder::embed(const std::vector<int64_t>& ids, int max_len) {
    std::vector<float> out;
    if (!ok) return out;

    int n = (int)std::min<size_t>(ids.size(), (size_t)max_len);
    std::vector<int64_t> input(n), mask(n, 1), ttype(n, 0);
    for (int i = 0; i < n; i++) input[i] = ids[i];
    const int64_t shape[2] = {1, n};

    auto make_tensor = [&](const int64_t* data) -> OrtValue* {
        OrtValue* v = nullptr;
        OrtStatus* st = api->CreateTensorWithDataAsOrtValue(
            mem_info, (void*)data, (size_t)n * sizeof(int64_t),
            shape, 2, ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &v);
        if (st) { api->ReleaseStatus(st); return nullptr; }
        return v;
    };
    OrtValue* v1 = make_tensor(input.data());
    OrtValue* v2 = make_tensor(mask.data());
    OrtValue* v3 = make_tensor(ttype.data());
    if (!v1 || !v2 || !v3) return out;

    OrtRunOptions* ro = nullptr;
    api->CreateRunOptions(&ro);
    const OrtValue* ins[3] = {v1, v2, v3};
    OrtValue* outs = nullptr;
    OrtStatus* st = api->Run(session, ro, in_names.data(), ins, 3,
                             out_names.data(), 1, &outs);
    api->ReleaseRunOptions(ro);
    api->ReleaseValue(v1);
    api->ReleaseValue(v2);
    api->ReleaseValue(v3);
    if (st) { api->ReleaseStatus(st); return out; }

    // 输出 {1, n, H}，均值池化
    OrtTensorTypeAndShapeInfo* info = nullptr;
    api->GetTensorTypeAndShape(outs, &info);
    size_t cnt = 0;
    api->GetTensorShapeElementCount(info, &cnt);
    int64_t dims[4] = {0, 0, 0, 0};
    size_t ndim = 0;
    api->GetDimensionsCount(info, &ndim);
    if (ndim > 4) ndim = 4;
    api->GetDimensions(info, dims, ndim);
    const float* data = nullptr;
    api->GetTensorMutableData(outs, (void**)&data);
    size_t hdim = ndim >= 3 ? (size_t)dims[2] : (n > 0 ? cnt / (size_t)n : 0);
    if (hdim == 0) hdim = 512;
    out.assign(hdim, 0.0f);
    for (int i = 0; i < n; i++)
        for (size_t j = 0; j < hdim; j++)
            out[j] += data[(size_t)i * hdim + j];
    for (auto& x : out) x /= (float)n;
    api->ReleaseValue(outs);

    float norm = 0.0f;
    for (float x : out) norm += x * x;
    norm = std::sqrt(norm);
    if (norm > 1e-8f) for (auto& x : out) x /= norm;
    return out;
}

}
