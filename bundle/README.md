# dsh-shiguan-memory (史官记忆引擎)

Local C++ probabilistic long-term memory for DeepSeek Harness: replaces
chat-history stuffing with a queryable memory store that forgets like a human,
clusters like a librarian, and shows you every change it ever made.

## Install

```bash
dsh plugin --profile <profile> add dsh-shiguan-memory
```

The package is self-contained: it ships the C++ engine, ONNX Runtime
(DirectML/CPU) and the bge-small-zh-v1.5 embedding model (~62 MB). No network
access is needed at runtime.

## Config

Default storage is `~/.dsh/shiguan-memory`; the engine binary and model resolve
relative to the package directory. Override in your profile patch
(`cordis.patch.yml`):

```yaml
- insert:
    - id: shiguan-memory
      name: 'dsh-shiguan-memory'
      config:
        # enginePath: 'D:\deepseek\shiguan\build\shiguan.exe'  # optional override
        root: 'D:\deep_seek_Memory'                            # store memories here
        db: 'D:\deep_seek_Memory\meta\index.db'
        injectSnapshot: true      # inject 「记忆档案」 snapshot each turn
        injectTools: true         # mem_read / mem_write / mem_confirm / mem_history / mem_migrate / mem_stats
        snapshotK: 6              # memories per snapshot
        snapshotBudget: 1200      # chars per snapshot
```

## Features

- **Probabilistic retrieval**: recency + importance + relevance scoring,
  BM25/RRF hybrid fusion, MMR diversity reranking, Personalized PageRank
  association recall.
- **Human-like lifecycle**: short-term gating → 5→1 consolidation, supersede
  version chain, lossy compression ladder (L0→L3) with keyword whitelist,
  Ebbinghaus scheduling, tombstone revival, TTL deletion.
- **Semantic clustering**: HAC clusters shown as categories in the
  「记忆轨迹」 panel (category → members → per-memory timeline).
- **Auditable & correctable**: every change is an event on a per-memory
  timeline; the panel lets you edit text, delete, or re-weight (pin)
  memories — all recorded in the audit trail. Tools: mem_correct / mem_delete.
- **Interoperability**: export the whole store to Markdown or JSONL
  (mem_export or the panel buttons) for backup/migration; re-import JSONL
  with the engine's `importjson` op (idempotent by id).
- **Local inference**: bge-small-zh-v1.5 ONNX embeddings on DirectML or CPU.
- **Incremental indexing**: writes update the index in O(1) instead of a full
  rebuild (measured 4.5s → 0.42s per write at 2,000 memories).

## Compatibility

Requires DeepSeek Harness `^0.2.2-rc.5`. Preview-release interfaces are still
changing; the plugin pins this version range and declares `dsh-plugin` in its
keywords for registry compatibility checks.

## License

[MIT](./LICENSE)
## 安全 / Security

- 全部本地运行：数据只写 `%USERPROFILE%\.dsh\shiguan-memory`（或配置的 root），无任何外部上报。
- **宿主身份校验**：插件每次启动生成随机令牌，仅回环地址可领取（`GET /shiguan/api/host`）；所有记忆读取/修改/删除接口必须携带 `x-shiguan-token`，否则 401。
- **同源校验（CSRF）**：写接口要求 `application/json` 且 Origin 与 Host 一致（桌面端无 Origin 场景按 Sec-Fetch-Site 判定）。
- **导入路径白名单**：`mem_migrate` / `importjson` 仅接受用户目录 / TEMP / 记忆库内的 `.md/.txt/.json/.jsonl` 文件（≤64MB），版本恢复的时间戳仅允许数字与下划线（防路径穿越）。
- 14B 网页侧（8100）CORS 仅同源放行，任意网站无法跨域读取记忆。
