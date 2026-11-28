/**
 * 引擎客户端（daemon 长驻 + 看护重启 + 一次性回退）。
 * - 常驻 serve 进程，stdio JSONL 协议，seq 匹配响应；
 * - 子进程退出自动重启（指数退避，最多 5 次），重启前请求进入队列；
 * - 任何失败回退 spawnSync 一次性调用，插件功能永不中断。
 */
import { spawn, spawnSync } from 'node:child_process'
import { randomBytes } from 'node:crypto'

export class EngineClient {
  constructor({ exe, root, db, onState } = {}) {
    this.exe = exe
    this.root = root
    this.db = db
    this.child = null
    this.buffer = ''
    this.pending = new Map()
    this.restarts = 0
    this.closed = false
    this.onState = onState || (() => {})
  }

  start() {
    if (this.closed || this.child) return
    try {
      const child = spawn(this.exe, ['serve', this.root, this.db], {
        stdio: ['pipe', 'pipe', 'pipe'],
        windowsHide: true,
      })
      this.child = child
      child.stdout.setEncoding('utf8')
      child.stdout.on('data', (chunk) => this._feed(chunk))
      child.stderr.setEncoding('utf8')
      child.stderr.on('data', (d) => {
        if (process.env.SHIGUAN_DEBUG) console.error('[shiguan]', d)
      })
      child.on('error', (e) => {
        this.child = null
        this._failAll(String(e))
      })
      child.on('exit', (code) => {
        this.child = null
        this._failAll('engine exited code=' + code)
        if (!this.closed && this.restarts < 5) {
          const delay = Math.min(1000 * Math.pow(2, this.restarts), 8000)
          this.restarts++
          this.onState('engine exited(' + code + '), restarting in ' + delay + 'ms')
          setTimeout(() => { if (!this.closed) this.start() }, delay)
        } else if (!this.closed) {
          this.onState('engine down after retries, fallback to one-shot')
        }
      })
      this.onState('engine spawned pid=' + child.pid)
    } catch (e) {
      this.child = null
      this.onState('spawn failed: ' + e)
    }
  }

  _feed(chunk) {
    this.buffer += chunk
    let idx
    while ((idx = this.buffer.indexOf('\n')) >= 0) {
      const line = this.buffer.slice(0, idx).trim()
      this.buffer = this.buffer.slice(idx + 1)
      if (!line) continue
      let msg
      try { msg = JSON.parse(line) } catch { continue }
      const seq = msg && msg.seq
      if (seq != null && this.pending.has(seq)) {
        const p = this.pending.get(seq)
        this.pending.delete(seq)
        clearTimeout(p.timer)
        this.restarts = 0 // 有成功响应 → 重置重启退避（修复退避永不生效）
        p.resolve(msg)
      }
    }
  }

  _failAll(reason) {
    for (const [, p] of this.pending) {
      clearTimeout(p.timer)
      p.reject(new Error(reason))
    }
    this.pending.clear()
  }

  request(payload, timeoutMs = 20000) {
    if (this.closed) return this._oneshot(payload, timeoutMs)
    if (!this.child) this.start()
    if (!this.child) return this._oneshot(payload, timeoutMs)
    const seq = 'r' + randomBytes(6).toString('hex')
    const promise = new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(seq)
        reject(new Error('engine request timeout'))
      }, timeoutMs)
      this.pending.set(seq, { resolve, reject, timer })
    })
    try {
      this.child.stdin.write(JSON.stringify({ ...payload, seq }) + '\n')
    } catch {
      return this._oneshot(payload, timeoutMs)
    }
    return promise.catch(() => this._oneshot(payload, timeoutMs))
  }

  _oneshot(payload, timeoutMs) {
    try {
      const res = spawnSync(this.exe, ['serve', this.root, this.db], {
        input: JSON.stringify(payload) + '\n',
        encoding: 'utf8',
        timeout: timeoutMs,
        windowsHide: true,
      })
      if (res.error) return { error: String(res.error) }
      const line = (res.stdout || '').trim().split('\n').pop()
      try { return JSON.parse(line) } catch { return { error: 'bad json' } }
    } catch (e) {
      return { error: String(e) }
    }
  }

  dispose() {
    this.closed = true
    this._failAll('disposed')
    if (this.child) {
      try { this.child.kill() } catch {}
    }
    this.child = null
  }
}
