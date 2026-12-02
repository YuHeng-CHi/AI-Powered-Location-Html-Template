#!/usr/bin/env node
// ============================================================
// cdp-shot.mjs · 用 Chrome DevTools Protocol 截图（联网版 QA 辅助）
// - 由 tests/screenshot.ps1 调用：Edge 以 --remote-debugging-port 启动后连接
// - 先在登录页通过 /api/auth/login 取得 token 并写入 localStorage（ov.token / ov.user），
//   再打开 index.html 截取「已登录」主页（桌面 + 手机两种视口）
// - 同时采集：横向溢出、顶栏用户信息、接口错误横幅、控制台 JS 错误、网络错误
// - 零第三方依赖：Node 22+ 内置全局 WebSocket / fetch（本机 Node 26）
// 输出：截图 PNG 到 --out-dir；检查结果 JSON 到 --report
// ============================================================
import fs from "node:fs";
import path from "node:path";

function parseArgs(argv) {
  const out = {};
  for (let i = 0; i < argv.length; i++) {
    const key = argv[i];
    if (typeof key !== "string" || key.indexOf("--") !== 0) continue;
    const name = key.slice(2);
    const next = argv[i + 1];
    if (next !== undefined && next.indexOf("--") !== 0) { out[name] = next; i++; }
    else { out[name] = true; }
  }
  return out;
}

function parseSize(value, fallbackWidth, fallbackHeight) {
  const parts = String(value || "").toLowerCase().split("x");
  const width = Number(parts[0]);
  const height = Number(parts[1]);
  return {
    width: Number.isFinite(width) && width > 0 ? width : fallbackWidth,
    height: Number.isFinite(height) && height > 0 ? height : fallbackHeight
  };
}

function sleep(ms) {
  return new Promise(function (resolve) { setTimeout(resolve, ms); });
}

async function fetchJson(url, options) {
  const resp = await fetch(url, options);
  if (!resp.ok) throw new Error("HTTP " + resp.status + " " + url);
  return resp.json();
}

async function waitFor(fn, timeoutMs, intervalMs, label) {
  const deadline = Date.now() + timeoutMs;
  let lastError = null;
  while (Date.now() < deadline) {
    try {
      const value = await fn();
      if (value) return value;
    } catch (error) {
      lastError = error;
    }
    await sleep(intervalMs || 250);
  }
  throw new Error("等待超时: " + (label || "") + (lastError ? "（" + lastError.message + "）" : ""));
}

class CdpClient {
  constructor(ws) {
    this.ws = ws;
    this.nextId = 0;
    this.pending = new Map();
    this.listeners = new Map();
    this.closed = false;
  }

  static async connect(wsUrl) {
    const ws = new WebSocket(wsUrl);
    await new Promise(function (resolve, reject) {
      const timer = setTimeout(function () { reject(new Error("WebSocket 连接超时")); }, 10000);
      ws.onopen = function () { clearTimeout(timer); resolve(); };
      ws.onerror = function () { clearTimeout(timer); reject(new Error("WebSocket 连接失败: " + wsUrl)); };
    });
    const client = new CdpClient(ws);
    ws.onmessage = function (event) { client.dispatch(String(event.data)); };
    ws.onclose = function () { client.closed = true; };
    return client;
  }

  dispatch(data) {
    let message;
    try { message = JSON.parse(data); } catch (error) { return; }
    if (message.id !== undefined && this.pending.has(message.id)) {
      const waiter = this.pending.get(message.id);
      this.pending.delete(message.id);
      if (message.error) waiter.reject(new Error(message.error.message || JSON.stringify(message.error)));
      else waiter.resolve(message.result);
      return;
    }
    if (message.method) {
      const handlers = this.listeners.get(message.method) || [];
      for (const handler of handlers) {
        try { handler(message.params || {}); } catch (error) { /* 忽略监听器异常 */ }
      }
    }
  }

  on(method, handler) {
    const handlers = this.listeners.get(method) || [];
    handlers.push(handler);
    this.listeners.set(method, handlers);
  }

