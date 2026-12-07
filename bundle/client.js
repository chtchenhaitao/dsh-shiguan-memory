window.__ModuleLoader__.load({
  id: 'dsh-shiguan-memory',
  factory(require) {
    const React = require('react')
    const h = React.createElement

    const TYPE_ICON = {
      created: '🆕', read: '📖', compressed: '🗜️', archived: '🗄️',
      revived: '💡', deleted: '❌', superseded: '🔀', skipped: '⏭️',
      temp_archived: '🗄️', pend_confirmed: '✅', pend_expired: '⏳',
      corrected: '✏️', pinned: '📌',
    }
    const TYPE_WORD = {
      created: '创建', read: '被读取', compressed: '压缩', archived: '归档',
      revived: '复活', deleted: '删除', superseded: '合并', skipped: '跳过',
      temp_archived: '临时归档', pend_confirmed: '确认入库', pend_expired: '待确认过期',
      corrected: '手动修正', pinned: '调整重要性',
    }
    const TYPE_META = {
      fact: { label: '事实', color: '#3aa655' },
      rule: { label: '规则', color: '#9b59b6' },
      user: { label: '用户要求', color: '#c0392b' },
      temp: { label: '临时', color: '#7f8c8d' },
    }
    const DOMAIN_LABEL = {
      global: '通用', local: '本机', dev: '开发', game: '游戏', wechat: '微信', project: '项目',
    }

    function Badge({ text, color, border }) {
      return h('span', {
        style: {
          background: color || 'transparent',
          color: color ? '#fff' : 'var(--dsw-alias-text-secondary)',
          border: color ? 'none' : '1px solid var(--dsw-alias-divider)',
          borderRadius: 4, padding: '0 6px', fontSize: 11, lineHeight: '18px',
          whiteSpace: 'nowrap', flexShrink: 0,
        },
      }, text)
    }
    function TypeBadge({ type, domain }) {
      const m = TYPE_META[type] || { label: type, color: '#888' }
      return h('span', { style: { display: 'inline-flex', gap: 4, alignItems: 'center', flexShrink: 0 } },
        h(Badge, { text: m.label, color: m.color }),
        h(Badge, { text: DOMAIN_LABEL[domain] || domain }))
    }

    function relTime(ts) {
      const diff = Date.now() / 1000 - ts
      if (diff < 60) return '刚刚'
      if (diff < 3600) return Math.floor(diff / 60) + ' 分钟前'
      if (diff < 86400) return Math.floor(diff / 3600) + ' 小时前'
      if (diff < 86400 * 30) return Math.floor(diff / 86400) + ' 天前'
      const d = new Date(ts * 1000)
      return `${d.getMonth() + 1}月${d.getDate()}日`
    }
    function parseDetail(detail) {
      const out = { level: '', len: '', sim: '', reads: '', target: '', imp: '' }
      if (!detail) return out
      const lv = detail.match(/^L(\d)/)
      if (lv) out.level = lv[1]
      const len = detail.match(/(\d+)->(\d+)/)
      if (len) out.len = len[1] + ' → ' + len[2] + ' 字'
      const sim = detail.match(/sim=([0-9.]+)/)
      if (sim) out.sim = Math.round(Number(sim[1]) * 100) + '%'
      const rd = detail.match(/reads=(\d+)/)
      if (rd) out.reads = rd[1]
      const tg = detail.match(/merged into (\S+)/)
      if (tg) out.target = tg[1]
      const ip = detail.match(/importance=([0-9.]+)/)
      if (ip) out.imp = Math.round(Number(ip[1]) * 100) + '%'
      return out
    }
    function humanize(ev, entry) {
      const d = parseDetail(ev.detail)
      const name = entry?.text ? entry.text.slice(0, 36) + (entry.text.length > 36 ? '…' : '') : ev.id
      switch (ev.type) {
        case 'created': return `创建了记忆「${name}」`
        case 'read': return `被读取${d.reads ? '（累计 ' + d.reads + ' 次）' : ''}：「${name}」`
        case 'compressed': return `压缩到 L${d.level}${d.len ? '（' + d.len + '）' : ''}：「${name}」`
        case 'archived': return `归档：「${name}」`
        case 'revived': return `复活了记忆：「${name}」`
        case 'deleted': return `彻底删除：「${ev.id}」`
        case 'superseded': return `合并进 ${d.target}：「${name}」`
        case 'pend_confirmed': return `待确认记忆转正：「${name}」`
        case 'pend_expired': return `待确认记忆过期归档：「${ev.id}」`
        case 'corrected': return `手动修正了记忆（${d.len || '已更新'}）：「${name}」`
        case 'pinned': return `调整了重要性（${d.imp || ''}）：「${name}」`
        case 'temp_archived': return `临时记忆到期归档：「${name}」`
        case 'skipped': return `跳过重复写入：「${name}」`
        default: return `${ev.type}：${ev.id}`
      }
    }

    function StatCard({ label, value }) {
      return h('div', {
        style: {
          background: 'var(--dsw-alias-bg-secondary)', borderRadius: 8, padding: '10px 14px',
          minWidth: 90, textAlign: 'center',
        },
      },
      h('div', { style: { fontSize: 20, fontWeight: 700 } }, String(value)),
      h('div', { style: { fontSize: 12, color: 'var(--dsw-alias-text-tertiary)', marginTop: 2 } }, label))
    }

    const API_BASES = ['/shiguan', '/shiguan-mem', '/shiguan-api']
    let apiBase = null
    // 宿主令牌：从 /api/host 领取（仅本机回环），之后所有 API 带 x-shiguan-token
    let hostToken = ''
    async function ensureHostToken(base) {
      if (hostToken) return hostToken
      try {
        const r = await fetch(base + '/api/host')
        if (r.ok) {
          const j = await r.json()
          if (j && j.token) { hostToken = j.token; return hostToken }
        }
      } catch { }
      return ''
    }
    async function apiFetch(base, path, opts) {
      const o = opts ? Object.assign({}, opts) : {}
      const tk = await ensureHostToken(base)
      o.headers = Object.assign({}, o.headers || {}, tk ? { 'x-shiguan-token': tk } : {})
      let r = await fetch(base + path, o)
      if (r.status === 401) {
        hostToken = ''
        const tk2 = await ensureHostToken(base)
        if (tk2) {
          o.headers = Object.assign({}, o.headers, { 'x-shiguan-token': tk2 })
          r = await fetch(base + path, o)
        }
      }
      return r
    }
    async function apiGet(path) {
      const bases = apiBase ? [apiBase, ...API_BASES] : API_BASES
      let lastErr = null
      for (const b of bases) {
        try {
          const r = await apiFetch(b, path)
          if (r.ok) { apiBase = b; return await r.json() }
          let detail = ''
          try { const j = await r.json(); detail = (j && j.error) || '' } catch { }
          if (r.status === 500) { apiBase = b; throw new Error(detail || 'engine error') }
          lastErr = new Error('HTTP ' + r.status + (detail ? '：' + detail : ''))
        } catch (e) { lastErr = e }
      }
      throw new Error('记忆轨迹 API 不可达（已尝试 ' + API_BASES.join(' / ') + '）' + (lastErr ? ': ' + lastErr.message : ''))
    }
    async function apiPost(path, body) {
      const bases = apiBase ? [apiBase, ...API_BASES] : API_BASES
      let lastErr = null
      for (const b of bases) {
        try {
          const r = await apiFetch(b, path, {
            method: 'POST',
            headers: { 'content-type': 'application/json' },
            body: JSON.stringify(body),
          })
          if (r.ok) { apiBase = b; return await r.json() }
          let detail = ''
          try { const j = await r.json(); detail = (j && j.error) || '' } catch { }
          if (r.status === 500) { apiBase = b; throw new Error(detail || 'engine error') }
          lastErr = new Error('HTTP ' + r.status + (detail ? '：' + detail : ''))
        } catch (e) { lastErr = e }
      }
      throw new Error('操作失败' + (lastErr ? ': ' + lastErr.message : ''))
    }

    // 桌面壳（Electron/WebView）可能禁用 window.confirm 并静默返回 false，
    // 导致“点了删除没反应”。这里改用「二次点击确认」（8 秒有效）。
    function useTwoClick(ms) {
      const [pending, setPending] = React.useState(null)
      const timer = React.useRef(null)
      const ask = (key) => {
        if (pending === key) { setPending(null); if (timer.current) clearTimeout(timer.current); return true }
        setPending(key)
        if (timer.current) clearTimeout(timer.current)
        timer.current = setTimeout(() => setPending(null), ms || 8000)
        return false
      }
      return [pending, ask]
    }

    function TrajectoryView() {
      const [data, setData] = React.useState(null)
      const [error, setError] = React.useState('')
      const [q, setQ] = React.useState('')
      const [view, setView] = React.useState('cats') // cats | feed | lanes | all
      const [cat, setCat] = React.useState(null)     // 聚焦类别 key
      const [focus, setFocus] = React.useState(null) // 聚焦记忆 id
      const [editText, setEditText] = React.useState(null)
      const [busy, setBusy] = React.useState(false)
      const [notice, setNotice] = React.useState('')
      const [versions, setVersions] = React.useState([])
      const [pendingAsk, ask] = useTwoClick(8000)

      const load = React.useCallback(() => {
        Promise.all([
          apiGet('/api/history?limit=3000'),
          apiGet('/api/entries'),
        ]).then(([hres, eres]) => {
          if (!hres.ok) throw new Error(hres.error || 'history failed')
          setData({ events: hres.events || [], entries: eres.entries || [] })
          setError('')
        }).catch((e) => setError('加载失败: ' + String(e)))
      }, [])

      React.useEffect(() => { load() }, [load])
      React.useEffect(() => {
        setEditText(null)
        setNotice('')
        setVersions([])
        if (!focus) return
        apiGet('/api/get?id=' + encodeURIComponent(focus))
          .then((r) => { if (r && r.entry) setEditText(r.entry.text ?? '') })
          .catch(() => setEditText(''))
        apiGet('/api/versions?id=' + encodeURIComponent(focus))
          .then((r) => setVersions(Array.isArray(r?.versions) ? r.versions : []))
          .catch(() => setVersions([]))
      }, [focus])

      if (error) {
        return h('div', { style: { padding: 16, color: 'var(--dsw-alias-text-tertiary)' } },
          error, h('button', { onClick: load, style: { marginLeft: 8 } }, '重试'))
      }
      if (!data) return h('div', { style: { padding: 16, color: 'var(--dsw-alias-text-tertiary)' } }, '加载中…')

      const { events, entries } = data
      const byId = {}
      entries.forEach((e) => { byId[e.id] = e })
      const latestTs = {}
      events.forEach((ev) => {
        if (!latestTs[ev.id] || ev.ts > latestTs[ev.id]) latestTs[ev.id] = ev.ts
      })

      // ---- 归类：语义簇（HAC 子簇）优先；无簇的按类型归"其他" ----
      const cats = {}
      entries.forEach((e) => {
        let key
        if (e.cluster && e.cluster.includes('/')) {
          key = 'c:' + e.cluster.split('/').pop() // 子簇名
        } else {
          key = 't:' + e.type
        }
        if (!cats[key]) cats[key] = []
        cats[key].push(e)
      })
      const catList = Object.entries(cats).map(([key, members]) => {
        const rep = members.slice().sort((a, b) => (b.importance || 0) - (a.importance || 0))[0]
        const types = {}
        members.forEach((m) => { types[m.type] = (types[m.type] || 0) + 1 })
        const mainType = Object.entries(types).sort((a, b) => b[1] - a[1])[0][0]
        const latest = members.reduce((mx, m) => Math.max(mx, latestTs[m.id] || 0), 0)
        const isOther = key.startsWith('t:')
        return {
          key,
          title: isOther ? `其他·${TYPE_META[mainType]?.label || mainType}` : (rep?.text || key).slice(0, 24),
          members,
          mainType,
          latest,
          isOther,
        }
      }).sort((a, b) => b.latest - a.latest)

      const weekAgo = Date.now() / 1000 - 7 * 86400
      const weekEvents = events.filter((e) => e.ts >= weekAgo).length

      const filteredCats = catList.filter((c) => {
        if (!q) return true
        const qq = q.toLowerCase()
        return c.title.toLowerCase().includes(qq) ||
          c.members.some((m) => (m.text || '').toLowerCase().includes(qq) || m.id.toLowerCase().includes(qq))
      })

      const toolbar = h('div', {
        style: { marginBottom: 12, display: 'flex', gap: 8, alignItems: 'center', flexWrap: 'wrap' },
      },
      h('input', { placeholder: '搜索类别 / 记忆内容', value: q, onChange: (e) => setQ(e.target.value), style: { padding: '4px 8px', flex: 1, minWidth: 140 } }),
      h('button', { onClick: () => { setView(view === 'cats' ? 'feed' : 'cats'); setCat(null) }, style: { padding: '4px 10px' } },
        view === 'cats' ? '看事件流' : '看类别'),
      h('button', { onClick: () => { setView(view === 'lanes' ? 'cats' : 'lanes'); setCat(null) }, style: { padding: '4px 10px' } },
        view === 'lanes' ? '看类别' : '按记忆查看'),
      h('button', { onClick: () => { setView(view === 'all' ? 'cats' : 'all'); setCat(null) }, style: { padding: '4px 10px' } },
        view === 'all' ? '看类别' : '记忆清单'),
      h('button', { onClick: () => window.open((apiBase || API_BASES[0]) + '/api/export?format=md', '_blank'), style: { padding: '4px 10px' } }, '导出MD'),
      h('button', { onClick: () => window.open((apiBase || API_BASES[0]) + '/api/export?format=jsonl', '_blank'), style: { padding: '4px 10px' } }, '导出JSON'),
      h('button', { onClick: load, style: { padding: '4px 10px' } }, '刷新'))

      // ---- Level 3：单记忆轨迹（含修正/删除/置顶——可审计干预） ----
      if (focus) {
        const evs = events.filter((e) => e.id === focus).sort((a, b) => a.ts - b.ts)
        const entry = byId[focus]
        // 已删除/已合并的记忆：只有轨迹、没有正文 → 明确提示，避免"点进去是空的"困惑
        if (!entry) {
          return h('div', { style: { padding: 16 } },
            h('div', { style: { marginBottom: 10, display: 'flex', alignItems: 'center', gap: 8 } },
              h('button', { onClick: () => setFocus(null) }, '← 返回'),
              h('b', null, focus),
              h('span', {
                style: { background: '#7f8c8d', color: '#fff', borderRadius: 4, padding: '0 6px', fontSize: 11, lineHeight: '18px' },
              }, '已删除')),
            h('div', {
              style: {
                background: 'var(--dsw-alias-bg-secondary)', borderRadius: 8, padding: 12,
                fontSize: 13, marginBottom: 12, color: 'var(--dsw-alias-text-secondary)',
              },
            }, '这条记忆已被删除（正文不在了），但保留了变更轨迹与最近版本——可一键恢复。'),
            versions.length > 0 ? h('div', { style: { marginBottom: 12 } },
              h('div', { style: { fontSize: 13, fontWeight: 600, marginBottom: 6 } }, '最近版本（可恢复）'),
              versions.map((v) => h('div', {
                key: v.ts,
                style: { display: 'flex', gap: 8, alignItems: 'center', padding: '6px 0', borderBottom: '1px solid var(--dsw-alias-divider)' },
              },
              h('span', { style: { fontSize: 11, color: 'var(--dsw-alias-text-tertiary)', flexShrink: 0 } }, String(v.ts).slice(0, 10)),
              h('span', { style: { flex: 1, fontSize: 12, color: 'var(--dsw-alias-text-secondary)', wordBreak: 'break-all' } }, (v.preview || '').slice(0, 60)),
              h('button', {
                onClick: async () => {
                  if (!ask('restore:' + v.ts)) { setNotice('再点一次「恢复」确认'); return }
                  setBusy(true); setNotice('')
                  try { await apiPost('/api/restore', { id: focus, ts: v.ts }); setNotice('已恢复'); load() }
                  catch (e) { setNotice('恢复失败: ' + e.message) }
                  setBusy(false)
                },
                style: { padding: '2px 10px', fontSize: 12, flexShrink: 0 },
              }, '恢复')))) : null,
            h('div', { style: { fontSize: 13, fontWeight: 600, marginBottom: 6 } }, '变更轨迹（全程可审计）'),
            evs.length === 0 ? h('div', { style: { color: 'var(--dsw-alias-text-tertiary)' } }, '暂无轨迹') :
              h('div', {},
                evs.map((ev) => h('div', {
                  key: ev.ts + ev.type + Math.random().toString(36).slice(2, 5),
                  style: { display: 'flex', gap: 8, alignItems: 'flex-start', padding: '6px 0', borderBottom: '1px solid var(--dsw-alias-divider)' },
                },
                h('span', null, TYPE_ICON[ev.type] || '•'),
                h('div', { style: { flex: 1, fontSize: 13 } }, humanize(ev, entry)),
                h('span', { style: { fontSize: 11, color: 'var(--dsw-alias-text-tertiary)', flexShrink: 0 } }, relTime(ev.ts))))))
        }
        const doCorrect = async () => {
          if (editText == null || editText.trim() === '') return
          setBusy(true); setNotice('')
          try { await apiPost('/api/correct', { id: focus, text: editText }); setNotice('已保存修正'); load() }
          catch (e) { setNotice('保存失败: ' + e.message) }
          setBusy(false)
        }
        const doDelete = async () => {
          if (!ask('delete')) { setNotice('再点一次按钮确认删除（可从「最近版本」恢复）'); return }
          setBusy(true); setNotice('')
          try { await apiPost('/api/delete', { id: focus }); setFocus(null); load() }
          catch (e) { setNotice('删除失败: ' + e.message); setBusy(false) }
        }
        const doPin = async (imp) => {
          setBusy(true); setNotice('')
          try { await apiPost('/api/pin', { id: focus, importance: imp }); setNotice('重要性已调整为 ' + Math.round(imp * 100) + '%'); load() }
          catch (e) { setNotice('调整失败: ' + e.message) }
          setBusy(false)
        }
        return h('div', { style: { padding: 16 } },
          h('div', { style: { marginBottom: 10, display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' } },
            h('button', { onClick: () => setFocus(null) }, '← 返回'),
            h('b', null, focus),
            entry ? h(TypeBadge, { type: entry.type, domain: entry.domain }) : null,
            h('span', { style: { fontSize: 12, color: 'var(--dsw-alias-text-tertiary)' } },
              entry ? `重要性 ${Math.round((entry.importance || 0) * 100)}% · 读取 ${entry.reads} 次 · L${entry.level}` : '')),
          h('div', { style: { fontSize: 12, color: 'var(--dsw-alias-text-tertiary)', marginBottom: 4 } }, '正文（可直接修正）'),
          editText == null
            ? h('div', { style: { padding: 10, color: 'var(--dsw-alias-text-tertiary)', fontSize: 13 } }, '加载正文…')
            : h('textarea', {
              value: editText,
              onChange: (e) => setEditText(e.target.value),
              rows: 5,
              style: {
                width: '100%', boxSizing: 'border-box', fontSize: 13, padding: 8,
                background: 'var(--dsw-alias-bg-secondary)', borderRadius: 8,
                border: '1px solid var(--dsw-alias-divider)', color: 'inherit', fontFamily: 'inherit',
              },
            }),
          h('div', { style: { display: 'flex', gap: 8, margin: '10px 0', flexWrap: 'wrap' } },
            h('button', { onClick: doCorrect, disabled: busy || editText == null, style: { padding: '4px 12px' } }, '💾 保存修正'),
            h('button', { onClick: () => doPin(0.95), disabled: busy, style: { padding: '4px 10px' } }, '⭐ 提高重要性'),
            h('button', { onClick: () => doPin(0.25), disabled: busy, style: { padding: '4px 10px' } }, '降低重要性'),
            h('button', { onClick: doDelete, disabled: busy, style: { padding: '4px 10px', color: '#c0392b', fontWeight: pendingAsk === 'delete' ? 700 : 400 } }, pendingAsk === 'delete' ? '✓ 确认删除？（再点一次）' : '🗑 删除记忆')),
          notice ? h('div', { style: { fontSize: 12, marginBottom: 8, color: 'var(--dsw-alias-text-secondary)' } }, notice) : null,
          h('div', { style: { fontSize: 13, fontWeight: 600, marginBottom: 6 } }, '最近变更（可恢复）'),
          versions.length === 0
            ? h('div', { style: { color: 'var(--dsw-alias-text-tertiary)', fontSize: 12, marginBottom: 10 } }, '暂无历史版本（修改或覆盖后自动留存最近 3 份）')
            : h('div', { style: { marginBottom: 12 } },
              versions.map((v) => h('div', {
                key: v.ts,
                style: { display: 'flex', gap: 8, alignItems: 'center', padding: '6px 0', borderBottom: '1px solid var(--dsw-alias-divider)' },
              },
              h('span', { style: { fontSize: 11, color: 'var(--dsw-alias-text-tertiary)', flexShrink: 0 } }, String(v.ts).slice(0, 10)),
              h('span', { style: { flex: 1, fontSize: 12, color: 'var(--dsw-alias-text-secondary)', wordBreak: 'break-all' } }, (v.preview || '').slice(0, 60)),
              h('button', {
                onClick: async () => {
                  if (!ask('restore:' + v.ts)) { setNotice('再点一次「恢复」确认'); return }
                  setBusy(true); setNotice('')
                  try { await apiPost('/api/restore', { id: focus, ts: v.ts }); setNotice('已恢复到该版本'); load() }
                  catch (e) { setNotice('恢复失败: ' + e.message) }
                  setBusy(false)
                },
                style: { padding: '2px 10px', fontSize: 12, flexShrink: 0 },
              }, '恢复')))),
          h('div', { style: { fontSize: 13, fontWeight: 600, marginBottom: 6 } }, '变更轨迹（全程可审计）'),
          evs.length === 0 ? h('div', { style: { color: 'var(--dsw-alias-text-tertiary)' } }, '暂无轨迹') :
            h('div', {},
              evs.map((ev) => h('div', {
                key: ev.ts + ev.type + Math.random().toString(36).slice(2, 5),
                style: {
                  display: 'flex', gap: 8, alignItems: 'flex-start', padding: '6px 0',
                  borderBottom: '1px solid var(--dsw-alias-divider)',
                },
              },
              h('span', null, TYPE_ICON[ev.type] || '•'),
              h('div', { style: { flex: 1, fontSize: 13 } }, humanize(ev, entry)),
              h('span', { style: { fontSize: 11, color: 'var(--dsw-alias-text-tertiary)', flexShrink: 0 } }, relTime(ev.ts))))))
      }

      // ---- Level 2：类别内成员 ----
      if (cat) {
        const c = catList.find((x) => x.key === cat)
        if (!c) { setCat(null); return null }
        return h('div', { style: { padding: 16 } },
          h('div', { style: { marginBottom: 10, display: 'flex', alignItems: 'center', gap: 8 } },
            h('button', { onClick: () => setCat(null) }, '← 返回类别'),
            h('b', null, c.title),
            h(Badge, { text: c.members.length + ' 条', border: true })),
          c.members.slice().sort((a, b) => (latestTs[b.id] || 0) - (latestTs[a.id] || 0))
            .map((m) => h('div', {
              key: m.id,
              onClick: () => setFocus(m.id),
              style: {
                padding: '10px 8px', borderBottom: '1px solid var(--dsw-alias-divider)',
                cursor: 'pointer',
              },
            },
            h('div', { style: { display: 'flex', gap: 8, alignItems: 'center', marginBottom: 4 } },
              h('span', { style: { fontSize: 12, fontWeight: 600 } }, m.id),
              h(TypeBadge, { type: m.type, domain: m.domain }),
              h('span', { style: { fontSize: 11, color: 'var(--dsw-alias-text-tertiary)', marginLeft: 'auto', flexShrink: 0 } },
                latestTs[m.id] ? relTime(latestTs[m.id]) : '')),
            h('div', { style: { fontSize: 13, color: 'var(--dsw-alias-text-secondary)', wordBreak: 'break-all' } },
              m.text || '(无正文)'))))
      }

      // ---- Level 1（默认）：类别列表 ----
      if (view === 'cats') {
        return h('div', { style: { padding: 16 } },
          h('div', { style: { display: 'flex', gap: 10, marginBottom: 12 } },
            h(StatCard, { label: '记忆总数', value: entries.length }),
            h(StatCard, { label: '类别数', value: catList.length }),
            h(StatCard, { label: '近 7 天事件', value: weekEvents }),
            h(StatCard, { label: '事件总数', value: events.length })),
          toolbar,
          filteredCats.length === 0
            ? h('div', { style: { color: 'var(--dsw-alias-text-tertiary)' } }, '没有匹配的类别')
            : h('div', {},
              filteredCats.map((c) => h('div', {
                key: c.key,
                onClick: () => setCat(c.key),
                style: {
                  display: 'flex', gap: 10, alignItems: 'center', padding: '10px 8px',
                  borderBottom: '1px solid var(--dsw-alias-divider)', cursor: 'pointer',
                },
              },
              h('span', { style: { fontSize: 18 } }, c.isOther ? '🗂️' : '📁'),
              h('div', { style: { flex: 1, minWidth: 0 } },
                h('div', { style: { fontSize: 13, fontWeight: 600, overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' } },
                  c.title),
                h('div', { style: { display: 'flex', gap: 6, marginTop: 4 } },
                  h(Badge, { text: c.members.length + ' 条记忆', border: true }),
                  h(TypeBadge, { type: c.mainType, domain: c.members[0]?.domain }))),
              h('span', { style: { fontSize: 11, color: 'var(--dsw-alias-text-tertiary)', flexShrink: 0 } },
                c.latest ? relTime(c.latest) : '')))))
      }

      // ---- 记忆清单：AI 到底记住了什么（可搜索、可点入修正/删除） ----
      if (view === 'all') {
        const qq = q.toLowerCase()
        const list = entries.filter((e) =>
          !q || (e.text || '').toLowerCase().includes(qq) || e.id.toLowerCase().includes(qq))
        return h('div', { style: { padding: 16 } },
          toolbar,
          h('div', { style: { fontSize: 12, color: 'var(--dsw-alias-text-tertiary)', marginBottom: 8 } },
            `共 ${list.length} 条记忆（点击进入修正/删除）`),
          list.slice(0, 150).map((m) => h('div', {
            key: m.id,
            onClick: () => setFocus(m.id),
            style: { padding: '8px 6px', borderBottom: '1px solid var(--dsw-alias-divider)', cursor: 'pointer' },
          },
          h('div', { style: { display: 'flex', gap: 8, alignItems: 'center', marginBottom: 4 } },
            h('span', { style: { fontSize: 12, fontWeight: 600 } }, m.id),
            h(TypeBadge, { type: m.type, domain: m.domain }),
            h('span', { style: { fontSize: 11, color: 'var(--dsw-alias-text-tertiary)', marginLeft: 'auto', flexShrink: 0 } },
              `重要性 ${Math.round((m.importance || 0) * 100)}% · 读取 ${m.reads || 0} 次`)),
          h('div', { style: { fontSize: 13, color: 'var(--dsw-alias-text-secondary)', wordBreak: 'break-all' } },
            m.text || '(无正文)'))))
      }

      // ---- 事件流 ----
      if (view === 'feed') {
        const filtered = events.filter((ev) => {
          if (!q) return true
          const qq = q.toLowerCase()
          const text = (byId[ev.id]?.text || '') + ev.id + ev.detail
          return text.toLowerCase().includes(qq)
        }).sort((a, b) => b.ts - a.ts)
        return h('div', { style: { padding: 16 } },
          toolbar,
          filtered.length === 0
            ? h('div', { style: { color: 'var(--dsw-alias-text-tertiary)' } }, '没有匹配的事件')
            : h('div', {},
              filtered.slice(0, 50).map((ev) => h('div', {
                key: ev.ts + ev.type + Math.random().toString(36).slice(2, 5),
                onClick: () => setFocus(ev.id),
                style: {
                  display: 'flex', gap: 10, alignItems: 'flex-start', padding: '8px 6px',
                  borderBottom: '1px solid var(--dsw-alias-divider)', cursor: 'pointer',
                },
              },
              h('span', { style: { fontSize: 16, lineHeight: 1.3 } }, TYPE_ICON[ev.type] || '•'),
              h('div', { style: { flex: 1, fontSize: 13, lineHeight: 1.5 } },
                humanize(ev, byId[ev.id]),
                h('div', { style: { marginTop: 3 } },
                  byId[ev.id]
                    ? h(TypeBadge, { type: byId[ev.id].type, domain: byId[ev.id].domain })
                    : h(Badge, { text: '已删除（仅轨迹）', border: true }))),
              h('span', { style: { fontSize: 11, color: 'var(--dsw-alias-text-tertiary)', flexShrink: 0, marginTop: 2 } },
                relTime(ev.ts))))))
      }

      // ---- 泳道（最近有事件的 20 条） ----
      {
        const laneIds = Object.keys(latestTs).sort((a, b) => latestTs[b] - latestTs[a]).slice(0, 20)
        const tsAll = events.map((e) => e.ts)
        const tsMin = Math.min(...tsAll, Date.now() / 1000 - 1)
        const tsMax = Math.max(...tsAll, Date.now() / 1000)
        const colorOf = (t) => (TYPE_META[t] ? TYPE_META[t].color : '#555')
        return h('div', { style: { padding: 16 } },
          toolbar,
          h('div', { style: { fontSize: 12, color: 'var(--dsw-alias-text-tertiary)', marginBottom: 8 } },
            `最近有事件的 ${laneIds.length} 条记忆`),
          laneIds.map((id) => {
            const evs = events.filter((ev) => ev.id === id).sort((a, b) => a.ts - b.ts)
            const entry = byId[id]
            return h('div', {
              key: id,
              onClick: () => setFocus(id),
              style: { display: 'flex', alignItems: 'center', gap: 8, padding: '2px 0', cursor: 'pointer' },
            },
            h('span', {
              style: {
                width: 8, height: 8, borderRadius: '50%', flexShrink: 0,
                background: colorOf(entry?.type),
              },
            }),
            h('div', {
              title: id + (entry ? ` · ${TYPE_META[entry.type]?.label} · ${DOMAIN_LABEL[entry.domain] || entry.domain}` : ''),
              style: { width: 120, fontSize: 12, overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', flexShrink: 0 },
            }, id),
            h('div', { style: { flex: 1, position: 'relative', height: 12, background: 'var(--dsw-alias-bg-secondary)', borderRadius: 6 } },
              evs.map((ev) => h('span', {
                key: ev.ts + ev.type,
                title: `${TYPE_WORD[ev.type]} · ${ev.detail}`,
                style: {
                  position: 'absolute', left: ((ev.ts - tsMin) / Math.max(1, tsMax - tsMin)) * 100 + '%',
                  top: '50%', width: 8, height: 8, marginTop: -4, marginLeft: -4,
                  borderRadius: '50%', background: colorOf(ev.type === 'created' ? (entry?.type || 'fact') : ev.type) || '#555', cursor: 'pointer',
                },
              }))))
          }))
      }
    }

    // ---- 对话区「记忆读取」指示器（composer dock，与 token 用量同一排） ----
    // 悬停 300ms 显示本轮摘要；左键展开上弹面板（类别 / 相关 id / mem_read 读取 / 注入原文）
    function MemoryReadPill(props) {
      const wantTurn = props && typeof props.turn === 'number' ? props.turn : null
      const [turn, setTurn] = React.useState(null)
      const [open, setOpen] = React.useState(false)
      const [hoverShow, setHoverShow] = React.useState(false)
      const [place, setPlace] = React.useState('up')
      const hoverTimer = React.useRef(null)
      const [catalog, setCatalog] = React.useState(null)
      const [expanded, setExpanded] = React.useState(null)
      const anchorRef = React.useRef(null)
      React.useEffect(() => {
        let alive = true
        const tick = () => {
          apiGet('/api/turns' + (wantTurn !== null ? '?turn=' + wantTurn : '')).then((r) => {
            if (!alive) return
            const list = r && Array.isArray(r.turns) ? r.turns : []
            let picked = null
            if (wantTurn !== null) picked = list.find((x) => Number(x.turn) === wantTurn) || null
            if (!picked) picked = list[0] || null
            setTurn(picked)
          }).catch(() => { })
        }
        tick()
        const timer = setInterval(tick, 5000)
        // 打开详情时拉取目录（大类 + 成员）
        if (open) { apiGet('/api/catalog').then((r) => { if (alive) setCatalog(r) }).catch(() => { }) }
        return () => { alive = false; clearInterval(timer) }
      }, [])
      React.useEffect(() => {
        if (!open) return
        let alive = true
        apiGet('/api/catalog').then((r) => { if (alive) setCatalog(r) }).catch(() => { })
        return () => { alive = false }
      }, [open])
      if (!turn) return null
      const cats = turn.categories || []
      const ids = turn.ids || []
      const reads = turn.reads || []
      const label = '🧠 ' + (ids.length ? ids.length + ' 相关' : (cats.length ? '目录 ' + cats.length + ' 类' : '0 条')) + ' · ≈' + turn.tokens + ' tok' + (turn.hidden && turn.hidden.related > 0 ? ' · 隐藏' + turn.hidden.related : '')
      const timeStr = new Date((turn.at || 0) * 1000).toLocaleTimeString()
      const modeText = turn.mode === 'full' ? '全文注入' : '索引注入'
      const decidePlace = () => {
        const el = anchorRef.current
        if (!el) return
        const r = el.getBoundingClientRect()
        setPlace(r.bottom + 300 > window.innerHeight ? 'up' : 'down')
      }
      const onEnter = () => {
        decidePlace()
        if (hoverTimer.current) clearTimeout(hoverTimer.current)
        hoverTimer.current = setTimeout(() => setHoverShow(true), 300)
      }
      const onLeave = () => {
        if (hoverTimer.current) clearTimeout(hoverTimer.current)
        setHoverShow(false)
      }
      const dark = !!(window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches)
      const solidBg = dark ? '#1e2128' : '#ffffff'
      const solidFg = dark ? '#e6e8ec' : '#1f2328'
      const row = (k, v) => h('div', { style: { display: 'flex', gap: 8, padding: '3px 0', fontSize: 12 } },
        h('span', { style: { width: 88, flexShrink: 0, color: 'var(--dsw-alias-text-secondary)' } }, k),
        h('span', { style: { flex: 1, wordBreak: 'break-all' } }, v))
      const listRow = (k, items) => h('div', { style: { display: 'flex', gap: 8, padding: '3px 0', fontSize: 12 } },
        h('span', { style: { width: 88, flexShrink: 0, color: 'var(--dsw-alias-text-secondary)' } }, k),
        h('div', { style: { flex: 1, display: 'flex', flexDirection: 'column', gap: 2 } },
          items.map((it, idx) => h('div', { key: idx, style: { display: 'flex', gap: 4 } },
            h('span', { style: { opacity: .6 } }, '-'),
            h('span', { style: { wordBreak: 'break-all' } }, it)))))
      const tooltip = h('div', {
        style: {
          position: 'absolute', left: 0, zIndex: 120, width: 380, ...(place === 'up' ? { bottom: 'calc(100% + 6px)' } : { top: 'calc(100% + 6px)' }), maxWidth: '72vw',
          background: solidBg, color: solidFg,
          border: '1px solid var(--dsw-alias-divider)', borderRadius: 10, padding: 10,
          boxShadow: '0 8px 28px rgba(0,0,0,.28)', fontSize: 12, lineHeight: 1.55, pointerEvents: 'none',
        },
      },
      h('div', { style: { fontWeight: 600, marginBottom: 4 } }, '🧠 本轮从记忆读取（' + timeStr + ' · ' + modeText + ' · ≈' + turn.tokens + ' tokens）'),
cats.length ? h('div', { style: { color: solidFg } },
        h('div', { style: { fontWeight: 600 } }, '类别：'),
        cats.map((c) => h('div', { key: 'c' + c.key, style: { paddingLeft: 8 } }, '- ' + c.title + '（' + c.n + ' 条）'))) : null,
      ids.length ? h('div', { style: { color: solidFg, marginTop: 2 } },
        h('div', { style: { fontWeight: 600 } }, '相关记忆：'),
        (turn.related && turn.related.length ? turn.related : ids.map((id) => ({ id }))).map((r) => h('div', { key: 'i' + r.id, style: { paddingLeft: 8 } }, '- ' + r.id + (r.head ? '：' + r.head.slice(0, 80) : '')))) : null,
      reads.length ? h('div', { style: { color: solidFg, marginTop: 2 } },
        h('div', { style: { fontWeight: 600 } }, 'mem_read 读取：'),
        reads.map((r) => h('div', { key: 'r' + r.id, style: { paddingLeft: 8 } }, '- ' + r.id + (r.domain ? '（' + r.domain + '）' : '')))) : null,
      h('pre', {
        style: {
          margin: '6px 0 0', padding: 6, maxHeight: 110, overflow: 'hidden',
          background: 'var(--dsw-alias-bg-secondary)', borderRadius: 6, fontSize: 11, whiteSpace: 'pre-wrap',
        },
      }, (turn.text || '').slice(0, 300) + ((turn.text || '').length > 300 ? '…' : '')),
      h('div', { style: { marginTop: 4, fontSize: 11, color: 'var(--dsw-alias-text-tertiary)' } }, '左键展开完整详情'))

      const catSource = (catalog && Array.isArray(catalog.categories) && catalog.categories.length) ? catalog.categories : cats.map((c) => ({ key: c.key, title: c.title, n: c.n, domain: c.domain, members: [] }))
      const catNodes = catSource.slice(0, 12).map((c) => {
        const isOpen = expanded === c.key
        const members = (c.members || []).map((m) => h('div', { key: m.id, style: { display: 'flex', gap: 6, padding: '1px 0' } },
          h('span', { style: { color: 'var(--dsw-alias-text-tertiary)', flexShrink: 0 } }, m.id),
          h('span', { style: { flex: 1, wordBreak: 'break-all' } }, m.text)))
        const memberWrap = members.length ? members : [h('div', { key: 'none', style: { opacity: .6 } }, '（该大类暂无成员明细）')]
        return h('div', { key: c.key },
          h('div', { onClick: () => setExpanded(isOpen ? null : c.key), style: { cursor: 'pointer', display: 'flex', gap: 4, padding: '1px 0' } },
            h('span', { style: { width: 12, flexShrink: 0, opacity: .7 } }, isOpen ? '▾' : '▸'),
            h('span', { style: { flex: 1 } }, c.title + '（' + c.n + ' 条' + (c.domain ? '，' + c.domain : '') + '）')),
          isOpen ? h('div', { style: { paddingLeft: 14, marginLeft: 6, borderLeft: '2px solid var(--dsw-alias-divider)', marginTop: 2, marginBottom: 4 } }, memberWrap) : null)
      })
      const panel = h('div', {
        style: {
          position: 'absolute', left: 0, zIndex: 130, ...(place === 'up' ? { bottom: 'calc(100% + 6px)' } : { top: 'calc(100% + 6px)' }),
          width: 560, maxWidth: 'calc(100vw - 120px)', maxHeight: '40vh', overflow: 'auto',
          background: solidBg, color: solidFg,
          border: '1px solid var(--dsw-alias-divider)', borderRadius: 12, padding: 14,
          boxShadow: '0 12px 36px rgba(0,0,0,.3)', fontSize: 13,
        },
      },
      h('div', { style: { display: 'flex', alignItems: 'center', gap: 8, marginBottom: 8 } },
        h('b', null, '🧠 本轮记忆读取详情'),
        h('span', { style: { flex: 1 } }),
        h('button', { onClick: () => setOpen(false), style: { padding: '2px 10px', fontSize: 12 } }, '关闭')),
      row('时间', timeStr + ' · ' + modeText),
      row('注入规模', (turn.chars || 0) + ' 字符 · ≈' + turn.tokens + ' tokens'),
      h('div', { style: { display: 'flex', gap: 8, padding: '3px 0', fontSize: 12 } }, h('span', { style: { width: 88, flexShrink: 0, color: 'var(--dsw-alias-text-secondary)' } }, '注入类别'), h('div', { style: { flex: 1 } }, catNodes)),
      listRow('相关记忆', (turn.related && turn.related.length ? turn.related : ids.map((id) => ({ id }))).map((r) => r.id + (r.head ? '　' + r.head : ''))),
      listRow('mem_read 读取', reads.length ? reads.map((r) => r.id + (r.domain ? '（' + r.domain + '）' : '')) : ['（本轮未调用 mem_read）']),
      h('div', { style: { fontWeight: 600, margin: '10px 0 6px', paddingTop: 8, borderTop: '1px solid var(--dsw-alias-divider)' } }, '实际注入给模型的原文'),
      h('pre', {
        style: {
          margin: 0, padding: 10, whiteSpace: 'pre-wrap', wordBreak: 'break-word',
          background: 'var(--dsw-alias-bg-secondary)', borderRadius: 8, fontSize: 12, lineHeight: 1.65,
        },
      }, turn.text || '（本轮未注入记忆）'))

      return h('span', {
        ref: anchorRef,
        style: { position: 'relative', display: 'inline-flex', alignItems: 'center', marginRight: 8 },
        onMouseEnter: onEnter, onMouseLeave: onLeave,
      },
      h('button', {
        type: 'button',
        onClick: () => { decidePlace(); setOpen(!open) },
        'aria-expanded': open,
        title: '本轮从记忆读取了什么（悬停预览，左键展开）',
        style: {
          display: 'inline-flex', alignItems: 'center', gap: 4, padding: '2px 8px', fontSize: 11, lineHeight: '18px',
          borderRadius: 999, border: '1px solid var(--dsw-alias-divider)', background: 'transparent',
          color: 'var(--dsw-alias-text-secondary)', cursor: 'pointer', whiteSpace: 'nowrap',
        },
      }, label),
      hoverShow && !open ? tooltip : null,
      open ? panel : null)
    }

    return {
      inject: ['slots'],
      apply(ctx) {
        ctx.slots.inject('conversation.view', () => ctx.slots.register({
          name: 'conversation.view',
          id: 'shiguan-history',
          order: 35,
          label: () => '记忆轨迹',
        }, (props) => h(TrajectoryView, props)))
        // 对话区 composer dock：与 token 用量同一个插槽 → 「本轮记忆读取」指示器
        try {
          ctx.slots.inject('conversation.chat.turnTail', () => ctx.slots.register({
            name: 'conversation.chat.turnTail',
            id: 'shiguan-memory-read',
            order: 60,
          }, (props) => h(MemoryReadPill, props)))
        } catch (e) { /* 插槽不可用则静默降级 */ }
      },
    }
  },
})
