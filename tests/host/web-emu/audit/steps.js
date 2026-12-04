// Scripted multi-step interactions; prints requests + visible result per step.
//   node steps.js <base> <lang> <scenario...>
// Scenarios: env-edit env-add env-delete mac-save webterm-help sidebar-reboot
//            initramfs-boot:<file>
const pp = require(process.env.PPTR || 'puppeteer-core');
const sleep = ms => new Promise(r => setTimeout(r, ms));

async function launch() {
  let exe = process.env.CHROME, args = ['--no-sandbox'];
  if (!exe) {
    const c = require(process.env.SPARTICUZ || '@sparticuz/chromium');
    exe = await c.executablePath();
    args = c.args;
  }
  return pp.launch({ executablePath: exe, args, headless: true });
}

const clickText = (p, sel, re) => p.evaluate((sel, src) => {
  const re = new RegExp(src, 'i');
  const e = [...document.querySelectorAll(sel)].find(e => e.offsetParent !== null && re.test(e.textContent.trim()));
  if (e) e.click();
  return !!e;
}, sel, re.source);

const SCEN = {
  async 'env-edit'(p) {
    await p.goto(B + '/env.html'); await sleep(1500);
    await clickText(p, '#m button', /^edit$|^编辑$/);
    await sleep(500);
    await p.evaluate(() => { const v = document.querySelector('.env-row.editing .env-value-input'); v.value = 'edited_value'; v.dispatchEvent(new Event('input', { bubbles: true })); });
    const ok = await p.evaluate(() => { const b = [...document.querySelectorAll('.env-row.editing button')].find(b => b.offsetParent !== null && /save|保存/i.test(b.textContent)); if (b) b.click(); return !!b; });
    await sleep(1500);
    return { saveClicked: ok, shown: await p.evaluate(() => /edited_value/.test([...document.querySelectorAll('.env-value-input')].map(i => i.value).join(' '))) };
  },
  async 'env-add'(p) {
    await p.goto(B + '/env.html'); await sleep(1500);
    await clickText(p, '#m button', /^add$|^添加$|^新增$/);
    await sleep(500);
    await p.evaluate(() => { const r = document.querySelector('.env-row.editing'); r.querySelector('.env-name-input').value = 'dnsip'; r.querySelector('.env-value-input').value = '9.9.9.9'; });
    const ok = await p.evaluate(() => { const b = [...document.querySelectorAll('.env-row.editing button')].find(b => b.offsetParent !== null && /save|保存/i.test(b.textContent)); if (b) b.click(); return !!b; });
    await sleep(1500);
    return { saveClicked: ok, hasVal: await p.evaluate(() => /9\.9\.9\.9/.test([...document.querySelectorAll('.env-value-input')].map(i => i.value).join(' '))) };
  },
  async 'env-delete'(p) {
    await p.goto(B + '/env.html'); await sleep(1500);
    await clickText(p, '#m button', /^delete$|^删除$/);
    await sleep(1500);
    return {};
  },
  async 'mac-save'(p) {
    await p.goto(B + '/mac.html'); await sleep(1500);
    await p.click('#mac_modify_btn'); await sleep(300);
    await p.evaluate(() => { const i = [...document.querySelectorAll('#m input')].filter(e => e.offsetParent !== null && !e.disabled && !e.readOnly); if (i[5]) { i[5].value = '11'; i[5].dispatchEvent(new Event('input', { bubbles: true })); } });
    await p.click('#mac_save_btn'); await sleep(2000);
    return { status: await p.evaluate(() => document.getElementById('m').innerText.split('\n').slice(0, 4).join(' / ')) };
  },
  async 'webterm-help'(p) {
    await p.goto(B + '/webterm.html'); await sleep(1500);
    await p.evaluate(() => { const i = [...document.querySelectorAll('#m input, #m textarea')].find(e => e.offsetParent !== null); if (i) { i.value = 'version'; i.dispatchEvent(new Event('input', { bubbles: true })); } });
    await clickText(p, '#m button', /^send$|^发送$/); await sleep(2000);
    return { tail: await p.evaluate(() => document.getElementById('m').innerText.slice(-300)) };
  },
  async 'sidebar-reboot'(p) {
    await p.goto(B + '/index.html'); await sleep(1500);
    await clickText(p, '#sidebar a, #sidebar .nav-item, #sidebar *', /^reboot$|^重启$/);
    await sleep(2500);
    return { url: p.url(), title: await p.evaluate(() => (document.getElementById('title') || {}).textContent) };
  },
  async 'initramfs-boot'(p, file) {
    await p.goto(B + '/initramfs.html'); await sleep(1500);
    const input = await p.$('#fileInput'); await input.uploadFile(file);
    await p.click('#uploadBtn');
    await p.waitForFunction(() => ['uploadSuccess', 'errorArea'].some(id => { const e = document.getElementById(id); return e && e.offsetParent !== null; }), { timeout: 300000 });
    const s1 = await p.evaluate(() => [...document.querySelectorAll('#m button')].filter(b => b.offsetParent !== null).map(b => b.id + ':' + b.textContent.trim()));
    await p.click('#continueBtn'); await sleep(4000);
    return { buttons: s1, title: await p.evaluate(() => document.getElementById('title').textContent), hint: await p.evaluate(() => document.getElementById('hint').textContent),
             vis: await p.evaluate(() => ['uploadSuccess', 'resultSuccess', 'loadingSpinner', 'errorArea'].filter(id => { const e = document.getElementById(id); return e && e.offsetParent !== null; })) };
  },
};

let B;
(async () => {
  const [base, lang, ...sc] = process.argv.slice(2);
  B = base;
  const b = await launch();
  for (const s of sc) {
    const [name, arg] = s.split(':');
    const p = await b.newPage();
    await p.setViewport({ width: 1280, height: 900 });
    await p.evaluateOnNewDocument(l => { localStorage.setItem('lang', l); localStorage.setItem('theme', 'light'); }, lang);
    const log = [];
    p.on('request', r => { const u = r.url().replace(base, ''); if (!/\.(css|js|html)$|^data:|^\/$|syslog\/poll|sysinfo|version/.test(u)) log.push(r.method() + ' ' + u); });
    p.on('response', r => { if (r.status() >= 400) log.push('HTTP ' + r.status() + ' ' + r.url().replace(base, '')); });
    p.on('dialog', async d => { log.push('dialog: ' + d.message().slice(0, 60).replace(/\n/g, ' ')); await d.accept(d.type() === 'prompt' ? 'x' : undefined); });
    p.on('pageerror', e => log.push('PAGEERROR ' + e.message));
    p.on('console', m => { if (m.type() === 'error') log.push('CONSOLE ' + m.text().slice(0, 120)); });
    let r;
    try { r = await SCEN[name](p, arg); } catch (e) { r = { error: String(e) }; }
    await p.screenshot({ path: `/tmp/step-${name}.png` });
    console.log('== ' + name, JSON.stringify(r), '\n   ' + log.join('\n   '));
    await p.close();
  }
  await b.close();
})().catch(e => { console.error(e); process.exit(1); });
