#!/usr/bin/env node
// ============================================================
// cdp-perf.mjs · 页面加载性能实测（零依赖，走 CDP）
// 用法：node cdp-perf.mjs --cdp-port 9350 --url http://127.0.0.1:8080/login.html [--wait 3000]
// 输出：导航耗时、资源总字节、逐个资源的耗时与体积（按体积降序）
// ============================================================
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
  constructor(ws) {
    this.ws = ws; this.nextId = 1; this.pending = new Map(); this.listeners = new Map();
    ws.addEventListener('message', (ev) => {
      let msg; try { msg = JSON.parse(ev.data); } catch (e) { return; }
      if (msg.id && this.pending.has(msg.id)) {
        const entry = this.pending.get(msg.id); this.pending.delete(msg.id);
        if (msg.error) entry.reject(new Error(msg.error.message)); else entry.resolve(msg.result);
        return;
      }
      if (msg.method) {
        const handlers = this.listeners.get(msg.method) || [];
        for (const h of handlers) { try { h(msg.params || {}); } catch (e) {} }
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
  on(method, handler) {
    if (!this.listeners.has(method)) this.listeners.set(method, []);
    this.listeners.get(method).push(handler);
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
const cdpPort = Number(args['cdp-port'] || 9350);
const url = String(args.url || 'http://127.0.0.1:8080/login.html');
const waitMs = Number(args.wait || 4000);
const width = Number(args.width || 1440);
const height = Number(args.height || 900);

async function main() {
  const list = await (await fetch('http://127.0.0.1:' + cdpPort + '/json/list')).json();
  const page = (list || []).filter((i) => i.type === 'page')[0];
  if (!page) throw new Error('no page target');
  const client = await Cdp.connect(page.webSocketDebuggerUrl);
  await client.send('Page.enable');
  await client.send('Runtime.enable');
  await client.send('Network.enable');
  await client.send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1, mobile: false });
  await client.send('Network.setCacheDisabled', { cacheDisabled: true });

  // 可选的网络限速：fast3g / slow3g / 4g
  const profiles = {
    '4g': { latency: 70, download: 4 * 1024 * 1024 / 8, upload: 1024 * 1024 / 8 },
    fast3g: { latency: 150, download: 1.6 * 1024 * 1024 / 8, upload: 750 * 1024 / 8 },
    slow3g: { latency: 300, download: 400 * 1024 / 8, upload: 400 * 1024 / 8 },
  };
  const throttleName = String(args.throttle || '');
  if (profiles[throttleName]) {
    const p = profiles[throttleName];
    await client.send('Network.emulateNetworkConditions', {
      offline: false, latency: p.latency,
      downloadThroughput: Math.round(p.download), uploadThroughput: Math.round(p.upload),
    });
    console.log('throttle=' + throttleName + ' latency=' + p.latency + 'ms down=' + Math.round(p.download / 1024) + 'KB/s');
  }

  await client.send('Page.navigate', { url });
  await sleep(waitMs);

  const expr = "(function(){ var nav = performance.getEntriesByType('navigation')[0] || {}; var res = performance.getEntriesByType('resource') || []; var sum = 0; var items = []; for (var i=0;i<res.length;i++){ var r = res[i]; sum += (r.transferSize||0); items.push({ name: r.name.split('/').pop(), type: r.initiatorType, ms: Math.round(r.duration), bytes: r.transferSize||0 }); } items.sort(function(a,b){return b.bytes-a.bytes;}); return { domContentLoaded: Math.round((nav.domContentLoadedEventEnd||0)), loadEvent: Math.round((nav.loadEventEnd||0)), ttfb: Math.round((nav.responseStart||0)), resources: items.length, totalKB: Math.round(sum/1024), top: items.slice(0,8), lcp: (function(){ var e = performance.getEntriesByType('largest-contentful-paint'); return e && e.length ? Math.round(e[e.length-1].startTime) : -1; })() }; })()";
  const res = await client.send('Runtime.evaluate', { expression: expr, returnByValue: true, awaitPromise: true });
  if (res.exceptionDetails) throw new Error('evaluate failed');
  const value = res.result.value;
  console.log(JSON.stringify(value, null, 2));
  client.close();
}

main().catch((e) => { console.error('PERF_ERROR ' + (e && e.stack ? e.stack : e)); process.exit(1); });
