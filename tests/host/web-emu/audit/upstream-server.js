// Serves the UPSTREAM uBootKit fsdata (chenxin527/uboot-qsdk12.5-build,
// u-boot-2016/failsafe/fsdata) exactly as upstream failsafe does --
// upload pages are the generated appInit shell (misc.c upload_html_handler)
// -- and proxies every API call to the PA-220 emulator, so the original
// design can be rendered side by side with ours.
//   node upstream-server.js <upstream-fsdata-dir> [port=8081] [emu=127.0.0.1:8080]
const http = require('http'), fs = require('fs'), path = require('path');
const DIR = process.argv[2], PORT = +(process.argv[3] || 8081);
const [EH, EP] = (process.argv[4] || '127.0.0.1:8080').split(':');
const UPLOAD_PAGES = ['firmware', 'art', 'cdt', 'initramfs', 'ptable', 'simg', 'uboot', 'mibib'];
const CT = { '.html': 'text/html', '.js': 'application/javascript', '.css': 'text/css' };
http.createServer((req, res) => {
  const u = req.url.split('?')[0];
  const m = u.match(/^\/([a-z]+)\.html$/);
  if (m && UPLOAD_PAGES.includes(m[1])) {
    const p = m[1];
    res.writeHead(200, { 'Content-Type': 'text/html' });
    return res.end(`<!DOCTYPE HTML><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width, initial-scale=1'><title></title><link rel='stylesheet' href='/style.css'><script src='/main.js'></script></head><body onload='appInit("${p}")' data-page='${p}'></body></html>`);
  }
  const f = path.join(DIR, u === '/' ? 'index.html' : path.normalize(u));
  if (!path.resolve(f).startsWith(path.resolve(DIR) + path.sep)) { res.writeHead(403); return res.end(); }
  if (req.method === 'GET' && f.startsWith(DIR) && fs.existsSync(f) && fs.statSync(f).isFile()) {
    res.writeHead(200, { 'Content-Type': CT[path.extname(f)] || 'application/octet-stream' });
    return res.end(fs.readFileSync(f));
  }
  const pr = http.request({ host: EH, port: EP, path: req.url, method: req.method, headers: req.headers }, r => {
    res.writeHead(r.statusCode, r.headers); r.pipe(res);
  });
  pr.on('error', e => { res.writeHead(502); res.end(String(e)); });
  req.pipe(pr);
}).listen(PORT, '0.0.0.0', () => console.log('upstream ref on', PORT));
