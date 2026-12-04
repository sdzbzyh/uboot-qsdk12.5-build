// Drive an upload page through the full uBootKit flow against the
// emulator and screenshot every stage.
//   node flow.js <base> <page> <file> <continue|reboot|none> <outdir> [lang=en]
// Prints the request sequence and the visible state (title/hint/areas)
// at each stage as JSON.
const path = require('path');
const fs = require('fs');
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

const STATE = () => {
  const vis = id => { const e = document.getElementById(id); return !!(e && e.offsetParent !== null); };
  const txt = id => { const e = document.getElementById(id); return e ? e.textContent.trim().replace(/\s+/g, ' ').slice(0, 300) : null; };
  const areas = ['uploadSelector', 'uploadProgress', 'uploadSuccess', 'resultSuccess', 'loadingSpinner', 'errorArea'];
  const extra = [];
  document.querySelectorAll('.main > *').forEach(c => { if (c.id !== 'm' && c.id !== 'version' && c.offsetParent !== null) extra.push(c.id || c.className); });
  const circles = [...document.querySelectorAll('.bar-circle')].filter(e => e.offsetParent !== null)
    .map(e => (e.id || '?') + '=' + getComputedStyle(e).getPropertyValue('--percent').trim());
  return {
    title: txt('title'), hint: txt('hint'),
    visible: areas.filter(vis),
    progressStatus: vis('uploadProgress') ? txt('progressStatus') : undefined,
    resultInfo: vis('resultSuccess') ? txt('result-success-info') : undefined,
    error: vis('errorArea') ? txt('error-info') : undefined,
    circles, outsideCard: extra,
    buttons: [...document.querySelectorAll('#m button')].filter(b => b.offsetParent !== null).map(b => b.id + ':' + b.textContent.trim()),
  };
};

(async () => {
  const [base, page, file, action, outdir, lang = 'en'] = process.argv.slice(2);
  fs.mkdirSync(outdir, { recursive: true });
  const b = await launch();
  const p = await b.newPage();
  await p.setViewport({ width: 1280, height: 900 });
  const reqs = [], errs = [];
  const T0 = Date.now();
  const ts = () => ((Date.now() - T0) / 1000).toFixed(1);
  p.on('request', r => { if (!/\.(css|js|html)$/.test(r.url()) && !r.url().endsWith('/')) reqs.push(ts() + ' ' + r.method() + ' ' + r.url().replace(base, '')); });
  p.on('pageerror', e => errs.push('pageerror: ' + e.message));
  p.on('console', m => { if (m.type() === 'error') errs.push('console: ' + m.text()); });
  await p.evaluateOnNewDocument(l => { localStorage.setItem('lang', l); localStorage.setItem('theme', 'light'); }, lang);
  await p.goto(base + page, { waitUntil: 'networkidle2', timeout: 30000 });
  const states = [];
  let n = 0;
  const snap = async label => {
    const s = await p.evaluate(STATE);
    s.t = ts(); s.label = label;
    states.push(s);
    await p.screenshot({ path: path.join(outdir, String(n++).padStart(2, '0') + '-' + label + '.png'), fullPage: true });
  };
  await snap('loaded');
  if (file) {
    const input = await p.$('#fileInput');
    await input.uploadFile(file);
    await snap('selected');
    await p.click('#uploadBtn');
    await new Promise(r => setTimeout(r, 300));
    await snap('uploading');
    await p.waitForFunction(() => ['uploadSuccess', 'errorArea'].some(id => { const e = document.getElementById(id); return e && e.offsetParent !== null; }), { timeout: 600000 });
    await snap('uploaded');
    if (action === 'continue' || action === 'reboot') {
      await p.click(action === 'reboot' ? '#updateRebootBtn' : '#continueBtn');
      let last = '', lastChange = Date.now();
      for (let i = 0; i < 600; i++) {
        await new Promise(r => setTimeout(r, i < 10 ? 300 : 1000));
        const s = JSON.stringify(await p.evaluate(STATE));
        if (s !== last) { await snap('after-' + i); last = s; lastChange = Date.now(); }
        if (Date.now() - lastChange > 15000) { await snap('final'); break; }
      }
    }
  }
  await b.close();
  const comp = [];
  for (const r of reqs) { const k = r.replace(/^\S+ /, ''); const l = comp[comp.length - 1]; if (l && l.k === k) l.n++; else comp.push({ k, n: 1, t: r.split(' ')[0] }); }
  console.log(JSON.stringify({ states, requests: comp.map(c => `${c.t} ${c.k}${c.n > 1 ? ' x' + c.n : ''}`), errs }, null, 1));
})().catch(e => { console.error(e); process.exit(1); });
