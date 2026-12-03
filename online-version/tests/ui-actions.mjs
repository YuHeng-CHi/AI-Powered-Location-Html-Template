#!/usr/bin/env node
// ============================================================
// tests/ui-actions.mjs · 后台「按钮是否真的绑上」的点击检查
// ------------------------------------------------------------
// 由 ui-regression.ps1 在临时数据库上调用，写的都是临时数据。
// 覆盖：WPS 表单保存、学生页搜索、系统设置保存、考勤页批量标状态。
// 任何点击返回 false 或触发 JS 异常 → 退出码 1。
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
  if (!resp.ok) throw new Error('HTTP ' + resp.status);
  return resp.json();
}
async function waitFor(fn, timeoutMs, label) {
  const started = Date.now();
  for (;;) {
    const v = await fn();
    if (v) return v;
    if (Date.now() - started > timeoutMs) throw new Error('超时: ' + label);
    await sleep(250);
  }
}

class Cdp {
  constructor(ws) {
    this.ws = ws; this.nextId = 1; this.pending = new Map(); this.errors = [];
    const self = this;
    ws.addEventListener('message', (ev) => {
      let msg; try { msg = JSON.parse(ev.data); } catch (e) { return; }
      if (msg.id && self.pending.has(msg.id)) {
        const p = self.pending.get(msg.id); self.pending.delete(msg.id);
        if (msg.error) p.reject(new Error(msg.error.message)); else p.resolve(msg.result);
      } else if (msg.method === 'Page.javascriptDialogOpening') {
        // 页面弹原生 confirm/prompt 时自动接受，避免 CDP 求值被阻塞导致偶发失败
        self.send('Page.handleJavaScriptDialog', { accept: true, promptText: 'ok' }).catch(function () {});
      } else if (msg.method === 'Runtime.exceptionThrown') {
        const d = msg.params.exceptionDetails || {};
        const text = (d.exception && (d.exception.description || d.exception.value)) || d.text || '异常';
        self.errors.push(String(text).split('\n')[0]);
      }
    });
  }
  static connect(url) {
    return new Promise((resolve, reject) => {
      const ws = new WebSocket(url);
      ws.addEventListener('open', () => resolve(new Cdp(ws)));
      ws.addEventListener('error', () => reject(new Error('连接调试端口失败')));
    });
  }
  send(method, params) {
    const self = this;
    return new Promise((resolve, reject) => {
      const id = self.nextId++; self.pending.set(id, { resolve: resolve, reject: reject });
      self.ws.send(JSON.stringify({ id: id, method: method, params: params || {} }));
    });
  }
  close() { try { this.ws.close(); } catch (e) {} }
}

const args = parseArgs(process.argv.slice(2));
const cdpPort = Number(args['cdp-port'] || 9710);
const base = String(args.base || 'http://127.0.0.1:8710').replace(/\/$/, '');
const username = String(args.username || 'admin');
const password = String(args.password || '');
const reportPath = args.report ? String(args.report) : '';
const steps = [];
function step(name, data) { steps.push({ name: name, data: data }); }

const failures = [];
function fail(name, msg) { failures.push({ scope: name, message: msg }); }