  send(method, params) {
    const self = this;
    return new Promise(function (resolve, reject) {
      const id = self.nextId++;
      self.pending.set(id, { resolve: resolve, reject: reject });
      try {
        self.ws.send(JSON.stringify({ id: id, method: method, params: params || {} }));
      } catch (error) {
        self.pending.delete(id);
        reject(error);
      }
    });
  }

  close() {
    try { this.ws.close(); } catch (error) { /* 忽略 */ }
  }
}

const args = parseArgs(process.argv.slice(2));
const cdpPort = Number(args["cdp-port"] || 9222);
const loginUrl = String(args["login-url"] || "");
const indexUrl = String(args["index-url"] || "");
const username = String(args.username || "teacher");
const password = String(args.password || "Class@2026");
const outDir = path.resolve(String(args["out-dir"] || "screenshots"));
const reportPath = args.report ? path.resolve(String(args.report)) : "";
const desktop = parseSize(args.desktop, 1440, 900);
const mobile = parseSize(args.mobile, 390, 844);
const extraSizes = String(args["extra-sizes"] || "").split(",").map(function (item) { return parseSize(item.trim(), 0, 0); }).filter(function (size) { return size.width > 0 && size.height > 0; });
const loginOnly = !!args["login-only"];
function sizeKey(size) { return size.width + "x" + size.height; }

function writeReport(report) {
  if (!reportPath) return;
  fs.mkdirSync(path.dirname(reportPath), { recursive: true });
  fs.writeFileSync(reportPath, JSON.stringify(report, null, 2), "utf8");
}

function loginExpression() {
  const payload = JSON.stringify({ username: username, password: password, remember: true });
  return "(async function(){ var resp = await fetch('/api/auth/login', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: " + JSON.stringify(payload) + " }); var data = await resp.json(); if (!resp.ok || !data.token) { throw new Error('登录失败: ' + (data && data.message ? data.message : resp.status)); } localStorage.setItem('ov.token', data.token); localStorage.setItem('ov.user', JSON.stringify(data.user)); return { ok: true, username: data.user.username, displayName: data.user.displayName, role: data.user.role, tokenLength: data.token.length }; })()";
}

const PAGE_INFO_EXPRESSION = "(function(){ var doc = document.documentElement; var inner = window.innerWidth || doc.clientWidth || 0; var chip = document.querySelector('#userChip'); var alertEl = document.querySelector('#appAlert'); var alertShown = false; if (alertEl) { var cs = getComputedStyle(alertEl); alertShown = cs.display !== 'none' && cs.visibility !== 'hidden' && alertEl.textContent.replace(/\\s+/g, '').length > 0; } var tokenLength = -1; try { var token = localStorage.getItem('ov.token') || sessionStorage.getItem('ov.token'); tokenLength = token ? token.length : 0; } catch (error) { tokenLength = -1; } return { title: document.title, overflowX: doc.scrollWidth - inner, scrollWidth: doc.scrollWidth, innerWidth: inner, pageHeight: doc.scrollHeight, userChip: chip ? chip.textContent.replace(/\\s+/g, ' ').trim() : '', userName: (document.querySelector('#userName') || {}).textContent || '', roleTag: (document.querySelector('#userRole') || {}).textContent || '', avatar: (document.querySelector('#userAvatar') || {}).textContent || '', logout: !!document.querySelector('#btnLogout'), appAlertShown: alertShown, appAlertText: alertEl ? alertEl.textContent.replace(/\\s+/g, ' ').trim() : '', netStatus: (document.querySelector('#netStatusText') || {}).textContent || '', rankRows: document.querySelectorAll('#rankBody tr').length, tokenLength: tokenLength }; })()";

