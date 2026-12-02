#!/usr/bin/env node
// render-svg.mjs · 用无头浏览器把 SVG 光栅化成 PNG（透明背景）
// 用法：node render-svg.mjs --cdp-port 9360 --svg <path> --out-dir <dir> --sizes 3072x1024,1600x533
import fs from 'node:fs';
import path from 'node:path';

function parseArgs(argv) {
  const out = {};
  for (let i = 0; i < argv.length; i++) {
    const k = argv[i];
    if (typeof k !== 'string' || k.indexOf('--') !== 0) continue;
    const name = k.slice(2); const next = argv[i + 1];
    if (next !== undefined && next.indexOf('--') !== 0) { out[name] = next; i++; } else { out[name] = true; }
  }
  return out;
}
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

class Cdp {
  constructor(ws) { this.ws = ws; this.id = 1; this.pending = new Map();
    ws.addEventListener('message', (ev) => { let m; try { m = JSON.parse(ev.data); } catch (e) { return; }
      if (m.id && this.pending.has(m.id)) { const e = this.pending.get(m.id); this.pending.delete(m.id);
        if (m.error) e.reject(new Error(m.error.message)); else e.resolve(m.result); } }); }
  static connect(url) { return new Promise((res, rej) => { const ws = new WebSocket(url);
    ws.addEventListener('open', () => res(new Cdp(ws))); ws.addEventListener('error', () => rej(new Error('connect failed'))); }); }
  send(method, params) { return new Promise((res, rej) => { const id = this.id++; this.pending.set(id, { resolve: res, reject: rej });
    this.ws.send(JSON.stringify({ id, method, params: params || {} })); }); }
  close() { try { this.ws.close(); } catch (e) {} }
}

const args = parseArgs(process.argv.slice(2));
const cdpPort = Number(args['cdp-port'] || 9360);
const svg = path.resolve(String(args.svg));
const outDir = path.resolve(String(args['out-dir'] || '.'));
const sizes = String(args.sizes || '3072x1024').split(',').map((s) => s.trim()).filter(Boolean);

async function main() {
  fs.mkdirSync(outDir, { recursive: true });
  const list = await (await fetch('http://127.0.0.1:' + cdpPort + '/json/list')).json();
  const page = (list || []).filter((i) => i.type === 'page')[0];
  if (!page) throw new Error('no page target');
  const client = await Cdp.connect(page.webSocketDebuggerUrl);
  await client.send('Page.enable');
  await client.send('Runtime.enable');
  // 透明背景，保留楼体的镂空部分
  await client.send('Emulation.setDefaultBackgroundColorOverride', { color: { r: 0, g: 0, b: 0, a: 0 } });

  const fileUrl = 'file:///' + svg.replace(/\\/g, '/');
  for (const size of sizes) {
    const [w, h] = size.split('x').map(Number);
    await client.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: false });
    await client.send('Page.navigate', { url: fileUrl });
    await sleep(1200);
    const shot = await client.send('Page.captureScreenshot', { format: 'png', fromSurface: true, captureBeyondViewport: false });
    const out = path.join(outDir, 'building-' + w + 'x' + h + '.png');
    fs.writeFileSync(out, Buffer.from(shot.data, 'base64'));
    console.log('RENDERED ' + out + ' ' + w + 'x' + h + ' ' + fs.statSync(out).size + ' bytes');
  }
  client.close();
}
main().catch((e) => { console.error('RENDER_ERROR ' + (e && e.stack ? e.stack : e)); process.exit(1); });
