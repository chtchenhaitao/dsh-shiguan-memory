#pragma once
#include <string>
#include "tokenizer.h"
#include "embedder.h"

namespace shiguan {

struct ReviveStats { int revived = 0, low_hits = 0; };

// 墓碑复活：双通道提及检测 + 防抖 + 节省律回补
//   语义通道：cos(query, 墓碑) >= theta_revive → 立即复活
//   字面通道：query 的 ASCII 别名命中墓碑的别名表 → 立即复活
//   防抖：连续 2 轮中等命中 [theta_revive-delta, theta_revive) → 复活
//   节省律：level = max(level-1, 0)，reads += 5（强度加成 → 自然保护期）
ReviveStats revive_check(const std::string& root, const std::string& db_path,
                         const std::string& query,
                         Tokenizer& tok, Embedder& emb,
                         double theta_revive = 0.7, double delta = 0.1);

// TTL 清扫：墓碑超过 ttl_days 未提及 → 物理删除（审计日志保留）
int ttl_janitor(const std::string& root, int ttl_days = 180);

// 待确认队列：pending/<id>.md；确认 → LTM（upsert）；超期 → 归档
bool pend_add(const std::string& root, const std::string& id, const std::string& domain,
              const std::string& type, float importance, const std::string& text);
bool pend_confirm(const std::string& root, const std::string& db_path, const std::string& id,
                  Tokenizer& tok, Embedder& emb);
int pend_expire(const std::string& root, int max_days = 14);

}
