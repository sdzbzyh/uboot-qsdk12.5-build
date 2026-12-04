// Diagnose WHEN the mmcApply node exists/disappears in jsdom.
const { JSDOM, VirtualConsole } = require('jsdom');
const BASE = 'http://127.0.0.1:8099';

(async () => {
  const vc = new VirtualConsole();
  vc.on('jsdomError', e => console.log('[jsdom-err]', e.message));
  const dom = await JSDOM.fromURL(BASE + '/firmware.html', {
    runScripts: 'dangerously', resources: 'usable', pretendToBeVisual: true, virtualConsole: vc,
    beforeParse(window) {
      const realFetch = globalThis.fetch;
      window.fetch = function (input, init) {
        const url = typeof input === 'string' ? input : (input && input.url) || String(input);
        return realFetch.call(window, url.startsWith('http') ? url : BASE + url, init);
      };
    }
  });
  const w = dom.window;
  await new Promise(r => w.addEventListener('load', r));
  const snap = (tag) => {
    const d = w.eval(`(function(){
      var el=function(id){return document.getElementById(id)};
      return [
        'page=' + (typeof APP_STATE !== 'undefined' ? APP_STATE.page : 'noAPPSTATE'),
        'appInitRan=' + (typeof unifiedUploadManager !== 'undefined' && unifiedUploadManager !== null),
        'mmcApply=' + (el('mmcApply') ? 'YES' : 'no'),
        'upload-container=' + (el('upload-container') ? 'YES' : 'no'),
        'uploadArea=' + (el('uploadArea') ? 'YES' : 'no'),
        'bodyChildren=' + document.body.children.length
      ].join(' ');
    })()`);
    console.log(`[${((Date.now()-T0)/1000).toFixed(2)}s] ${tag}: ${d}`);
  };
  const T0 = Date.now();
  snap('after load');
  await new Promise(r => setTimeout(r, 1000)); snap('t+1s');
  await new Promise(r => setTimeout(r, 1000)); snap('t+2s');
  await fetch(BASE + '/result', { method: 'POST', body: 'x' });
  console.log('[sim] armed');
  await new Promise(r => setTimeout(r, 2000)); snap('t+2s after armed');
  await new Promise(r => setTimeout(r, 3000)); snap('t+5s after armed');
  process.exit(0);
})().catch(e => { console.error('FAILED', e); process.exit(1); });
