#!/usr/bin/env node
// ============================================================
// tests/ui-regression.mjs · 前端 UI 回归（零第三方依赖）
// ------------------------------------------------------------
// API 测试测不出页面白屏/按钮失灵，本脚本用 CDP 真跑一遍：
//   1) 欢迎页：口令框、管理员表单存在
//   2) 报告页：输口令后可进入，签到榜/KPI/图表有数据
//   3) 后台页：登录后 11 个视图逐个切换，无 JS 异常、视图可见
// 任何 JS 异常、控制台 error、必需元素缺失 → 退出码 1。
// 一般由 tests/ui-regression.ps1 调用，无需手跑。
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
async function fetchJson(url) {
  const resp = await fetch(url);
  if (!resp.ok) throw new Error('HTTP ' + resp.status + ' ' + url);
  return resp.json();
}
async function waitFor(fn, timeoutMs, intervalMs, label) {
  const started = Date.now();
  for (;;) {
    const value = await fn();
    if (value) return value;
    if (Date.now() - started > timeoutMs) throw new Error('超时: ' + label);
    await sleep(intervalMs);
  }
}

class Cdp {
  constructor(ws) {
    this.ws = ws; this.nextId = 1; this.pending = new Map(); this.listeners = new Map();
    const self = this;
    ws.addEventListener('message', (event) => {
      let msg; try { msg = JSON.parse(event.data); } catch (e) { return; }
      if (msg.id && self.pending.has(msg.id)) {
        const entry = self.pending.get(msg.id); self.pending.delete(msg.id);
        if (msg.error) entry.reject(new Error(msg.error.message)); else entry.resolve(msg.result);
      } else if (msg.method) {
        const handlers = self.listeners.get(msg.method) || [];
        for (const handler of handlers) { try { handler(msg.params || {}); } catch (e) {} }
      }
    });
  }
  static connect(wsUrl) {
    return new Promise((resolve, reject) => {
      const ws = new WebSocket(wsUrl);
      ws.addEventListener('open', () => resolve(new Cdp(ws)));
      ws.addEventListener('error', () => reject(new Error('无法连接调试端口: ' + wsUrl)));
    });
  }
  on(method, handler) {
    if (!this.listeners.has(method)) this.listeners.set(method, []);
    this.listeners.get(method).push(handler);
  }
  send(method, params) {
    const self = this;
    return new Promise((resolve, reject) => {
      const id = self.nextId++; self.pending.set(id, { resolve, reject });
      self.ws.send(JSON.stringify({ id, method, params: params || {} }));
    });
  }
  close() { try { this.ws.close(); } catch (e) {} }
}

const args = parseArgs(process.argv.slice(2));
const cdpPort = Number(args['cdp-port'] || 9333);
const siteBase = String(args.base || 'http://127.0.0.1:8080').replace(/\/$/, '');
const username = String(args.username || 'admin');
const password = String(args.password || '');
const accessCode = args['access-code'] ? String(args['access-code']) : '';
const outDir = path.resolve(String(args['out-dir'] || 'tests/screenshots/ui'));
const reportPath = args.report ? path.resolve(String(args.report)) : '';

const VIEWS = [
  { view: 'overview', label: '总览' },
  { view: 'students', label: '学生名单' },
  { view: 'wps', label: 'WPS 表单' },
  { view: 'sessions', label: '考勤场次', group: 'records' },
  { view: 'attendance', label: '考勤录入', group: 'records' },
  { view: 'users', label: '后台用户', group: 'system' },
  { view: 'io', label: '导入导出', group: 'system' },
  { view: 'database', label: '数据库', group: 'system' },
  { view: 'logs', label: '运行日志', group: 'system' },
  { view: 'audit', label: '操作审计', group: 'system' },
  { view: 'settings', label: '系统设置', group: 'system' },
];

const failures = [];
function fail(scope, message) { failures.push({ scope, message }); }

