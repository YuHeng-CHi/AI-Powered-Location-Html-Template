// 极简静态服务器：无依赖，转发 CLI 的 --host / --port 参数
const http = require('http');
const fs = require('fs');
const path = require('path');

const args = process.argv.slice(2);
function argVal(name, dflt) {
  for (let i = 0; i < args.length; i++) {
    if (args[i] === `--${name}`) return args[i + 1];
    if (args[i].startsWith(`--${name}=`)) return args[i].slice(name.length + 3);
  }
  return dflt;
}

const port = Number(argVal('port', process.env.PORT || 7100));
const host = argVal('host', '0.0.0.0');
const root = __dirname;

const mime = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.jpg': 'image/jpeg',
  '.jpeg': 'image/jpeg',
  '.webp': 'image/webp',
  '.ico': 'image/x-icon',
  '.csv': 'text/csv; charset=utf-8',
};

http
  .createServer((req, res) => {
    let p;
    try {
      p = decodeURIComponent(req.url.split('?')[0]);
    } catch (err) {
      // 畸形 URL（如 /%E0%A4%A）不能让 dev server 整个进程崩掉
      res.writeHead(400);
      return res.end('Bad Request');
    }
    if (p === '/') p = '/index.html';
    const fp = path.join(root, p);
    // 用 path.relative 判越界，避免 "…Template2" 这类同前缀目录绕过 startsWith
    const rel = path.relative(root, fp);
    if (rel.startsWith("..") || path.isAbsolute(rel)) {
      res.writeHead(403);
      return res.end('Forbidden');
    }
    fs.readFile(fp, (err, data) => {
      if (err) {
        res.writeHead(404);
        return res.end('404 Not Found');
      }
      res.writeHead(200, {
        'Content-Type': mime[path.extname(fp).toLowerCase()] || 'application/octet-stream',
        'Cache-Control': 'no-store',
      });
      res.end(data);
    });
  })
  .listen(port, host, () => {
    console.log(`[dev] serving ${root}`);
    console.log(`[dev] http://${host}:${port}`);
  });
