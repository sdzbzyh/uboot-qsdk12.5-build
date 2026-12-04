// P3: drive the firmware page's install options against the emulator:
// upload -> install options -> repartition (plan, compare, confirm,
// apply) -> target follows the new partition -> Update -> done state
// with the bootcmd outcome.  Screenshots every stage; prints JSON.
//   node repart.js <base> <file> <outdir> [lang=en] [region=1] [sizes=1024,] [action=continue]
// sizes: comma list, an empty item = "rest of the disk".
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
  const vis = e => !!(e && e.offsetParent !== null);
  const txt = e => (e ? e.textContent.trim().replace(/\s+/g, ' ').slice(0, 400) : null);
  const $ = id => document.getElementById(id);
  const extra = [];
  document.querySelectorAll('.main > *').forEach(c => {
    if (c.id !== 'm' && c.id !== 'version' && c.offsetParent !== null) extra.push(c.id || c.className);
  });
  // every visible P3 element must sit inside the upload card
  const card = document.querySelector('.upload-card');
  const outside = [...document.querySelectorAll('#pa220Install *')].filter(e => vis(e) && card && !card.contains(e)).length;
  const sel = $('pa220Target');
  return {
    title: txt($('title')),
    visible: ['uploadSelector', 'uploadProgress', 'uploadSuccess', 'resultSuccess', 'loadingSpinner', 'errorArea'].filter(id => vis($(id))),
    target: sel ? { value: sel.value, options: [...sel.options].map(o => (o.disabled ? '-' : '') + o.textContent) } : null,
    targetHint: txt($('pa220TargetHint')),
    bootHint: txt($('pa220BootHint')),
    rpStatus: txt($('pa220RpStatus')),
    planOut: vis($('pa220PlanOut')) ? txt($('pa220PlanOut')) : null,
    resultInfo: vis($('resultSuccess')) ? txt($('result-success-info')) : null,
    error: vis($('errorArea')) ? txt($('error-info')) : null,
    outsideMain: extra, outsideCard: outside,
  };
};

(async () => {
  const [base, file, outdir, lang = 'en', region = '1', sizes = '1024,', action = 'continue'] = process.argv.slice(2);
  fs.mkdirSync(outdir, { recursive: true });
  const b = await launch();
  const p = await b.newPage();
  await p.setViewport({ width: 1280, height: 900 });
  const reqs = [], errs = [], states = [];
  p.on('request', r => { if (/\/(api|repart|result|mmc|upload)/.test(r.url())) reqs.push(r.method() + ' ' + r.url().replace(base, '')); });
  p.on('pageerror', e => errs.push('pageerror: ' + e.message));
  p.on('console', m => { if (m.type() === 'error') errs.push('console: ' + m.text()); });
  p.on('dialog', d => d.accept());
  await p.evaluateOnNewDocument(l => { localStorage.setItem('lang', l); localStorage.setItem('theme', 'light'); }, lang);
  await p.goto(base + '/firmware.html', { waitUntil: 'networkidle2', timeout: 30000 });
  let n = 0;
  const snap = async (label, scrollId) => {
    if (scrollId)
      await p.evaluate(id => { const e = document.getElementById(id); if (e) e.scrollIntoView({ block: 'start' }); }, scrollId);
    const s = await p.evaluate(STATE);
    s.label = label;
    states.push(s);
    await p.screenshot({ path: path.join(outdir, String(n++).padStart(2, '0') + '-' + label + '.png'), fullPage: true });
  };
  const wait = (fn, ms = 600000, arg) => p.waitForFunction(fn, { timeout: ms, polling: 200 }, arg);

  const input = await p.$('#fileInput');
  await input.uploadFile(file);
  await p.click('#uploadBtn');
  await wait(() => { const e = document.getElementById('pa220Target'); return e && e.options.length && !/^$/.test(e.value); });
  await snap('options');

  await p.click('#pa220RpToggle');
  await p.select('#pa220Region', region);
  const list = sizes.split(',');
  for (let i = 1; i < list.length; i++) await p.click('#pa220Add');
  await p.evaluate(l => {
    document.querySelectorAll('.pa220-row .pa220-size').forEach((e, i) => { e.value = l[i] || ''; });
  }, list);
  if (region === '3') await p.click('#pa220AllowP2');
  await snap('repart-form');
  await p.click('#pa220Plan');
  await wait(() => document.getElementById('pa220Apply') || /Failed|失败/.test(document.getElementById('pa220RpStatus').textContent), 30000);
  await snap('plan', 'pa220PlanOut');
  if (await p.$('#pa220Apply')) {
    await p.click('#pa220Ack');
    await p.click('#pa220Apply');
    await wait(() => /verified|校验通过|Failed|失败/.test(document.getElementById('pa220RpStatus').textContent), 30000);
    await snap('applied');
  }
  if (action !== 'none') {
    await p.click(action === 'reboot' ? '#updateRebootBtn' : '#continueBtn');
    await wait(() => ['resultSuccess', 'errorArea', 'loadingSpinner'].some(id => {
      const e = document.getElementById(id); return e && e.offsetParent !== null && (id !== 'loadingSpinner' || /COMPLETED|完成/.test(document.getElementById('title').textContent));
    }));
    await snap('done');
  }
  const storage = await p.evaluate(() => fetch('/api/storage', { cache: 'no-store' }).then(r => r.json()));
  console.log(JSON.stringify({ reqs, errs, states, storage: storage.info && storage.info.partitions.map(x => 'p' + x.index + ':' + x.start_lba + '+' + x.sectors) }, null, 1));
  await b.close();
})().catch(e => { console.error(e); process.exit(1); });
