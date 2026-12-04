// Page audit: screenshot + console/page errors + failed requests + layout
// probes (content outside the #m card, horizontal overflow, empty visible
// i18n nodes showing raw keys).
//   node shot.js <base-url> <outdir> <lang:en|zh-cn> <page> [<page>...]
// Needs puppeteer-core + a Chromium (CHROME=/path or @sparticuz/chromium).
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
  return pp.launch({ executablePath: exe, args, headless: true });
}

const PROBE = () => {
  const out = { outside: [], overflow: [], rawKeys: [], emptyVisible: [] };
  const vw = document.documentElement.clientWidth;
  const main = document.querySelector('.main');
  const m = document.getElementById('m');
  if (main) {
    for (const ch of main.children) {
      if (ch.id === 'm' || ch.id === 'version') continue;
      const st = getComputedStyle(ch);
      if (st.display !== 'none') out.outside.push((ch.id || ch.className || ch.tagName) + ' (child of .main, outside #m card)');
    }
  }
  const card = m ? m.getBoundingClientRect() : null;
  document.querySelectorAll('#m *').forEach(el => {
    const st = getComputedStyle(el);
    if (st.display === 'none' || st.visibility === 'hidden') return;
    const r = el.getBoundingClientRect();
    if (!r.width && !r.height) return;
    if (card && (r.right > card.right + 2 || r.left < card.left - 2) && el.offsetParent)
      out.overflow.push(`${el.tagName}#${el.id}.${el.className} r=[${r.left|0},${r.right|0}] card=[${card.left|0},${card.right|0}]`);
    if (r.right > vw + 2) out.overflow.push(`${el.tagName}#${el.id} past viewport (${r.right|0}>${vw})`);
    if (el.children.length === 0) {
      const tx = (el.textContent || '').trim();
      if (/^[a-z_]+(\.[a-z0-9_]+){1,}$/.test(tx)) out.rawKeys.push(`${el.tagName}#${el.id}: ${tx}`);
    }
  });
  return out;
};

(async () => {
  const [base, outdir, lang, ...pages] = process.argv.slice(2);
  fs.mkdirSync(outdir, { recursive: true });
  const b = await launch();
  const report = {};
  for (const pg of pages) {
    const p = await b.newPage();
    await p.setViewport({ width: 1280, height: 900 });
    const log = [];
    p.on('console', m => { if (['error', 'warning'].includes(m.type())) log.push('console.' + m.type() + ': ' + m.text()); });
    p.on('pageerror', e => log.push('pageerror: ' + e.message));
    p.on('response', r => { if (r.status() >= 400) log.push(`HTTP ${r.status()} ${r.request().method()} ${r.url()}`); });
    p.on('requestfailed', r => log.push(`FAILED ${r.request ? '' : ''}${r.method()} ${r.url()} ${r.failure() && r.failure().errorText}`));
    await p.evaluateOnNewDocument(l => { localStorage.setItem('lang', l); localStorage.setItem('theme', 'light'); }, lang);
    const url = base + (pg.startsWith('/') ? pg : '/' + pg);
    try { await p.goto(url, { waitUntil: 'networkidle0', timeout: 20000 }); } catch (e) { log.push('goto: ' + e.message); }
    await new Promise(r => setTimeout(r, 1500));
    const probe = await p.evaluate(PROBE);
    const name = pg.replace(/[\/.]/g, '_').replace(/^_/, '') || 'index';
    await p.screenshot({ path: path.join(outdir, name + '.png'), fullPage: true });
    report[pg] = { log, ...probe };
    await p.close();
  }
  await b.close();
  console.log(JSON.stringify(report, null, 1));
})().catch(e => { console.error(e); process.exit(1); });
