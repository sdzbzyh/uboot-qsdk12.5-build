// Drive the REAL device page (firmware.html + main.js) in jsdom with
// instrumented fetch, replaying the v23 timeline: not_armed polls -> /result
// -> armed -> expect automatic applyChunks -> POST /mmc/apply.
const { JSDOM, VirtualConsole } = require('jsdom');

const BASE = 'http://127.0.0.1:8099';
const events = [];
const t0 = Date.now();
const ts = () => ((Date.now() - t0) / 1000).toFixed(2);

const vc = new VirtualConsole();
vc.on('error', (...a) => { const m = a.map(String).join(' '); events.push(`t=${ts()} console.error: ${m}`); console.log('[page-err]', m); });
vc.on('warn', (...a) => { const m = a.map(String).join(' '); events.push(`t=${ts()} console.warn: ${m}`); console.log('[page-warn]', m); });
vc.on('jsdomError', (e) => { events.push(`t=${ts()} jsdomError: ${e.message}`); console.log('[jsdom-err]', e.message, e.detail && e.detail.message ? '| ' + e.detail.message : ''); });

(async () => {
  const dom = await JSDOM.fromURL(BASE + '/firmware.html', {
    runScripts: 'dangerously',
    resources: 'usable',
    pretendToBeVisual: true,
    virtualConsole: vc,
    beforeParse(window) {
      // Instrument fetch BEFORE page scripts run.
      const realFetch = globalThis.fetch;
      window.__events = events;
      window.addEventListener('error', (e) => { events.push(`t=${ts()} window.onerror: ${e.message} @${e.filename}:${e.lineno}`); console.log('[onerror]', e.message); });
      window.addEventListener('unhandledrejection', (e) => { events.push(`t=${ts()} unhandledRejection: ${e.reason}`); console.log('[unhandled]', String(e.reason && e.reason.message || e.reason)); });
      window.fetch = function (input, init) {
        const url = typeof input === 'string' ? input : (input && input.url) || String(input);
        const method = (init && init.method) || 'GET';
        events.push(`t=${ts()} FETCH ${method} ${url}`);
        console.log('[fetch>', method, url);
        if (!realFetch) throw new Error('no real fetch');
        const p = realFetch.call(window, url.startsWith('http') ? url : BASE + url, init);
        return p.then(r => {
          events.push(`t=${ts()} FETCH-RES ${method} ${url} -> ${r.status} ok=${r.ok}`);
          console.log('[fetch<', method, url, r.status);
          if (r.ok && url.includes('/mmc/')) {
            try {
              const cl = r.clone();
              cl.text().then(t => { console.log('[body<', url, t.slice(0, 120)); events.push(`t=${ts()} BODY ${url} ${t.slice(0, 120)}`); }, e => console.log('[body-E', url, String(e)));
            } catch (ce) { console.log('[clone-E', String(ce)); }
          }
          return r;
        }, e => {
          events.push(`t=${ts()} FETCH-ERR ${method} ${url} ${String(e && e.message || e)}`);
          console.log('[fetch-E', method, url, String(e));
          throw e;
        });
      };
      // Also expose internals for post-mortem
      window.__simT = () => ts();
    }
  });
  const w = dom.window;
  await new Promise(r => w.addEventListener('load', r));
  console.log('[sim] page loaded. typeof t =', w.eval('typeof t'), '| typeof $ =', w.eval('typeof $'));
  events.push(`t=${ts()} page loaded`);

  const sleep = ms => new Promise(r => setTimeout(r, ms));
  // Phase 1: not_armed polling (page polls by itself)
  await sleep(4000);
  // Phase 2: mimic the user flow completing -> POST /result (server arms)
  await fetch(BASE + '/result', { method: 'POST', body: 'x' });
  console.log('[sim] *** /result posted (armed) ***');
  events.push(`t=${ts()} SIM: /result posted -> armed`);
  // Phase 3: watch for automatic applyChunks -> /mmc/apply
  await sleep(10000);

  // Post-mortem probes
  const probe = w.eval(`(function(){
    var el = function(id){ return document.getElementById(id); };
    return JSON.stringify({
      typeof_t: typeof t,
      typeof_APP_STATE: typeof APP_STATE,
      panel_display: el('mmcApply') ? el('mmcApply').style.display : 'NO-ELEM',
      planinfo_text: el('mmcPlanInfo') ? el('mmcPlanInfo').textContent.slice(0,60) : 'NO-ELEM',
      status_text: el('mmcStatus') ? el('mmcStatus').textContent.slice(0,80) : 'NO-ELEM',
      uploadSuccess_display: el('uploadSuccess') ? el('uploadSuccess').style.display : 'NO-ELEM'
    });
  })()`);
  console.log('[probe]', probe);
  console.log('===== EVENT LOG =====');
  events.forEach(e => console.log(e));
  const applied = events.filter(e => e.includes('FETCH POST /mmc/apply')).length;
  console.log(`\n===== VERDICT: /mmc/apply POSTs in simulation: ${applied} =====`);
  require('fs').writeFileSync('/home/user/simwork/events.txt', events.join('\n') + '\n' + probe + '\nVERDICT apply=' + applied + '\n');
  process.exit(0);
})().catch(e => { console.error('SIM FAILED:', e); process.exit(1); });
