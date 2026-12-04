// Mock PA-220 device server — replays the v23 HAR contract exactly.
const http = require('http');
const fs = require('fs');
const path = require('path');

const ASSETS = path.resolve(__dirname, '..', '..', '..', 'assets', 'pa220-fsdata');
const LOG = [];
let armed = false;
let applyOffset = 0;
const PAYLOAD = 48394104, CHUNK = 131072;

const NOT_ARMED = '{"status":"fail","info":{"type":"not_armed","message":"no armed eMMC install plan"}}';
const UBOOT_NOT_ARMED = '{"status":"fail","info":{"type":"not_armed","message":"no armed U-Boot upgrade plan"}}';
const RESULT_BODY = '{"status":"success","info":{"name":"openwrt-octeon-generic-pan_pa-220-initramfs-kernel.bin","size":48394104,"type":"ELF64","reboot":false,"install":{"manifest":"pa220-web-install-v1","mode":"existing","board_compatible":0,"crc_valid":0,"capacity_sectors":57802752,"target_partition":3,"target_start_lba":8004032,"target_sectors":8000064,"required_sectors":94520,"source_offset":0,"source_size":48394104,"repartition":null}}}';
function armedBody() {
  return '{"status":"success","info":{"name":"openwrt-octeon-generic-pan_pa-220-initramfs-kernel.bin","size":48394104,"reboot":false,"install":{"manifest":"pa220-web-install-v1","mode":"mmc","target_flash":"mmc","target_partition":3,"start_lba":8004032,"payload_offset":0,"payload_size":48394104,"chunk_bytes":131072,"ram_crc":"5b58e78e","applied":' + applyOffset + ',"confirm":"APPLY-5b58e78e"}}}';
}
/* K8 v26b: U-Boot (SPI) plan contract -- mirrors the device /uboot/plan and
 * /uboot/apply responses.  The sim asserts the page always posts the armed
 * confirm token (the v26 retest failure mode was 127 empty-confirm posts). */
const UBOOT_TOTAL = 1541256, UBOOT_CHUNK = 65536, UBOOT_BASE = 2278432;
const UBOOT_TOKEN = 'APPLY-4f8abc1d';
let ubootArmed = false, ubootOffset = 0;
const UBOOT_RECEIVED = [];
function ubootArmedBody() {
  return '{"status":"success","info":{"name":"u-boot.bin","size":' + UBOOT_TOTAL +
    ',"type":"Octeon bootloader","reboot":false,"install":{"manifest":"pa220-web-install-v1",' +
    '"mode":"uboot","target_flash":"spi","window_base":' + UBOOT_BASE + ',"window_size":1572864,' +
    '"erase_blocks":24,"chunk":' + UBOOT_CHUNK + ',"payload_offset":64,"payload_size":' +
    (UBOOT_TOTAL - 64) + ',"payload_crc":"00000000","ram_crc":"4f8abc1d","applied":' +
    ubootOffset + ',"confirm":"' + UBOOT_TOKEN + '"}}}';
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
    ubootArmed = true;
    ubootOffset = 0;
    console.log('[srv] *** ARMED (result received) ***');
    return send(res, 200, 'application/json', RESULT_BODY);
  }
  if (u === '/uboot/plan') {
    return send(res, 200, 'application/json', ubootArmed ? ubootArmedBody() : UBOOT_NOT_ARMED);
  }
  if (u === '/uboot/apply') {
    let raw = '';
    req.on('data', c => { raw += c; });
    req.on('end', () => {
      const cf = (raw.match(/name="confirm"\r\n\r\n(.*?)\r\n------/) || [])[1];
      const of = (raw.match(/name="offset"\r\n\r\n(.*?)\r\n------/) || [])[1];
      UBOOT_RECEIVED.push(cf === undefined ? '<missing>' : cf);
      if (cf !== UBOOT_TOKEN) {
        return send(res, 200, 'application/json',
          '{"status":"fail","info":{"type":"confirm_mismatch","message":"type the confirm token exactly as shown"}}');
      }
      const off = of ? parseInt(of, 16) : 0;
      const next = Math.min(off + UBOOT_CHUNK, UBOOT_TOTAL);
      const done = next >= UBOOT_TOTAL;
      ubootOffset = next;
      console.log('[srv] uboot apply off=' + off + ' -> ' + next + (done ? ' DONE' : ''));
      return send(res, 200, 'application/json', JSON.stringify({
        status: 'success', info: { next_offset: next, done: done, verified: done }
      }));
    });
    return;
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
  if (u === '/sim/uboot-received') {
    return send(res, 200, 'application/json', JSON.stringify(UBOOT_RECEIVED));
  }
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
