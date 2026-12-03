#include "db.h"
#include <filesystem>
#include <cstring>
#include <ctime>
#include "sqlite3.h"

static void ensure_db_dir(const std::string& db_path) {
    try {
        size_t pos = db_path.find_last_of("\\/");
        if (pos != std::string::npos && pos > 0)
            std::filesystem::create_directories(std::filesystem::u8path(db_path.substr(0, pos)));
    } catch (...) { }
}


namespace shiguan {

bool Database::open(const std::string& path) {
    if (sqlite3_open(path.c_str(), &raw) != SQLITE_OK) {
        err = raw ? sqlite3_errmsg(raw) : "open failed";
        return false;
    }
    exec("PRAGMA journal_mode=WAL;");
    exec("PRAGMA synchronous=NORMAL;");
    return true;
}

bool Database::exec(const std::string& sql) {
    char* emsg = nullptr;
    if (sqlite3_exec(raw, sql.c_str(), nullptr, nullptr, &emsg) != SQLITE_OK) {
        err = emsg ? emsg : "exec failed";
        if (emsg) sqlite3_free(emsg);
        return false;
    }
    return true;
}

int Database::changes() {
    return raw ? sqlite3_changes(raw) : 0;
}

void Database::close() {
    if (raw) { sqlite3_close(raw); raw = nullptr; }
}

static std::string esc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\'') out += "''";
        else out += c;
    }
    return out;
}

