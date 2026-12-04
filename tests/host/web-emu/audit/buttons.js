// Click every visible button on each page (fresh load per button) and
// report what it did: requests issued, dialogs, errors, #m text change.
// A button with no request, no dialog and no DOM change is "dead".
//   node buttons.js <base> <lang> <pages...>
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

const SKIP = /reboot|重启/i;

(async () => {
  const [base, lang, ...pages] = process.argv.slice(2);
  const b = await launch();
  const out = {};
  for (const page of pages) {
    const p = await b.newPage();
    await p.setViewport({ width: 1280, height: 900 });
    await p.evaluateOnNewDocument(l => { localStorage.setItem('lang', l); localStorage.setItem('theme', 'light'); }, lang);
    let log = [];
    p.on('request', r => { const u = r.url().replace(base, ''); if (!/\.(css|js|html)$|^data:|^\/$/.test(u)) log.push(r.method() + ' ' + u); });
    p.on('dialog', async d => { log.push('dialog(' + d.type() + '): ' + d.message().slice(0, 80)); try { if (d.type() === 'prompt') await d.accept('test_var'); else if (process.env.ACCEPT) await d.accept(); else await d.dismiss(); } catch (e) {} });
    p.on('pageerror', e => log.push('PAGEERROR ' + e.message));
    p.on('console', m => { if (m.type() === 'error') log.push('CONSOLE ' + m.text().slice(0, 120)); });
    const load = async () => { await p.goto(base + page, { waitUntil: 'domcontentloaded' }); await new Promise(r => setTimeout(r, 1500)); };
    await load();
    const btns = await p.evaluate(() => [...document.querySelectorAll('#m button, #m .button, #m select')]
      .filter(e => e.offsetParent !== null).map((e, i) => ({ i, tag: e.tagName, id: e.id, txt: (e.textContent || '').trim().slice(0, 30) })));
    out[page] = [];
    for (const bt of btns) {
      if (SKIP.test(bt.txt) || SKIP.test(bt.id)) { out[page].push({ ...bt, skipped: true }); continue; }
      await load();
      log = [];
      const before = await p.evaluate(() => document.getElementById('m').innerText);
      await p.evaluate((i) => {
        const e = [...document.querySelectorAll('#m button, #m .button, #m select')].filter(e => e.offsetParent !== null)[i];
        if (!e) return;
        if (e.tagName === 'SELECT') { e.selectedIndex = (e.selectedIndex + 1) % e.options.length; e.dispatchEvent(new Event('change', { bubbles: true })); }
        else e.click();
      }, bt.i);
      await new Promise(r => setTimeout(r, 1500));
      const after = await p.evaluate(() => document.getElementById('m').innerText);
      const modal = await p.evaluate(() => [...document.querySelectorAll('.modal, .dialog, [class*=modal]')].filter(e => e.offsetParent !== null).map(e => e.className).join(','));
      const res = { ...bt, did: log.filter(l => !/syslog\/poll/.test(l)), domChanged: before !== after, modal };
      res.dead = !res.did.length && !res.domChanged && !modal;
      out[page].push(res);
    }
    await p.close();
  }
  await b.close();
  for (const [pg, list] of Object.entries(out)) {
    console.log('== ' + pg);
    for (const r of list) console.log((r.dead ? ' DEAD ' : r.skipped ? ' skip ' : '  ok  ') + `${r.tag}#${r.id} "${r.txt}"` + (r.skipped ? '' : ` dom=${r.domChanged} modal=${r.modal || '-'} :: ${r.did.join(' | ')}`));
  }
})().catch(e => { console.error(e); process.exit(1); });
