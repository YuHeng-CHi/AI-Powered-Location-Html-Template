#!/usr/bin/env node
// ============================================================
// cdp-admin.mjs · 后台管理控制台截图与自检（零第三方依赖）
// 用法：node cdp-admin.mjs --cdp-port 9333 --base http://127.0.0.1:8081 \
//        --username admin --password Admin@2026 --out-dir screenshots/admin
// 依次切换后台各个视图，截图并采集：JS 异常、控制台错误、横向溢出、关键元素存在性
// ============================================================
import fs from 'node:fs';
import path from 'node:path';

function parseArgs(argv) {
  const out = {};
  for (let i = 0; i < argv.length; i++) {
    const key = argv[i];
    if (typeof key !== 'string' || key.indexOf('--') !== 0) continue;
    const name = key.slice(2);
    const next = argv[i + 1];
    if (next !== undefined && next.indexOf('--') !== 0) { out[name] = next; i++; }
    else { out[name] = true; }
  }
  return out;
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function fetchJson(url, options) {
  const resp = await fetch(url, options);
  if (!resp.ok) throw new Error('HTTP ' + resp.status + ' ' + url);
  return resp.json();
}

async function waitFor(fn, timeoutMs, intervalMs, label) {
  const started = Date.now();
  for (;;) {
    const value = await fn();
    if (value) return value;
    if (Date.now() - started > timeoutMs) throw new Error('超时：' + label);
    await sleep(intervalMs);
  }
}

class Cdp {
  constructor(ws) {
    this.ws = ws;
    this.nextId = 1;
    this.pending = new Map();
    this.listeners = new Map();
    const self = this;
    ws.addEventListener('message', (event) => {
      let msg;
      try { msg = JSON.parse(event.data); } catch (e) { return; }
      if (msg.id && self.pending.has(msg.id)) {
        const entry = self.pending.get(msg.id);
        self.pending.delete(msg.id);
        if (msg.error) entry.reject(new Error(msg.error.message || 'CDP error'));
        else entry.resolve(msg.result);
        return;
      }
      if (msg.method) {
        const handlers = self.listeners.get(msg.method) || [];
        for (const handler of handlers) {
          try { handler(msg.params || {}); } catch (e) { /* 忽略监听异常 */ }
        }
      }
    });
  }

  static connect(wsUrl) {
    return new Promise((resolve, reject) => {
      const ws = new WebSocket(wsUrl);
      ws.addEventListener('open', () => resolve(new Cdp(ws)));
      ws.addEventListener('error', () => reject(new Error('无法连接调试端口：' + wsUrl)));
    });
  }

  on(method, handler) {
    if (!this.listeners.has(method)) this.listeners.set(method, []);
    this.listeners.get(method).push(handler);
  }

  send(method, params) {
    const self = this;
    return new Promise((resolve, reject) => {
      const id = self.nextId++;
      self.pending.set(id, { resolve, reject });
      self.ws.send(JSON.stringify({ id, method, params: params || {} }));
    });
  }

  close() { try { this.ws.close(); } catch (e) { /* 忽略 */ } }
}

const args = parseArgs(process.argv.slice(2));
const cdpPort = Number(args['cdp-port'] || 9333);
const base = String(args.base || 'http://127.0.0.1:8081').replace(/\/$/, '');
const username = String(args.username || 'admin');
const password = String(args.password || 'Admin@2026');
const outDir = path.resolve(String(args['out-dir'] || 'screenshots/admin'));
const reportPath = args.report ? path.resolve(String(args.report)) : '';
const width = Number(args.width || 1440);
const height = Number(args.height || 900);

const VIEWS = [
  ['overview', '总览'],
  ['students', '学生名单'],
  ['sessions', '考勤场次'],
  ['attendance', '考勤录入'],
  ['users', '后台用户'],
  ['io', '导入导出'],
  ['database', '数据库'],
  ['logs', '运行日志'],
  ['audit', '操作审计'],
  ['settings', '系统设置'],
];

const INSPECT = "(function(){ var doc = document.documentElement; var inner = window.innerWidth || doc.clientWidth || 0; var visible = []; var secs = document.querySelectorAll('section[id^=view-]'); for (var i=0;i<secs.length;i++){ if (!secs[i].classList.contains('hidden')) visible.push(secs[i].id); } var alertEl = document.getElementById('globalAlert'); var alertShown = alertEl ? (getComputedStyle(alertEl).display !== 'none') : false; return { title: document.title, overflowX: doc.scrollWidth - inner, scrollWidth: doc.scrollWidth, innerWidth: inner, pageHeight: doc.scrollHeight, visibleViews: visible, alertShown: alertShown, alertText: alertEl ? alertEl.textContent.replace(/\s+/g,' ').trim() : '', toastText: (document.getElementById('toast')||{}).textContent || '', rows: { students: document.querySelectorAll('#studentRows tr').length, sessions: document.querySelectorAll('#sessionRows tr').length, users: document.querySelectorAll('#userRows tr').length, audit: document.querySelectorAll('#auditRows tr').length, db: document.querySelectorAll('#dbRows tr').length, att: document.querySelectorAll('#attGrid .att-item').length, logs: document.querySelectorAll('#logView .log-line').length }, stats: document.querySelectorAll('#ovStats .stat').length, navCount: document.querySelectorAll('#nav button').length }; })()";

async function main() {
  fs.mkdirSync(outDir, { recursive: true });

  const target = await waitFor(async () => {
    try {
      const list = await fetchJson('http://127.0.0.1:' + cdpPort + '/json/list');
      const pages = (list || []).filter((item) => item.type === 'page');
      return pages.length ? pages[0] : null;
    } catch (e) { return null; }
  }, 30000, 250, 'Edge 调试端口就绪');

  const client = await Cdp.connect(target.webSocketDebuggerUrl);
  const errors = [];
  let stage = 'init';

  // 只关心页面自身的问题：扩展（chrome-extension://）报错与本项目无关
  function isExtensionNoise(text) {
    return String(text).indexOf('chrome-extension://') >= 0
      || String(text).indexOf('moz-extension://') >= 0
      || String(text).indexOf('extension') === 0;
  }

  client.on('Runtime.exceptionThrown', (params) => {
    const d = params.exceptionDetails || {};
    const text = (d.exception && (d.exception.description || d.exception.value)) || d.text || '未知异常';
    if (!isExtensionNoise(text))
      errors.push({ stage, kind: 'js-exception', text: String(text).split('\n')[0] });
  });
  client.on('Runtime.consoleAPICalled', (params) => {
    if (params.type !== 'error' && params.type !== 'assert') return;
    const parts = (params.args || []).map((a) => a.value !== undefined ? String(a.value) : (a.description || a.type || ''));
    if (!isExtensionNoise(parts.join(' ')))
      errors.push({ stage, kind: 'console-error', text: parts.join(' ') });
  });
  client.on('Log.entryAdded', (params) => {
    const entry = params.entry || {};
    if (entry.level !== 'error') return;
    const text = entry.text || (entry.url ? '加载失败: ' + entry.url : '');
    if (text && !isExtensionNoise(text)) errors.push({ stage, kind: 'log-error', text });
  });

  async function evaluate(expression) {
    const result = await client.send('Runtime.evaluate', {
      expression, returnByValue: true, awaitPromise: true, userGesture: true,
    });
    if (result.exceptionDetails) {
      const d = result.exceptionDetails;
      throw new Error('页面脚本异常: ' + String((d.exception && d.exception.description) || d.text).split('\n')[0]);
    }
    return result.result ? result.result.value : undefined;
  }

  async function navigate(url) {
    await client.send('Page.navigate', { url });
    await waitFor(async () => {
      try { return await evaluate("document.readyState === 'complete'"); } catch (e) { return false; }
    }, 20000, 150, '页面加载 ' + url);
  }

  async function capture(name) {
    const result = await client.send('Page.captureScreenshot', { format: 'png', fromSurface: true });
    const file = path.join(outDir, name);
    fs.writeFileSync(file, Buffer.from(result.data, 'base64'));
    return file;
  }

  await client.send('Page.enable');
  await client.send('Runtime.enable');
  await client.send('Log.enable');
  await client.send('Emulation.setDeviceMetricsOverride', {
    width, height, deviceScaleFactor: 1, mobile: false,
  });

  const report = { ok: true, base, startedAt: new Date().toISOString(), checks: {}, shots: {}, errors };

  // 1) 先打开登录页，在同源上下文里登录并写入 token
  stage = 'login';
  await navigate(base + '/login.html');
  await sleep(900);
  report.shots.login = await capture('login.png');

  const loginExpr = "(async function(){ var resp = await fetch('/api/auth/login', { method:'POST', headers:{'Content-Type':'application/json'}, body: " +
    JSON.stringify(JSON.stringify({ username, password, remember: true })) + " }); var data = await resp.json();" +
    " if (!resp.ok || !data.token) throw new Error('登录失败: ' + (data && data.message ? data.message : resp.status));" +
    " localStorage.setItem('ov.token', data.token); localStorage.setItem('ov.user', JSON.stringify(data.user));" +
    " return { username: data.user.username, role: data.user.role }; })()";
  report.injected = await evaluate(loginExpr);

  // 2) 进入后台并逐个视图截图
  stage = 'admin';
  await navigate(base + '/admin.html');
  await sleep(1500);

  for (const [view, label] of VIEWS) {
    stage = 'view-' + view;
    await evaluate("var b=document.querySelector('#nav button[data-view=' + JSON.stringify(" + JSON.stringify(view) + ") + ']'); if (b) b.click();");
    await sleep(view === 'logs' ? 2600 : 1100);
    const info = await evaluate(INSPECT);
    info.errors = errors.filter((e) => e.stage === stage);
    report.checks[view] = info;
    report.shots[view] = await capture('admin-' + view + '.png');
  }

  // 3) 手机宽度下的后台
  stage = 'admin-mobile';
  await client.send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 1, mobile: true });
  await navigate(base + '/admin.html');
  await sleep(1600);
  const mobileInfo = await evaluate(INSPECT);
  mobileInfo.errors = errors.filter((e) => e.stage === stage);
  report.checks.mobile = mobileInfo;
  report.shots.mobile = await capture('admin-mobile.png');

  client.close();
  if (reportPath) {
    fs.mkdirSync(path.dirname(reportPath), { recursive: true });
    fs.writeFileSync(reportPath, JSON.stringify(report, null, 2), 'utf8');
  }
  console.log(JSON.stringify({ ok: true, injected: report.injected, errorCount: errors.length, shots: report.shots }, null, 2));
}

main().catch((error) => {
  console.error('CDP_ADMIN_ERROR ' + (error && error.stack ? error.stack : error));
  process.exit(1);
});
