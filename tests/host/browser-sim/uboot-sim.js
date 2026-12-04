// Drive the REAL U-Boot upgrade page (uboot.html) in jsdom against the mock
// device server: not_armed polls -> /result arms -> the page must start the
// write automatically AND post the armed confirm token on every chunk.
// The v26 device retest failed with 127 /uboot/apply posts carrying an EMPTY
// confirm (a stale page); this sim pins the fix: token always non-empty,
// walk completes, page version visible.
const { JSDOM, VirtualConsole } = require('jsdom');

const BASE = 'http://127.0.0.1:8099';
const events = [];
const t0 = Date.now();
const ts = () => ((Date.now() - t0) / 1000).toFixed(2);

const vc = new VirtualConsole();
vc.on('error', (...a) => { const m = a.map(String).join(' '); events.push(`t=${ts()} console.error: ${m}`); console.log('[page-err]', m); });
vc.on('jsdomError', (e) => { events.push(`t=${ts()} jsdomError: ${e.message}`); console.log('[jsdom-err]', e.message); });

(async () => {
  const dom = await JSDOM.fromURL(BASE + '/uboot.html', {
    runScripts: 'dangerously',
    resources: 'usable',
    pretendToBeVisual: true,
    virtualConsole: vc,
    beforeParse(window) {
      const realFetch = globalThis.fetch;
      window.__events = events;
      window.addEventListener('error', (e) => { events.push(`t=${ts()} window.onerror: ${e.message}`); console.log('[onerror]', e.message); });
      window.fetch = function (input, init) {
        const url = typeof input === 'string' ? input : (input && input.url) || String(input);
        const method = (init && init.method) || 'GET';
        events.push(`t=${ts()} FETCH ${method} ${url}`);
        const p = realFetch.call(window, url.startsWith('http') ? url : BASE + url, init);
        return p.then(r => {
          events.push(`t=${ts()} FETCH-RES ${method} ${url} -> ${r.status}`);
          if (r.ok && url.includes('/uboot/')) {
            try {
              const cl = r.clone();
              cl.text().then(t => { events.push(`t=${ts()} BODY ${url} ${t.slice(0, 100)}`); },
                e => events.push(`t=${ts()} BODY-ERR ${url} ${String(e)}`));
            } catch (ce) { events.push(`t=${ts()} CLONE-ERR ${url} ${String(ce)}`); }
          }
          return r;
        }, e => {
          events.push(`t=${ts()} FETCH-ERR ${method} ${url} ${String(e && e.message || e)}`);
          throw e;
        });
      };
    }
  });
  const w = dom.window;
  await new Promise(r => w.addEventListener('load', r));
  console.log('[sim] uboot.html loaded. typeof t =', w.eval('typeof t'));
  events.push(`t=${ts()} page loaded`);

  const sleep = ms => new Promise(r => setTimeout(r, ms));
  // Phase 1: not_armed polling (page polls by itself)
  await sleep(3000);
  // Phase 2: arm the plan the way the device does (POST /result)
  await fetch(BASE + '/result', { method: 'POST', body: 'x' });
  console.log('[sim] *** /result posted (uboot plan armed) ***');
  events.push(`t=${ts()} SIM: /result posted -> armed`);
  // Phase 3: the page must auto-start the walk and finish it
  await sleep(8000);

  // Post-mortem: what did the server actually receive as confirm values?
  const received = await (await fetch(BASE + '/sim/uboot-received')).json();
  const probe = w.eval(`(function(){
    var el = function(id){ return document.getElementById(id); };
    return JSON.stringify({
      panel_display: el('ubootApply') ? el('ubootApply').style.display : 'NO-ELEM',
      planinfo_text: el('ubootPlanInfo') ? el('ubootPlanInfo').textContent.slice(0,90) : 'NO-ELEM',
      status_text: el('ubootStatus') ? el('ubootStatus').textContent.slice(0,90) : 'NO-ELEM',
      bar_circle: el('ubootBarCircle') ? 'YES' : 'NO-ELEM',
      bar_percent: el('ubootBarCircle') ? el('ubootBarCircle').style.getPropertyValue('--percent') : 'NO-ELEM',
      confirm_input: el('ubootConfirm') ? 'PRESENT' : 'removed'
    });
  })()`);
  console.log('[probe]', probe);
  console.log('===== EVENT LOG =====');
  events.forEach(e => console.log(e));

  const applies = events.filter(e => e.includes('FETCH POST /uboot/apply')).length;
  const empty = received.filter(c => c === '' || c === '<missing>').length;
  const wrong = received.filter(c => c !== 'APPLY-4f8abc1d').length;
  const doneSeen = events.some(e => /FETCH-RES POST \/uboot\/apply -> 200/.test(e)) &&
    received.length > 0 && received.length >= 24;
  console.log(`\n===== VERDICT: apply POSTs=${applies} server-received=${received.length} empty=${empty} wrong=${wrong} =====`);
  const ok = applies > 0 && empty === 0 && wrong === 0 && received.length >= 24 &&
    probe.includes('page v26b') && probe.includes('"done"') === false;
  // done status is shown via ubootStatus text; check it separately
  const statusOk = /written and verified|verified/i.test(probe);
  console.log('status text check:', statusOk);
  const pass = applies > 0 && empty === 0 && wrong === 0 && received.length >= 24 &&
    probe.includes('page v26b') && statusOk &&
    probe.includes('"bar_circle":"YES"') && probe.includes('"confirm_input":"removed"');
  console.log(pass ? 'UBOOT-SIM: PASS' : 'UBOOT-SIM: FAIL');
  require('fs').writeFileSync('/home/user/simwork/uboot-sim-events.txt',
    events.join('\n') + '\n' + probe + '\nVERDICT applies=' + applies +
    ' received=' + received.length + ' empty=' + empty + ' wrong=' + wrong +
    ' statusOk=' + statusOk + '\n');
  process.exit(pass ? 0 : 1);
})().catch(e => { console.error('SIM FAILED:', e); process.exit(1); });
