#!/usr/bin/env node
// cdp-probe.mjs · 在已打开的 Edge 调试端口上执行一段页面表达式并打印 JSON
// 用法：node cdp-probe.mjs --cdp-port 9333 --url http://127.0.0.1:8081/admin.html \
//        --width 390 --height 844 --mobile --login admin:Admin@2026 \
//        --expr "document.documentElement.scrollWidth"
import fs from 'node:fs';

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

class Cdp {
  constructor(ws) { this.ws = ws; this.nextId = 1; this.pending = new Map();
    ws.addEventListener('message', (ev) => {
      let msg; try { msg = JSON.parse(ev.data); } catch (e) { return; }
      if (msg.id && this.pending.has(msg.id)) {
        const entry = this.pending.get(msg.id); this.pending.delete(msg.id);
        if (msg.error) entry.reject(new Error(msg.error.message)); else entry.resolve(msg.result);
      }
    });
  }
  static connect(url) {
    return new Promise((resolve, reject) => {
      const ws = new WebSocket(url);
      ws.addEventListener('open', () => resolve(new Cdp(ws)));
      ws.addEventListener('error', () => reject(new Error('connect failed')));
    });
  }
  send(method, params) {
    return new Promise((resolve, reject) => {
      const id = this.nextId++; this.pending.set(id, { resolve, reject });
      this.ws.send(JSON.stringify({ id, method, params: params || {} }));
    });
  }
  close() { try { this.ws.close(); } catch (e) {} }
}

const args = parseArgs(process.argv.slice(2));
const cdpPort = Number(args['cdp-port'] || 9333);
const url = String(args.url || 'about:blank');
const width = Number(args.width || 1440);
const height = Number(args.height || 900);
const mobile = !!args.mobile;
let expr = String(args.expr || 'document.title');
if (args['expr-file']) {
  expr = fs.readFileSync(String(args['expr-file']), 'utf8');
}
const login = args.login ? String(args.login) : '';

async function main() {
  const list = await (await fetch('http://127.0.0.1:' + cdpPort + '/json/list')).json();
  const page = (list || []).filter((i) => i.type === 'page')[0];
  if (!page) throw new Error('no page target');
  const client = await Cdp.connect(page.webSocketDebuggerUrl);
  await client.send('Page.enable');
  await client.send('Runtime.enable');
  await client.send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1, mobile });

  const evaluate = async (expression) => {
    const res = await client.send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true });
    if (res.exceptionDetails) {
      const d = res.exceptionDetails;
      throw new Error('page error: ' + String((d.exception && d.exception.description) || d.text));
    }
    return res.result ? res.result.value : undefined;
  };

  const origin = new URL(url).origin;
  if (login) {
    const [username, password] = login.split(':');
    await client.send('Page.navigate', { url: origin + '/login.html' });
    await sleep(900);
    const payload = JSON.stringify(JSON.stringify({ username, password, remember: true }));
    await evaluate('(async function(){ var r = await fetch("/api/auth/login", {method:"POST",headers:{"Content-Type":"application/json"},body:' + payload + '}); var d = await r.json(); localStorage.setItem("ov.token", d.token); localStorage.setItem("ov.user", JSON.stringify(d.user)); return d.user.role; })()');
  }

  await client.send('Page.navigate', { url });
  await sleep(Number(args.wait || 1600));
  const value = await evaluate(expr);
  console.log(JSON.stringify(value, null, 2));
  if (args.shot) {
    const shot = await client.send('Page.captureScreenshot', { format: 'png', fromSurface: true });
    fs.writeFileSync(String(args.shot), Buffer.from(shot.data, 'base64'));
  }
  client.close();
}

main().catch((e) => { console.error('PROBE_ERROR ' + (e && e.stack ? e.stack : e)); process.exit(1); });
