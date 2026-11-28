#include "resources.h"
#define NOMINMAX
#include <windows.h>
#include <filesystem>
#include <thread>
#include <cmath>

namespace fs = std::filesystem;

namespace shiguan {

static double to_double(const FILETIME& ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (double)u.QuadPart;
}

double cpu_load() {
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) return 0.0;
    double i = to_double(idle), k = to_double(kernel), u = to_double(user);
    double total = k + u;
    static double prev_idle = 0.0, prev_total = 0.0;
    double d_idle = i - prev_idle, d_total = total - prev_total;
    prev_idle = i;
    prev_total = total;
    if (d_total <= 0) return 0.0;
    double load = 1.0 - d_idle / d_total;
    if (load < 0) load = 0;
    if (load > 1) load = 1;
    return load;
}

static std::string wto_u8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    while (!s.empty() && s.back() == '\0') s.pop_back();
    return s;
}

std::string gpu_name() {
    DISPLAY_DEVICEW dd;
    ZeroMemory(&dd, sizeof(dd));
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++) {
        if (dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)
            return wto_u8(dd.DeviceString);
    }
    return "";
}

QuotaInfo quota_check(const std::string& root, long long max_bytes) {
    QuotaInfo q;
    q.max = max_bytes;
    try {
        for (auto& de : fs::recursive_directory_iterator(fs::u8path(root))) {
            if (de.is_regular_file()) {
                std::error_code ec;
                q.used += (long long)de.file_size(ec);
            }
        }
    } catch (...) {}
    q.over = q.used > q.max;
    return q;
}

int adaptive_threads() {
    int cores = std::max(1, (int)std::thread::hardware_concurrency());
    double load = cpu_load();
    int t = (int)std::lround(cores * (1.0 - load));
    if (t < 1) t = 1;
    if (t > cores) t = cores;
    return t;
}

}
