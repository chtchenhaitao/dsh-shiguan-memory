#pragma once
#include <string>

namespace shiguan {

// CPU 总负载 0..1（GetSystemTimes 差值法，两次调用间隔决定精度）
double cpu_load();

// 主显示器 GPU 名称（EnumDisplayDevicesW，零额外依赖，仅探测）
std::string gpu_name();

struct QuotaInfo {
    long long used = 0;
    long long max = 0;
    bool over = false;
};

// 存储配额检查：递归统计 <root> 大小（默认上限 2GB）
QuotaInfo quota_check(const std::string& root, long long max_bytes = 2LL * 1024 * 1024 * 1024);

// 自适应线程数：clamp(round(cores * (1 - cpu_load)), 1, cores)
int adaptive_threads();

}
