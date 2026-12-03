// Mock PA-220 device server — replays the v23 HAR contract exactly.
const http = require('http');
const fs = require('fs');
const path = require('path');

const path = require('path');
const ASSETS = path.resolve(__dirname, '..', '..', '..', 'assets', 'pa220-fsdata');
const LOG = [];
let armed = false;
let applyOffset = 0;
const PAYLOAD = 48394104, CHUNK = 131072;

const NOT_ARMED = '{"status":"fail","info":{"type":"not_armed","message":"no armed eMMC install plan"}}';
const RESULT_BODY = '{"status":"success","info":{"name":"openwrt-octeon-generic-pan_pa-220-initramfs-kernel.bin","size":48394104,"type":"ELF64","reboot":false,"install":{"manifest":"pa220-web-install-v1","mode":"existing","board_compatible":0,"crc_valid":0,"capacity_sectors":57802752,"target_partition":3,"target_start_lba":8004032,"target_sectors":8000064,"required_sectors":94520,"source_offset":0,"source_size":48394104,"repartition":null}}}';
function armedBody() {
  return '{"status":"success","info":{"name":"openwrt-octeon-generic-pan_pa-220-initramfs-kernel.bin","size":48394104,"reboot":false,"install":{"manifest":"pa220-web-install-v1","mode":"mmc","target_flash":"mmc","target_partition":3,"start_lba":8004032,"payload_offset":0,"payload_size":48394104,"chunk_bytes":131072,"ram_crc":"5b58e78e","applied":' + applyOffset + ',"confirm":"APPLY-5b58e78e"}}}';
}

function send(res, code, ctype, body, extra) {
  const b = Buffer.from(body);
  res.writeHead(code, Object.assign({
    'Cache-Control': 'no-store',
    'Connection': 'close',
    'Content-Type': ctype,
    'Content-Length': b.length
  }, extra || {}));
  res.end(b);
}

const server = http.createServer((req, res) => {
  const t = (Date.now() - T0) / 1000;
  const line = `t=${t.toFixed(2)} ${req.method} ${req.url}`;
  LOG.push(line);
  console.log('[srv]', line);
  const u = req.url.split('?')[0];
  if (u === '/mmc/plan') {
    return send(res, 200, 'application/json', armed ? armedBody() : NOT_ARMED);
  }
  if (u === '/result') {
    armed = true;
    console.log('[srv] *** ARMED (result received) ***');
    return send(res, 200, 'application/json', RESULT_BODY);
  }
  if (u === '/mmc/apply') {
    const next = Math.min(applyOffset + CHUNK, PAYLOAD);
    const done = next >= PAYLOAD;
    const j = JSON.stringify({ status: 'success', info: { next_offset: next, done: done, verified: done } });
    applyOffset = next;
    console.log('[srv] apply chunk -> offset ' + next + (done ? ' DONE' : ''));
    return send(res, 200, 'application/json', j);
  }
  if (u === '/upload') { return send(res, 200, 'application/json', RESULT_BODY); }
  if (u === '/api/storage') { return send(res, 200, 'application/json', '{"status":"success","info":{"partitions":[]}}'); }
  if (u === '/version') { return send(res, 200, 'application/json', '{"status":"success","info":{"version":"v23-sim"}}'); }
  if (u === '/sysinfo') { return send(res, 200, 'application/json', '{"status":"success","info":{}}'); }
  // static
  const f = path.join(ASSETS, u === '/' ? 'index.html' : u);
  if (fs.existsSync(f)) {
    const ext = path.extname(f);
    const ct = ext === '.html' ? 'text/html' : ext === '.js' ? 'application/javascript' : ext === '.css' ? 'text/css' : 'application/octet-stream';
    return send(res, 200, ct, fs.readFileSync(f));
  }
  return send(res, 404, 'text/html', '404');
});
const T0 = Date.now();
server.listen(8099, '127.0.0.1', () => console.log('[srv] listening 8099'));
process.on('exit', () => { fs.writeFileSync(__dirname + '/serverlog.txt', LOG.join('\n')); });