async function main() {
  const list = await waitFor(async () => {
    try { return await fetchJson('http://127.0.0.1:' + cdpPort + '/json/list'); } catch (e) { return null; }
  }, 20000, '调试端口');
  const target = (list || []).filter(function (i) { return i.type === 'page'; })[0];
  if (!target) throw new Error('没有页面目标');
  const cdp = await Cdp.connect(target.webSocketDebuggerUrl);
  await cdp.send('Page.enable');
  await cdp.send('Runtime.enable');

  async function evaluate(expression) {
    const r = await cdp.send('Runtime.evaluate', { expression: expression, returnByValue: true, awaitPromise: true, userGesture: true });
    if (r.exceptionDetails) {
      const d = r.exceptionDetails;
      throw new Error('页面异常: ' + String((d.exception && d.exception.description) || d.text));
    }
    return r.result ? r.result.value : undefined;
  }
  async function navigate(url) {
    await cdp.send('Page.navigate', { url: url });
    await waitFor(async () => { try { return await evaluate("document.readyState === 'complete'"); } catch (e) { return false; } }, 20000, '加载');
  }

  // 先登录拿 token 注入 localStorage
  await navigate(base + '/login.html');
  await sleep(600);
  const loginOk = await evaluate("(async function(){ var r=await fetch('/api/auth/login',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({username:" + JSON.stringify(username) + ",password:" + JSON.stringify(password) + ",remember:true})}); var d=await r.json(); var t=d.token||(d.data&&d.data.token); var u=d.user||(d.data&&d.data.user); if(!t) return false; localStorage.setItem('ov.token',t); localStorage.setItem('ov.user',JSON.stringify(u)); return true; })()");
  if (!loginOk) throw new Error('管理员登录失败');
  await navigate(base + '/admin.html');
  await sleep(2600);

  async function click(selector, label) {
    cdp.errors = [];
    const found = await evaluate("(function(){ var el=document.querySelector(" + JSON.stringify(selector) + "); if(!el) return false; el.click(); return true; })()");
    await sleep(1500);
    if (!found) { fail(label, '找不到元素 ' + selector); return false; }
    if (cdp.errors.length) { fail(label, 'JS 异常: ' + cdp.errors[0]); return false; }
    return true;
  }
  async function goView(view, group) {
    // 切视图后等渲染完成（最多 4 秒），避免偶发时序问题
    const expr = "(function(){ " + (group ? "var g=document.querySelector('[data-group=\"" + group + "\"]'); if(g) g.click();" : "") + " var b=document.querySelector('[data-view=\"" + view + "\"]'); if(b){b.click();return true;} var s=document.querySelector('[data-subview=\"" + view + "\"]'); if(s){s.click();return true;} return false; })()";
    const ok = await evaluate(expr);
    await sleep(1800);
    for (let i = 0; i < 10; i++) {
      const visible = await evaluate("(function(){ var el=document.getElementById('view-" + view + "'); return el ? !el.classList.contains('hidden') : false; })()");
      if (visible) break;
      await sleep(300);
    }
    if (!ok) fail('switch-' + view, '无法切换到视图 ' + view);
    return ok;
  }

  await goView('wps');
  // 等表单行的定向下拉加载出「场次」选项（否则保存会把目标改成 Free 触发确认框）
  for (let i = 0; i < 15; i++) {
    const ready = await evaluate("(function(){ var sel=document.querySelector('#wpsFormRows select'); return !!(sel && sel.options && sel.options.length > 1); })()");
    if (ready) break;
    await sleep(300);
  }
  const wpsSaved = await click('[data-save]', 'wps-save');
  step('wps-save', { clicked: wpsSaved });


  // ---- 暂存池「流入考勤」弹窗（预填 + 场次选择 + 确认） ----
  await goView('wps');
  await sleep(1500);
  cdp.errors = [];
  const stagingRows = await evaluate("document.querySelectorAll('#stagingBody tr').length");
  const admitClicked = await evaluate("(function(){ var b=document.querySelector('[data-admit]'); if(!b) return false; b.click(); return true; })()");
  await sleep(800);
  const admitModal = await evaluate("(function(){ var m=document.getElementById('modal'); return { shown: m ? m.classList.contains('show') : false, fields: document.querySelectorAll('#modalForm .field').length, hasSessionSelect: !!document.querySelector('#modalForm select[name=\"sessionId\"]') }; })()");
  if (!admitClicked) {
    // 临时库里可能没有待归档记录，属于正常情况
    const diag = await evaluate("(function(){ return { rows: document.querySelectorAll('#stagingBody tr').length, text: ((document.getElementById('stagingBody')||{}).innerText||'').replace(/\\s+/g,' ').slice(0,80), meta: ((document.getElementById('stagingMeta')||{}).innerText||'') }; })()");
    console.log('  (跳过暂存流入：当前没有待归档记录) ' + JSON.stringify(diag));
  } else {
    if (!admitModal.shown) fail('staging-admit', '点「流入考勤」没有出现弹窗');
    else if (!admitModal.hasSessionSelect) fail('staging-admit', '弹窗缺少场次选择');
    else {
      // fill-admit-person：把「签到人信息」改成名单里的合法学生，避免临时数据里学号非法导致后端拒绝
      await evaluate("(async function(){ var r=await fetch('/api/auth/students'); var d=await r.json(); var list=(d.data&&d.data.students)||d.students||[]; if(!list.length) return false; var input=document.querySelector('#modalForm input[name=person]'); if(input){ input.value=list[0].studentNo; input.dispatchEvent(new Event('input',{bubbles:true})); } return true; })()");
      await sleep(300);
      await evaluate("(function(){ var b=document.getElementById('modalOk'); if (b) b.click(); return true; })()");
      await sleep(2500);
      const closed = await evaluate("(function(){ var m=document.getElementById('modal'); return m ? !m.classList.contains('show') : false; })()");
      // 空状态会渲染一行「暂无待归档记录」，所以用「还有没有流入按钮」判断
      const pendingAfter = await evaluate("(async function(){ var api=window.OV&&window.OV.api; if(!api||!api.request) return -1; var d=await api.request('/api/admin/staging'); var items=d.items||[]; return items.filter(function(x){return !x.archivedAt;}).length; })()");
      if (pendingAfter < 0) fail('staging-admit', '无法通过前端 API 客户端读取暂存池');
      const buttonsAfter = await evaluate("document.querySelectorAll('[data-admit]').length");
      if (!closed) fail('staging-admit', '确认后弹窗未关闭（可能接口报错）');
      else if (pendingAfter > 0 || buttonsAfter > 0) fail('staging-admit', '流入后暂存池仍有待归档（pending=' + pendingAfter + ', buttons=' + buttonsAfter + '）');
    }
    if (cdp.errors.length) fail('staging-admit', 'JS 异常: ' + cdp.errors[0]);
  }
  await goView('students');
  await click('#btnStudentSearch', 'students-search');
  await click('#btnStudentReset', 'students-reset');

  await goView('settings', 'system');
  await click('#btnSaveSettings', 'settings-save');

  await goView('attendance', 'records');
  await click('[data-mark="present"]', 'attendance-mark-all');


  // ---- 弹窗表单：能打开、有字段、能取消 ----
  async function openModalCheck(btnSelector, label) {
    cdp.errors = [];
    const opened = await evaluate("(function(){ var b=document.querySelector(" + JSON.stringify(btnSelector) + "); if(!b) return false; b.click(); return true; })()");
    await sleep(700);
    const shown = await evaluate("(function(){ var m=document.getElementById('modal'); return m ? m.classList.contains('show') : false; })()");
    const fields = await evaluate("document.querySelectorAll('#modalForm .field').length");
    if (opened) {
      await evaluate("(function(){ var b=document.getElementById('modalCancel'); if (b) b.click(); return true; })()");
      await sleep(400);
    }
    const closed = await evaluate("(function(){ var m=document.getElementById('modal'); return m ? !m.classList.contains('show') : false; })()");
    const result = { opened: opened, shown: shown, fields: fields, closed: closed };
    if (!opened) fail(label, '找不到按钮 ' + btnSelector);
    else if (!shown) fail(label, '弹窗未打开');
    else if (!fields) fail(label, '弹窗里没有表单字段');
    else if (!closed) fail(label, '点取消后弹窗未关闭');
    if (cdp.errors.length) fail(label, 'JS 异常: ' + cdp.errors[0]);
    return result;
  }

  await goView('students');
  await openModalCheck('#btnNewStudent', 'modal-student');
  await goView('sessions', 'records');
  await openModalCheck('#btnNewSession', 'modal-session');
  await goView('users', 'system');
  await openModalCheck('#btnNewUser', 'modal-user');

  // ---- 删除确认弹窗：点删除 → 弹确认框 → 确定后记录减少 ----
  cdp.errors = [];
  const rowsBefore = await evaluate("document.querySelectorAll('#studentRows tr').length");
  const delClicked = await evaluate("(function(){ var b=document.querySelector('[data-student-del]'); if(!b) return false; b.click(); return true; })()");
  await sleep(700);
  const confirmShown = await evaluate("(function(){ var m=document.getElementById('modal'); return m ? m.classList.contains('show') : false; })()");
  if (delClicked) {
    await evaluate("(function(){ var b=document.getElementById('modalOk'); if (b) b.click(); return true; })()");
    await sleep(1800);
  }
  const rowsAfter = await evaluate("document.querySelectorAll('#studentRows tr').length");
  if (!delClicked) fail('confirm-delete', '找不到学生删除按钮');
  else if (!confirmShown) fail('confirm-delete', '点删除后没有出现确认弹窗');
  else if (!(rowsAfter < rowsBefore)) fail('confirm-delete', '确认后学生数量没有减少（' + rowsBefore + '→' + rowsAfter + '）');
  if (cdp.errors.length) fail('confirm-delete', 'JS 异常: ' + cdp.errors[0]);
  cdp.close();
  const ok = failures.length === 0;
  const report = { ok: ok, failures: failures, steps: steps, at: new Date().toISOString() };
  if (reportPath) {
    fs.mkdirSync(path.dirname(reportPath), { recursive: true });
    fs.writeFileSync(reportPath, JSON.stringify(report, null, 2), 'utf8');
  }
  console.log(JSON.stringify({ ok: ok, failures: failures, steps: steps }, null, 2));
  if (!ok) process.exit(1);
}

main().catch(function (e) {
  try {
    const report = {
      ok: false,
      fatal: String((e && e.stack) || e),
      failures: failures,
      steps: steps,
      at: new Date().toISOString(),
    };
    if (reportPath) {
      fs.mkdirSync(path.dirname(reportPath), { recursive: true });
      fs.writeFileSync(reportPath, JSON.stringify(report, null, 2), 'utf8');
    }
  } catch (writeErr) { /* 忽略报告写入失败 */ }
  console.error('UI_ACTIONS_ERROR ' + (e && e.stack ? e.stack : e));
  process.exit(1);
});