async function main() {
  if (!loginUrl || !indexUrl) throw new Error("缺少 --login-url / --index-url 参数");
  fs.mkdirSync(outDir, { recursive: true });

  const pageTarget = await waitFor(async function () {
    try {
      const list = await fetchJson("http://127.0.0.1:" + cdpPort + "/json/list");
      const pages = list.filter(function (item) { return item.type === "page"; });
      return pages.length > 0 ? pages[0] : null;
    } catch (error) {
      return null;
    }
  }, 30000, 250, "Edge 调试端口就绪");

  const client = await CdpClient.connect(pageTarget.webSocketDebuggerUrl);
  const errors = [];
  let stage = "init";

  client.on("Runtime.exceptionThrown", function (params) {
    const details = params.exceptionDetails || {};
    const description = (details.exception && (details.exception.description || details.exception.value)) || details.text || "未知异常";
    errors.push({ stage: stage, kind: "js-exception", text: String(description).split("\n")[0] });
  });
  client.on("Runtime.consoleAPICalled", function (params) {
    if (params.type !== "error" && params.type !== "assert") return;
    const parts = (params.args || []).map(function (arg) {
      if (arg.value !== undefined) return String(arg.value);
      return arg.description || arg.type || "";
    });
    errors.push({ stage: stage, kind: "console-error", text: parts.join(" ") });
  });
  client.on("Log.entryAdded", function (params) {
    const entry = params.entry || {};
    if (entry.level !== "error") return;
    const text = entry.text || (entry.url ? "加载失败: " + entry.url : "");
    if (!text) return;
    errors.push({ stage: stage, kind: "log-error", text: text });
  });

  function errorsFor(name) {
    return errors.filter(function (item) { return item.stage === name; });
  }

  async function evaluate(expression) {
    const result = await client.send("Runtime.evaluate", {
      expression: expression,
      returnByValue: true,
      awaitPromise: true,
      userGesture: true
    });
    if (result.exceptionDetails) {
      const details = result.exceptionDetails;
      const description = (details.exception && details.exception.description) || details.text || "unknown";
      throw new Error("页面脚本异常: " + String(description).split("\n")[0]);
    }
    return result.result ? result.result.value : undefined;
  }

  async function setViewport(size, isMobile) {
    await client.send("Emulation.setDeviceMetricsOverride", {
      width: size.width,
      height: size.height,
      deviceScaleFactor: 1,
      mobile: !!isMobile
    });
  }

  async function navigate(url) {
    await client.send("Page.navigate", { url: url });
    await waitFor(async function () {
      try { return await evaluate("document.readyState === 'complete'"); } catch (error) { return false; }
    }, 20000, 150, "页面加载 " + url);
  }

  const CLIPPED_EXPRESSION = "(function(){ var inner = window.innerWidth || document.documentElement.clientWidth || 0; var sels = ['.auth-shell', '.auth-grid', '.auth-card', '#loginForm', '.auth-hero-inner', '.auth-switches', '.topbar', '.today-card', '.kpi-grid', '#seatmap', '#rankTable', '.io', 'footer']; var clipped = []; for (var si = 0; si < sels.length; si++) { var nodes = document.querySelectorAll(sels[si]); for (var ni = 0; ni < nodes.length; ni++) { var rc = nodes[ni].getBoundingClientRect(); if (rc.width > 0 && rc.height > 0 && (rc.right > inner + 1 || rc.left < -1)) { clipped.push({ sel: sels[si], left: Math.round(rc.left), right: Math.round(rc.right), width: Math.round(rc.width) }); } } } return clipped; })()";

  async function pageInfo() {
    const base = await evaluate(PAGE_INFO_EXPRESSION);
    base.clipped = await evaluate(CLIPPED_EXPRESSION);
    return base;
  }

  async function capture(name) {
    const result = await client.send("Page.captureScreenshot", {
      format: "png",
      fromSurface: true,
      captureBeyondViewport: false
    });
    const file = path.join(outDir, name);
    fs.writeFileSync(file, Buffer.from(result.data, "base64"));
    return file;
  }

  await client.send("Page.enable");
  await client.send("Runtime.enable");
  await client.send("Log.enable");

  const report = { ok: true, startedAt: new Date().toISOString(), checks: {}, errors: errors, shots: {} };

  // 1) 登录页桌面视口（此时 profile 干净，无 token）
  stage = "login-desktop";
  await setViewport(desktop, false);
  await navigate(loginUrl);
  await sleep(1200);
  report.checks.loginDesktop = await pageInfo();
  report.checks.loginDesktop.errors = errorsFor(stage);
  report.shots.loginDesktop = await capture("login-desktop.png");

  // 2) 登录页手机视口
  stage = "login-mobile";
  await setViewport(mobile, true);
  await navigate(loginUrl);
  await sleep(1200);
  report.checks.loginMobile = await pageInfo();
  report.checks.loginMobile.errors = errorsFor(stage);
  report.shots.loginMobile = await capture("login-mobile.png");

  // 2.1) 额外手机宽度（375 / 360 / 320 等）：确认登录页无横向溢出与元素裁切
  report.checks.loginExtra = {};
  for (const size of extraSizes) {
    stage = "login-" + sizeKey(size);
    await setViewport(size, true);
    await navigate(loginUrl);
    await sleep(1000);
    const info = await pageInfo();
    info.errors = errorsFor(stage);
    report.checks.loginExtra[sizeKey(size)] = info;
  }

  if (loginOnly) {
    client.close();
    writeReport(report);
    console.log(JSON.stringify({ ok: true, loginOnly: true, shots: report.shots, errorCount: errors.length }));
    return;
  }

  // 3) 回到桌面视口，在登录页同源上下文中登录并注入 token
  stage = "inject";
  await setViewport(desktop, false);
  await navigate(loginUrl);
  await sleep(600);
  const injected = await evaluate(loginExpression());
  report.injected = injected;
  await sleep(400);

  // 4) 打开 index.html（携带登录态），等待数据渲染后截图
  stage = "index-desktop";
  await navigate(indexUrl);
  let renderOk = false;
  try {
    await waitFor(async function () {
      try {
        return await evaluate("(function(){ var rows = document.querySelectorAll('#rankBody tr').length; var name = (document.querySelector('#userName') || {}).textContent || ''; return rows > 0 || (name.length > 0 && name.indexOf('加载中') < 0); })()");
      } catch (error) { return false; }
    }, 15000, 250, "index.html 数据渲染");
    renderOk = true;
  } catch (error) {
    renderOk = false;
  }
  await sleep(2500);
  report.checks.indexDesktop = await pageInfo();
  report.checks.indexDesktop.errors = errorsFor(stage);
  report.checks.indexDesktop.renderOk = renderOk;
  report.shots.indexDesktop = await capture("index-desktop.png");

  // 5) 手机视口主页
  stage = "index-mobile";
  await setViewport(mobile, true);
  await sleep(1600);
  report.checks.indexMobile = await pageInfo();
  report.checks.indexMobile.errors = errorsFor(stage);
  report.shots.indexMobile = await capture("index-mobile.png");
  report.checks.indexMobile.renderOk = report.checks.indexDesktop.renderOk;

  // 5.1) 额外手机宽度：确认主页无横向溢出与元素裁切
  report.checks.indexExtra = {};
  for (const size of extraSizes) {
    stage = "index-" + sizeKey(size);
    await setViewport(size, true);
    await navigate(indexUrl);
    try {
      await waitFor(async function () {
        try {
          return await evaluate("(function(){ return document.querySelectorAll('#rankBody tr').length > 0; })()");
        } catch (error) { return false; }
      }, 10000, 250, "index 额外宽度渲染");
    } catch (error) { /* 渲染超时仍采集布局数据 */ }
    await sleep(1800);
    const info = await pageInfo();
    info.errors = errorsFor(stage);
    report.checks.indexExtra[sizeKey(size)] = info;
  }

  client.close();

  writeReport(report);
  console.log(JSON.stringify({
    ok: true,
    injectedUser: injected ? injected.displayName + "/" + injected.role : null,
    renderOk: renderOk,
    indexUserName: report.checks.indexDesktop.userName,
    indexRankRows: report.checks.indexDesktop.rankRows,
    errorCount: errors.length,
    shots: report.shots
  }));
}

main().catch(function (error) {
  console.error("CDP_SHOT_ERROR " + (error && error.stack ? error.stack : error));
  process.exit(1);
});