bool rebuild_index(const std::string& db_path,
                   const std::vector<StoredEntry>& entries,
                   const std::vector<std::vector<float>>& vecs) {
    ensure_db_dir(db_path);
    Database db;
    if (!db.open(db_path)) return false;
    db.exec("DROP TABLE IF EXISTS entries;");
    db.exec("DROP TABLE IF EXISTS vectors;");
    db.exec("DROP TABLE IF EXISTS stats;");
    db.exec("DROP TABLE IF EXISTS edges;");
    db.exec("DROP TABLE IF EXISTS aliases;");
    // events 是追加日志，rebuild 不清除（变更轨迹持久化）
    db.exec("CREATE TABLE IF NOT EXISTS events ("
            "seq INTEGER PRIMARY KEY AUTOINCREMENT, ts INTEGER, mem_id TEXT,"
            "type TEXT, detail TEXT);");
    db.exec("CREATE TABLE entries ("
            "id TEXT PRIMARY KEY, path TEXT, domain TEXT, type TEXT, cluster TEXT,"
            "state TEXT, importance REAL, created INTEGER, last_read INTEGER,"
            "reads INTEGER, level INTEGER);");
    db.exec("CREATE TABLE vectors (id TEXT PRIMARY KEY, dim INTEGER, vec BLOB);");
    db.exec("CREATE TABLE stats (key TEXT PRIMARY KEY, value TEXT);");
    db.exec("CREATE TABLE edges (a TEXT, b TEXT, w REAL, last_co INTEGER,"
            "PRIMARY KEY(a,b));");
    db.exec("CREATE TABLE aliases (alias TEXT, id TEXT);");
    db.exec("BEGIN;");
    for (size_t i = 0; i < entries.size(); i++) {
        const auto& e = entries[i];
        std::string sql = "INSERT INTO entries VALUES ('" + esc(e.meta.id) + "','"
            + esc(e.path) + "','" + esc(e.meta.domain) + "','" + esc(e.meta.type)
            + "','" + esc(e.meta.cluster) + "','" + esc(e.meta.state) + "',"
            + std::to_string(e.meta.importance) + ","
            + std::to_string(e.meta.created) + "," + std::to_string(e.meta.last_read)
            + "," + std::to_string(e.meta.reads) + "," + std::to_string(e.meta.level) + ");";
        db.exec(sql);

        if (i < vecs.size() && !vecs[i].empty()) {
            std::string blob;
            blob.resize(vecs[i].size() * sizeof(float));
            std::memcpy(blob.data(), vecs[i].data(), blob.size());
            sqlite3_stmt* st = nullptr;
            sqlite3_prepare_v2(db.raw,
                "INSERT INTO vectors VALUES (?,?,?);", -1, &st, nullptr);
            sqlite3_bind_text(st, 1, e.meta.id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st, 2, (int)vecs[i].size());
            sqlite3_bind_blob(st, 3, blob.data(), (int)blob.size(), SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
    }
    // 关联图：cos 稀疏边（tau=0.45, 每节点 top 6），边权初值=cos，可随时重建
    {
        std::vector<std::string> ids;
        for (auto& e : entries) ids.push_back(e.meta.id);
        auto edges = build_edges(ids, vecs, 0.45f, 6);
        for (auto& e : edges) {
            std::string sql = "INSERT INTO edges VALUES ('" + esc(e.a) + "','"
                + esc(e.b) + "'," + std::to_string(e.w) + ",0);";
            db.exec(sql);
        }
    }
    // 别名表：从正文抽 ASCII 专名（命令/路径/参数），供字面提及检测
    {
        for (auto& e : entries) {
            for (auto& al : extract_aliases(e.text)) {
                std::string sql = "INSERT INTO aliases VALUES ('" + esc(al) + "','"
                    + esc(e.meta.id) + "');";
                db.exec(sql);
            }
        }
    }
    db.exec("COMMIT;");
    db.close();
    return true;
}

// 单条增量索引：upsert entries+vectors（表缺失时自动建）
// 确保索引库父目录存在（新库首次写入时 meta/ 可能尚未创建）

bool index_put(const std::string& db_path, const IndexRow& r) {
    ensure_db_dir(db_path);
    Database db;
    if (!db.open(db_path)) return false;
    db.exec("CREATE TABLE IF NOT EXISTS events ("
            "seq INTEGER PRIMARY KEY AUTOINCREMENT, ts INTEGER, mem_id TEXT,"
            "type TEXT, detail TEXT);");
    db.exec("CREATE TABLE IF NOT EXISTS entries ("
            "id TEXT PRIMARY KEY, path TEXT, domain TEXT, type TEXT, cluster TEXT,"
            "state TEXT, importance REAL, created INTEGER, last_read INTEGER,"
            "reads INTEGER, level INTEGER);");
    db.exec("CREATE TABLE IF NOT EXISTS vectors (id TEXT PRIMARY KEY, dim INTEGER, vec BLOB);");
    db.exec("BEGIN;");
    db.exec("INSERT OR REPLACE INTO entries VALUES ('" + esc(r.meta.id) + "','"
            + esc(r.path) + "','" + esc(r.meta.domain) + "','" + esc(r.meta.type)
            + "','" + esc(r.meta.cluster) + "','" + esc(r.meta.state) + "',"
            + std::to_string(r.meta.importance) + ","
            + std::to_string(r.meta.created) + "," + std::to_string(r.meta.last_read)
            + "," + std::to_string(r.meta.reads) + "," + std::to_string(r.meta.level) + ");");
    if (!r.vec.empty()) {
        std::string blob(r.vec.size() * sizeof(float), '\0');
        std::memcpy(blob.data(), r.vec.data(), blob.size());
        sqlite3_stmt* st = nullptr;
        sqlite3_prepare_v2(db.raw, "INSERT OR REPLACE INTO vectors VALUES (?,?,?);",
                           -1, &st, nullptr);
        sqlite3_bind_text(st, 1, r.meta.id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 2, (int)r.vec.size());
        sqlite3_bind_blob(st, 3, blob.data(), (int)blob.size(), SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
    db.exec("COMMIT;");
    db.close();
    return true;
}

// 单条删除：entries/vectors/edges/aliases 联动清理
bool index_remove(const std::string& db_path, const std::string& id) {
    Database db;
    if (!db.open(db_path)) return false;
    std::string q = esc(id);
    db.exec("BEGIN;");
    db.exec("DELETE FROM entries WHERE id='" + q + "';");
    db.exec("DELETE FROM vectors WHERE id='" + q + "';");
    db.exec("DELETE FROM edges WHERE a='" + q + "' OR b='" + q + "';");
    db.exec("DELETE FROM aliases WHERE id='" + q + "';");
    db.exec("COMMIT;");
    db.close();
    return true;
}

bool load_edges(const std::string& db_path, std::vector<Edge>& out) {
    sqlite3* db = nullptr;
    if (sqlite3_open(db_path.c_str(), &db) != SQLITE_OK) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT a,b,w,last_co FROM edges;", -1, &st, nullptr)
        != SQLITE_OK) {
        sqlite3_close(db);
        return false;
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        Edge e;
        e.a = (const char*)sqlite3_column_text(st, 0);
        e.b = (const char*)sqlite3_column_text(st, 1);
        e.w = (float)sqlite3_column_double(st, 2);
        e.last_co = sqlite3_column_int64(st, 3);
        out.push_back(std::move(e));
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return true;
}

bool co_read(const std::string& db_path, const std::string& a,
             const std::string& b, int64_t now, float eta) {
    Database db;
    if (!db.open(db_path)) return false;
    std::string sql = "INSERT INTO edges(a,b,w,last_co) VALUES ('" + esc(a) + "','"
        + esc(b) + "',0.5," + std::to_string(now) + ") ON CONFLICT(a,b) DO UPDATE SET "
        "w = w + " + std::to_string(eta) + "*(1.0-w), last_co = excluded.last_co;";
    db.exec(sql);
    db.close();
    return true;
}

bool edge_put(const std::string& db_path, const std::string& a,
              const std::string& b, float w, int64_t now) {
    if (a.empty() || b.empty() || a == b) return false;
    std::string x = a < b ? a : b;
    std::string y = a < b ? b : a;
    Database db;
    if (!db.open(db_path)) return false;
    std::string sql = "INSERT INTO edges(a,b,w,last_co) VALUES ('" + esc(x) + "','"
        + esc(y) + "'," + std::to_string(w) + "," + std::to_string(now) + ")"
        " ON CONFLICT(a,b) DO UPDATE SET w = MAX(w, excluded.w);";
    db.exec(sql);
    db.close();
    return true;
}

bool edge_clear_for(const std::string& db_path, const std::string& id) {
    Database db;
    if (!db.open(db_path)) return false;
    std::string q = esc(id);
    db.exec("DELETE FROM edges WHERE a='" + q + "' OR b='" + q + "';");
    db.close();
    return true;
}

int apply_decay(const std::string& db_path, int64_t now,
                int64_t max_age_sec, float gamma) {
    Database db;
    if (!db.open(db_path)) return 0;
    std::string sql = "UPDATE edges SET w = w*" + std::to_string(gamma)
        + " WHERE last_co > 0 AND last_co < " + std::to_string(now - max_age_sec) + ";";
    db.exec(sql);
    int n = db.changes();
    db.close();
    return n;
}

bool load_aliases(const std::string& db_path,
                  std::vector<std::pair<std::string, std::string>>& out) {
    sqlite3* db = nullptr;
    if (sqlite3_open(db_path.c_str(), &db) != SQLITE_OK) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT alias,id FROM aliases;", -1, &st, nullptr)
        != SQLITE_OK) {
        sqlite3_close(db);
        return false;
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        out.push_back({(const char*)sqlite3_column_text(st, 0),
                       (const char*)sqlite3_column_text(st, 1)});
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return true;
}

std::string stat_get(const std::string& db_path, const std::string& key) {
    sqlite3* db = nullptr;
    if (sqlite3_open(db_path.c_str(), &db) != SQLITE_OK) return "";
    sqlite3_stmt* st = nullptr;
    std::string sql = "SELECT value FROM stats WHERE key='" + esc(key) + "';";
    std::string val;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        val = (const char*)sqlite3_column_text(st, 0);
    sqlite3_finalize(st);
    sqlite3_close(db);
    return val;
}

void stat_set(const std::string& db_path, const std::string& key, const std::string& value) {
    Database db;
    if (!db.open(db_path)) return;
    db.exec("INSERT INTO stats VALUES ('" + esc(key) + "','" + esc(value)
            + "') ON CONFLICT(key) DO UPDATE SET value=excluded.value;");
    db.close();
}

void event_log(const std::string& db_path, const std::string& mem_id,
               const std::string& type, const std::string& detail) {
    event_log_at(db_path, mem_id, type, detail, (int64_t)std::time(nullptr));
}

void event_log_at(const std::string& db_path, const std::string& mem_id,
                  const std::string& type, const std::string& detail, int64_t ts) {
    Database db;
    if (!db.open(db_path)) return;
    db.exec("CREATE TABLE IF NOT EXISTS events ("
            "seq INTEGER PRIMARY KEY AUTOINCREMENT, ts INTEGER, mem_id TEXT,"
            "type TEXT, detail TEXT);");
    std::string sql = "INSERT INTO events (ts, mem_id, type, detail) VALUES ("
        + std::to_string((long long)ts) + ",'" + esc(mem_id)
        + "','" + esc(type) + "','" + esc(detail) + "');";
    db.exec(sql);
    db.close();
}

bool load_events(const std::string& db_path, const std::string& mem_id,
                 int limit, std::vector<MemEvent>& out) {
    sqlite3* db = nullptr;
    if (sqlite3_open(db_path.c_str(), &db) != SQLITE_OK) return false;
    std::string sql = "SELECT ts,mem_id,type,detail FROM events";
    if (!mem_id.empty()) sql += " WHERE mem_id='" + esc(mem_id) + "'";
    sql += " ORDER BY seq DESC";
    if (limit > 0) sql += " LIMIT " + std::to_string(limit);
    sql += ";";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        sqlite3_close(db);
        return false;
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        MemEvent e;
        e.ts = sqlite3_column_int64(st, 0);
        e.id = (const char*)sqlite3_column_text(st, 1);
        e.type = (const char*)sqlite3_column_text(st, 2);
        e.detail = (const char*)sqlite3_column_text(st, 3);
        out.push_back(std::move(e));
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return true;
}

bool has_events(const std::string& db_path, const std::string& mem_id) {
    sqlite3* db = nullptr;
    if (sqlite3_open(db_path.c_str(), &db) != SQLITE_OK) return false;
    std::string sql = "SELECT COUNT(*) FROM events WHERE mem_id='" + esc(mem_id) + "';";
    sqlite3_stmt* st = nullptr;
    int cnt = 0;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) cnt = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return cnt > 0;
}

bool load_index(const std::string& db_path, std::vector<IndexRow>& out) {
    sqlite3* db = nullptr;
    if (sqlite3_open(db_path.c_str(), &db) != SQLITE_OK) return false;
    sqlite3_stmt* st = nullptr;
    const char* sql = "SELECT e.id,e.path,e.domain,e.type,e.cluster,e.state,"
                      "e.importance,e.created,e.last_read,e.reads,e.level,"
                      "v.dim,v.vec FROM entries e JOIN vectors v ON v.id=e.id;";
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) {
        sqlite3_close(db);
        return false;
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        IndexRow r;
        r.meta.id = (const char*)sqlite3_column_text(st, 0);
        r.path = (const char*)sqlite3_column_text(st, 1);
        r.meta.domain = (const char*)sqlite3_column_text(st, 2);
        r.meta.type = (const char*)sqlite3_column_text(st, 3);
        r.meta.cluster = (const char*)sqlite3_column_text(st, 4);
        r.meta.state = (const char*)sqlite3_column_text(st, 5);
        r.meta.importance = (float)sqlite3_column_double(st, 6);
        r.meta.created = sqlite3_column_int64(st, 7);
        r.meta.last_read = sqlite3_column_int64(st, 8);
        r.meta.reads = sqlite3_column_int(st, 9);
        r.meta.level = sqlite3_column_int(st, 10);
        int dim = sqlite3_column_int(st, 11);
        const void* blob = sqlite3_column_blob(st, 12);
        int nbytes = sqlite3_column_bytes(st, 12);
        if (dim > 0 && blob && nbytes >= dim * (int)sizeof(float)) {
            r.vec.resize(dim);
            std::memcpy(r.vec.data(), blob, dim * sizeof(float));
        }
        out.push_back(std::move(r));
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return true;
}

}
