#pragma once
#include <string>
#include <vector>
#include "store.h"
#include "graph.h"

struct sqlite3;

namespace shiguan {

struct IndexRow {
    Meta meta;
    std::string path;
    std::vector<float> vec;
};

// SQLite 薄封装（WAL）。索引可重建：正文 Markdown 才是真源。
struct Database {
    bool open(const std::string& path);
    bool exec(const std::string& sql);
    int changes();          // 上条 SQL 影响行数
    void close();
    sqlite3* raw = nullptr;
    std::string err;
};

// 从真源 Markdown 全量重建索引（drop & recreate + 事务插入 + 关联图边）
bool rebuild_index(const std::string& db_path,
                   const std::vector<StoredEntry>& entries,
                   const std::vector<std::vector<float>>& vecs);
// 单条增量索引（写路径 O(1)：不触发全量重建；表缺失时自动建表）
bool index_put(const std::string& db_path, const IndexRow& row);
bool index_remove(const std::string& db_path, const std::string& id);
// 读取索引（条目 + 向量）
bool load_index(const std::string& db_path, std::vector<IndexRow>& out);
// 关联图边：读取 / Hebbian 共读强化 / 时间衰减
bool load_edges(const std::string& db_path, std::vector<Edge>& out);
bool co_read(const std::string& db_path, const std::string& a,
             const std::string& b, int64_t now, float eta = 0.1f);
// 写时建边（相关度评估落库）：a<b 规范化，权重初值 = cos；已存在取较大值
bool edge_put(const std::string& db_path, const std::string& a,
              const std::string& b, float w, int64_t now);
// 清除与某条记忆相关的全部边（正文变更/删除后重建）
bool edge_clear_for(const std::string& db_path, const std::string& id);
int apply_decay(const std::string& db_path, int64_t now,
                int64_t max_age_sec, float gamma = 0.9f);

// 别名表（字面提及检测）：(alias, id)
bool load_aliases(const std::string& db_path,
                  std::vector<std::pair<std::string, std::string>>& out);
// stats KV（防抖命中计数等）
std::string stat_get(const std::string& db_path, const std::string& key);
void stat_set(const std::string& db_path, const std::string& key, const std::string& value);

// ---- 记忆变更轨迹（events 为追加日志，rebuild 不清除） ----
struct MemEvent {
    int64_t ts = 0;
    std::string id, type, detail;
};
// 记录事件：type ∈ created/superseded/skipped/compressed/archived/revived/
//            deleted/temp_archived/pend_confirmed/pend_expired/read/merged
void event_log(const std::string& db_path, const std::string& mem_id,
               const std::string& type, const std::string& detail);
// 指定时间戳的事件（回填用）
void event_log_at(const std::string& db_path, const std::string& mem_id,
                  const std::string& type, const std::string& detail, int64_t ts);
// 读取轨迹：mem_id 为空=全量（按时间倒序，limit<=0=不限制）
bool load_events(const std::string& db_path, const std::string& mem_id,
                 int limit, std::vector<MemEvent>& out);
// 某记忆是否已有轨迹事件（回填用）
bool has_events(const std::string& db_path, const std::string& mem_id);

}