async function main() {
  fs.mkdirSync(outDir, { recursive: true });
  const list = await waitFor(async () => {
    try { return await fetchJson('http://127.0.0.1:' + cdpPort + '/json/list'); } catch (e) { return null; }
  }, 30000, 250, 'Edge 调试端口就绪');
  const target = (list || []).filter(function (i) { return i.type === 'page'; })[0];
  if (!target) throw new Error('没有可用的页面目标');

  const client = await Cdp.connect(target.webSocketDebuggerUrl);
  let stage = 'init';
  const errors = [];
  const isNoise = function (t) { return String(t).indexOf('chrome-extension://') >= 0; };
  client.on('Runtime.exceptionThrown', function (p) {
    const d = p.exceptionDetails || {};
    const text = (d.exception && (d.exception.description || d.exception.value)) || d.text || '未知异常';
    if (!isNoise(text)) errors.push({ stage: stage, kind: 'js-exception', text: String(text).split('\n')[0] });
  });
  client.on('Runtime.consoleAPICalled', function (p) {
    if (p.type !== 'error' && p.type !== 'assert') return;
    const parts = (p.args || []).map(function (a) { return a.value !== undefined ? String(a.value) : (a.description || a.type || ''); });
    if (!isNoise(parts.join(' '))) errors.push({ stage: stage, kind: 'console-error', text: parts.join(' ') });
  });

  async function evaluate(expression) {
    const r = await client.send('Runtime.evaluate', { expression: expression, returnByValue: true, awaitPromise: true, userGesture: true });
    if (r.exceptionDetails) {
      const d = r.exceptionDetails;
      throw new Error('页面脚本异常: ' + String((d.exception && d.exception.description) || d.text).split('\n')[0]);
    }
    return r.result ? r.result.value : undefined;
  }
  async function navigate(url) {
    await client.send('Page.navigate', { url: url });
    await waitFor(async function () {
      try { return await evaluate("document.readyState === 'complete'"); } catch (e) { return false; }
    }, 20000, 150, '加载 ' + url);
  }
  async function shot(name) {
    try {
      const r = await client.send('Page.captureScreenshot', { format: 'png', fromSurface: true });
      fs.writeFileSync(path.join(outDir, name), Buffer.from(r.data, 'base64'));
    } catch (e) {}
  }

  await client.send('Page.enable');
  await client.send('Runtime.enable');
  await client.send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });

  const report = { base: siteBase, startedAt: new Date().toISOString(), checks: {} };

  // ---------- 1) 欢迎页 ----------
  stage = 'login-page';
  await navigate(siteBase + '/login.html');
  await sleep(700);
  const loginInfo = await evaluate("(function(){ return { hasAccessCode: !!document.getElementById('accessCode'), hasAdminForm: !!document.getElementById('loginForm'), title: document.title }; })()");
  report.checks.login = loginInfo;
  if (!loginInfo || !loginInfo.hasAccessCode) fail('login', '缺少口令输入框 #accessCode');
  if (!loginInfo || !loginInfo.hasAdminForm) fail('login', '缺少管理员登录表单 #loginForm');
  await shot('01-login.png');

  // ---------- 2) 报告页 ----------
  stage = 'report-page';
  if (accessCode) {
    await evaluate("(async function(){ await fetch('/api/auth/access',{method:'POST',headers:{'Content-Type':'application/json'},credentials:'same-origin',body:JSON.stringify({code:" + JSON.stringify(accessCode) + "})}); return true; })()");
  }
  await navigate(siteBase + '/index.html');
  await sleep(3200);
  const reportInfo = await evaluate("(function(){ var c=document.getElementById('lineChart'); var drawn=false; try{ drawn=c?c.getContext('2d').getImageData(0,0,c.width,c.height).data.some(function(v){return v!==0;}):false; }catch(e){} return { onReport: location.pathname.indexOf('index.html')>=0, rankRows: document.querySelectorAll('#rankBody tr').length, kpiCount: document.querySelectorAll('#kpis .kpi').length, hasPicker: !!document.getElementById('sessionPicker'), canvasDrawn: drawn }; })()");
  report.checks.report = reportInfo;
  if (!reportInfo || !reportInfo.onReport) fail('report', '被重定向离开报告页（可能缺少访问口令）');
  else {
    if (reportInfo.rankRows < 1) fail('report', '签到榜没有数据（rankRows=' + reportInfo.rankRows + '）');
    if (reportInfo.kpiCount < 1) fail('report', 'KPI 指标卡未渲染');
  }
  await shot('02-report.png');

  // ---------- 3) 后台页 ----------
  stage = 'admin-login';
  const login = await evaluate("(async function(){ var resp=await fetch('/api/auth/login',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({username:" + JSON.stringify(username) + ",password:" + JSON.stringify(password) + ",remember:true})}); var d=await resp.json(); if(!resp.ok) return {ok:false,status:resp.status,message:d&&d.message}; var token=d.token||(d.data&&d.data.token); var user=d.user||(d.data&&d.data.user); if(!token) return {ok:false,message:'响应里没有 token'}; localStorage.setItem('ov.token',token); localStorage.setItem('ov.user',JSON.stringify(user)); return {ok:true,username:user.username,role:user.role}; })()");
  if (!login || !login.ok) { fail('admin', '管理员登录失败: ' + JSON.stringify(login)); throw new Error('管理员登录失败，终止后台检查'); }
  report.injected = login;

  stage = 'admin';
  await navigate(siteBase + '/admin.html');
  await sleep(2600);
  const bootError = await evaluate('window.__bootError || ""');
  if (bootError) fail('admin', '启动异常: ' + String(bootError).split('\n')[0]);

  for (const item of VIEWS) {
    stage = 'admin-' + item.view;
    const clicked = await evaluate("(function(){ " + (item.group ? "var g=document.querySelector('[data-group=\"" + item.group + "\"]'); if(g) g.click();" : "") + " var b=document.querySelector('[data-view=\"" + item.view + "\"]'); if(b){b.click();return 'nav';} var s=document.querySelector('[data-subview=\"" + item.view + "\"]'); if(s){s.click();return 'subview';} return false; })()");
    await sleep(item.view === 'logs' ? 2600 : 1400);
    const info = await evaluate("(function(){ var el=document.getElementById('view-" + item.view + "'); var a=document.getElementById('globalAlert'); return { visible: el ? !el.classList.contains('hidden') : false, textLen: el ? (el.innerText||'').length : 0, alertOn: a ? a.className.indexOf('show')>=0 : false }; })()");
    const viewErrors = errors.filter(function (e) { return e.stage === stage; });
    report.checks[item.view] = { label: item.label, clicked: clicked, visible: info.visible, textLen: info.textLen, errorCount: viewErrors.length };
    if (!clicked) fail('admin-' + item.view, '找不到切换按钮');
    else if (!info.visible) fail('admin-' + item.view, '视图未显示');
    if (viewErrors.length) fail('admin-' + item.view, 'JS 异常: ' + viewErrors[0].text);
    await shot('03-admin-' + item.view + '.png');
  }


  // ---------- 5) WPS 导入页（内联脚本已抽出，验证 CSP 下仍可用） ----------
  stage = 'wps-import-page';
  await navigate(siteBase + '/wps-import.html');
  await sleep(2500);
  const importInfo = await evaluate("(function(){ return { onPage: location.pathname.indexOf('wps-import') >= 0, sessionOptions: document.querySelectorAll('#session option').length, hasTable: !!document.querySelector('#detailBody') }; })()");
  report.checks.wpsImport = importInfo;
  if (!importInfo || !importInfo.onPage) fail('wps-import', '被重定向离开导入页（未登录？）');
  else if (importInfo.sessionOptions < 1) fail('wps-import', '场次下拉没有数据（脚本或接口异常）');
  report.errors = errors;
  report.failures = failures;
  report.ok = failures.length === 0 && errors.length === 0;
  if (reportPath) {
    fs.mkdirSync(path.dirname(reportPath), { recursive: true });
    fs.writeFileSync(reportPath, JSON.stringify(report, null, 2), 'utf8');
  }
  client.close();

  console.log(JSON.stringify({ ok: report.ok, failures: failures.length, jsErrors: errors.length, firstFailures: failures.slice(0, 6), firstErrors: errors.slice(0, 6) }, null, 2));
  if (!report.ok) process.exit(1);
}

main().catch(function (error) {
  console.error('UI_REGRESSION_ERROR ' + (error && error.stack ? error.stack : error));
  process.exit(1);
});
