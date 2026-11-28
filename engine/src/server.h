#pragma once
#include <string>

namespace shiguan {

// stdio JSONL 服务模式：每行一个 JSON 请求，每行一个 JSON 响应。
// 崩溃契约：进程退出即由外层（DSH 插件壳）重启，日志/状态落盘可恢复。
int serve(const std::string& root, const std::string& db_path,
          int threads, int idle_janitor_sec);

}
