// R stage: drive the backup page's full-image restore card against the
// emulator: pick image -> info rows -> tick -> start -> stop after the first
// segment -> pick again (resume) -> complete -> final table.  The written
// range is then checked with the emulator-only GET /__emu/mmc-crc.
//   node restore.js <base> <outdir> [lang=en]
// Writes a 40 MiB MBR image: segment 0 = MBR (p1 2048+38912, p2 40960+40960)
// + random, segment 1 = all zero (exercises /restore/zero), segment 2 random.
const path = require('path');
const fs = require('fs');
const crypto = require('crypto');
const pp = require(process.env.PPTR || 'puppeteer-core');

async function launch() {
  let exe = process.env.CHROME, args = ['--no-sandbox'];
  if (!exe) {
    const c = require(process.env.SPARTICUZ || '@sparticuz/chromium');
    exe = await c.executablePath();
    args = c.args;
  }
  return pp.launch({ executablePath: exe, args, headless: true, protocolTimeout: 600000 });
}

function makeImage(file) {
  const MiB = 1048576, img = Buffer.alloc(40 * MiB);
  crypto.randomFillSync(img, 0, 16 * MiB);
  crypto.randomFillSync(img, 32 * MiB, 8 * MiB);
  img.fill(0, 0, 512);
  const ent = (i, type, start, n) => {
    const o = 446 + i * 16;
    img[o + 4] = type;
    img.writeUInt32LE(start, o + 8);
    img.writeUInt32LE(n, o + 12);
  };
  ent(0, 0x83, 2048, 38912);
  ent(1, 0x83, 40960, 40960);
  img[510] = 0x55; img[511] = 0xaa;
  fs.writeFileSync(file, img);
  return img;
}

const STATE = () => {
  const vis = e => !!(e && e.offsetParent !== null);
  const txt = e => (e ? e.textContent.trim().replace(/\s+/g, ' ').slice(0, 600) : null);
  const $ = id => document.getElementById(id);
  const extra = [];
  document.querySelectorAll('.main > *').forEach(c => {
    if (c.id !== 'm' && c.id !== 'version' && c.offsetParent !== null) extra.push(c.id || c.className);
  });
  const sec = $('restore_section');
  const m = $('m');
  return {
    title: txt(sec && sec.querySelector('.backup-progress-title')),
    info: txt($('restore_info')),
    lenMode: $('restore_len_mode') && $('restore_len_mode').value,
    len: $('restore_len') && $('restore_len').value,
    lenHint: txt($('restore_len_hint')),
    startDisabled: $('restore_start') && $('restore_start').disabled,
    percent: $('restore_circle') && $('restore_circle').style.getPropertyValue('--percent'),
    status: txt($('restore_status')),
    insideM: !!(sec && m && m.contains(sec)),
    outsideMain: extra,
  };
};

(async () => {
  const [base, outdir, lang = 'en'] = process.argv.slice(2);
  fs.mkdirSync(outdir, { recursive: true });
  const file = path.join(outdir, 'restore-test.img');
  const img = makeImage(file);
  const b = await launch();
  const p = await b.newPage();
  await p.setViewport({ width: 1280, height: 1000 });
  const reqs = [], errs = [], states = [];
  p.on('request', r => { if (/\/(api|restore)/.test(r.url())) reqs.push(r.method() + ' ' + r.url().replace(base, '').replace(/t=RESTORE-[0-9a-f]+/, 't=TOKEN')); });
  p.on('pageerror', e => errs.push('pageerror: ' + e.message));
  p.on('console', m => { if (m.type() === 'error') errs.push('console: ' + m.text()); });
  p.on('dialog', d => d.accept());
  await p.evaluateOnNewDocument(l => { localStorage.setItem('lang', l); localStorage.setItem('theme', 'light'); }, lang);
  await p.goto(base + '/backup.html', { waitUntil: 'networkidle2', timeout: 30000 });
  let n = 0;
  const snap = async (tag) => {
    const s = await p.evaluate(STATE);
    s.tag = tag;
    states.push(s);
    const sec = await p.$('#restore_section');
    if (sec) await sec.screenshot({ path: path.join(outdir, `${String(++n).padStart(2, '0')}-${tag}.png`) });
    return s;
  };
  const pick = async () => {
    const [fc] = await Promise.all([p.waitForFileChooser(), p.click('#restore_pick')]);
    await fc.accept([file]);
    await p.waitForFunction(() => /MBR|none|GPT|未找到/.test(document.getElementById('restore_info').textContent) &&
      /Segments|分段/.test(document.getElementById('restore_info').textContent), { timeout: 20000 });
  };
  await snap('initial');
  await pick();
  await snap('picked');
  await p.click('#restore_allow');
  await snap('ticked');
  // start, then ask to stop: the in-flight segment completes first
  await p.click('#restore_start');
  await p.waitForFunction(() => /restore\/(segment|zero)|sending|发送|erasing|擦除|reading|读取/.test(document.getElementById('restore_status').textContent), { timeout: 20000 });
  await p.click('#restore_stop');
  await p.waitForFunction(() => /Stopped|已停止|Failed|失败/.test(document.getElementById('restore_status').textContent), { timeout: 120000 });
  await snap('stopped');
  await pick();
  await p.click('#restore_allow');
  await p.click('#restore_start');
  await p.waitForFunction(() => /complete|完成|Failed|失败/.test(document.getElementById('restore_status').textContent), { timeout: 300000 });
  const done = await snap('done');
  await b.close();

  // compare what is on the emulated card (host-build /backup streams a
  // synthetic pattern, so use the emulator-only CRC route)
  const want = require('zlib').crc32(img).toString(16).padStart(8, '0');
  const got = (await (await fetch(base + '/__emu/mmc-crc?lba=0&count=' + img.length / 512)).json()).crc32;
  const st = await (await fetch(base + '/api/storage')).json();
  const out = {
    states, reqs, errs,
    readback: { want, got, equal: want === got },
    storage: st.info && st.info.partitions,
    ok: errs.length === 0 && want === got && /complete|完成/.test(done.status) &&
      /p1.*p2/.test(done.info || '') &&
      states.every(s => s.insideM && s.outsideMain.length === 0) &&
      reqs.some(r => /restore\/zero/.test(r)) && reqs.filter(r => /restore\/plan/.test(r)).length === 2,
  };
  fs.unlinkSync(file);
  console.log(JSON.stringify(out, null, 1));
  process.exit(out.ok ? 0 : 1);
})().catch(e => { console.error(e); process.exit(2); });
