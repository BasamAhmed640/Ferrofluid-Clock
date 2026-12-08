/* Ferrofluid Desk Clock — scrolling story runtime */
(() => {
  'use strict';
  const $ = (s, r = document) => r.querySelector(s);
  const $$ = (s, r = document) => [...r.querySelectorAll(s)];
  const NS = 'http://www.w3.org/2000/svg';
  const reduced = matchMedia('(prefers-reduced-motion: reduce)').matches;

  function el(tag, attrs = {}, parent) {
    const e = document.createElementNS(NS, tag);
    for (const k in attrs) e.setAttribute(k, attrs[k]);
    if (parent) parent.appendChild(e);
    return e;
  }
  const txt = (parent, x, y, s, attrs = {}) => { const t = el('text', { x, y, ...attrs }, parent); t.textContent = s; return t; };

  /* ------------------------------------------------------------------ */
  /* Ferrofluid digits                                                   */
  /* ------------------------------------------------------------------ */
  // Firmware font (pwm_composer.cpp): bit 0 = A ... bit 6 = G, bit 7 = lift (QH)
  const FONT = [0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f];
  const KEYS = 'abcdefg';
  // strokes in a 120 x 222 cell; each starts where the fluid enters the segment
  const STROKES = {
    a: [[60, 12, 24, 12], [60, 12, 96, 12]],
    b: [[108, 100, 108, 24]],
    c: [[108, 198, 108, 122]],
    d: [[60, 210, 24, 210], [60, 210, 96, 210]],
    e: [[12, 198, 12, 122]],
    f: [[12, 100, 12, 24]],
    g: [[60, 111, 24, 111], [60, 111, 96, 111]],
  };
  const DRAIN = { a: 0, b: 1, f: 1, g: 2, c: 3, e: 3, d: 4 }; // top-down
  const FILL = { d: 0, c: 1, e: 1, g: 2, b: 3, f: 3, a: 4 };  // bottom-up

  function ferroDefs(svg, id, w, h) {
    const defs = el('defs', {}, svg);
    const f = el('filter', { id, filterUnits: 'userSpaceOnUse', x: -60, y: -60, width: w + 120, height: h + 120, 'color-interpolation-filters': 'sRGB' }, defs);
    el('feGaussianBlur', { in: 'SourceGraphic', stdDeviation: 5, result: 'blur' }, f);
    el('feColorMatrix', { in: 'blur', type: 'matrix', values: '1 0 0 0 0  0 1 0 0 0  0 0 1 0 0  0 0 0 26 -11', result: 'goo' }, f);
    el('feGaussianBlur', { in: 'goo', stdDeviation: 3.2, result: 'soft' }, f);
    const spec = el('feSpecularLighting', { in: 'soft', surfaceScale: 4, specularConstant: 0.62, specularExponent: 26, 'lighting-color': '#ffffff', result: 'spec' }, f);
    el('fePointLight', { x: w * 0.25, y: -h * 0.5, z: 240 }, spec);
    el('feComposite', { in: 'spec', in2: 'goo', operator: 'in', result: 'sheen' }, f);
    const m = el('feMerge', {}, f);
    el('feMergeNode', { in: 'goo' }, m);
    el('feMergeNode', { in: 'sheen' }, m);
    const g = el('radialGradient', { id: id + '-stud', cx: '38%', cy: '32%', r: '70%' }, defs);
    el('stop', { offset: '0', 'stop-color': '#ffffff' }, g);
    el('stop', { offset: '.45', 'stop-color': '#b9bdc3' }, g);
    el('stop', { offset: '1', 'stop-color': '#5d6168' }, g);
    return el('g', { filter: `url(#${id})` }, svg);
  }

  function makeDigit(parent, x, y, s, only = KEYS) {
    const g = el('g', { transform: `translate(${x} ${y}) scale(${s})` }, parent);
    const segs = {};
    for (const k of only) {
      segs[k] = STROKES[k].map(([x1, y1, x2, y2]) =>
        el('path', { d: `M${x1} ${y1} L${x2} ${y2}`, pathLength: 1, class: 'seg off', 'stroke-width': 20, 'stroke-dasharray': '1 1' }, g));
    }
    let mask = 0;
    const put = (k, on, dl, dur) => {
      if (!segs[k]) return;
      for (const p of segs[k]) {
        p.style.setProperty('--dl', `${Math.round(dl)}ms`);
        p.style.setProperty('--dur', `${Math.round(dur)}ms`);
        p.classList.toggle('on', on);
        p.classList.toggle('off', !on);
      }
    };
    const api = {
      get mask() { return mask; },
      drain(keys, { step = 60, dur = 420, delay = 0 } = {}) {
        let end = delay;
        for (const k of keys) {
          const dl = delay + DRAIN[k] * step;
          put(k, false, dl, dur);
          end = Math.max(end, dl + dur);
          mask &= ~(1 << KEYS.indexOf(k));
        }
        return end;
      },
      fill(keys, { step = 100, dur = 460, delay = 0 } = {}) {
        let end = delay;
        for (const k of keys) {
          const dl = delay + FILL[k] * step;
          put(k, true, dl, dur);
          end = Math.max(end, dl + dur);
          mask |= 1 << KEYS.indexOf(k);
        }
        return end;
      },
      set(m, opt = {}) {
        m &= 0x7f;
        const outs = [], ins = [];
        KEYS.split('').forEach((k, i) => {
          if (!segs[k]) return;
          const was = (mask >> i) & 1, now = (m >> i) & 1;
          if (was && !now) outs.push(k);
          if (!was && now) ins.push(k);
        });
        if (opt.instant || reduced) {
          outs.forEach((k) => put(k, false, 0, 1));
          ins.forEach((k) => put(k, true, 0, 1));
          mask = m;
          return 0;
        }
        const d0 = opt.delay || 0;
        const endDrain = outs.length ? api.drain(outs, { step: opt.stepDrain ?? 60, dur: opt.durDrain ?? 380, delay: d0 }) : d0;
        const start = outs.length ? endDrain - (opt.overlap ?? 120) : d0;
        const end = ins.length ? api.fill(ins, { step: opt.stepFill ?? 100, dur: opt.durFill ?? 460, delay: start }) : endDrain;
        mask = m;
        return end;
      },
    };
    return api;
  }

  function maskForDigit(v, only) {
    if (v == null) return 0;
    let m = FONT[v];
    if (only !== KEYS) KEYS.split('').forEach((k, i) => { if (!only.includes(k)) m &= ~(1 << i); });
    return m;
  }

  function timeDigits(d = new Date()) {
    let h = d.getHours() % 12;
    if (h === 0) h = 12;
    const m = d.getMinutes();
    return [h >= 10 ? 1 : null, h % 10, Math.floor(m / 10), m % 10];
  }

  // four ferrofluid digits + metal colon studs, in a 740 x 300 box
  function makeClock(svg, id) {
    const fluid = ferroDefs(svg, id, 740, 300);
    const only = ['bc', KEYS, KEYS, KEYS];
    const cells = [20, 175, 445, 600].map((x, i) => makeDigit(fluid, x, 39, 1, only[i]));
    for (const cy of [117, 183]) el('circle', { cx: 370, cy, r: 13, fill: `url(#${id}-stud)`, stroke: '#4a4d52', 'stroke-width': 1, class: 'stud' }, svg);
    let shown = [undefined, undefined, undefined, undefined];
    function show(digits, { from = 0 } = {}) {
      let k = 0;
      digits.forEach((v, i) => {
        if (v === shown[i]) return;
        shown[i] = v;
        cells[i].set(maskForDigit(v, only[i]), { delay: from + k++ * 650, stepDrain: 70, durDrain: 460, stepFill: 120, durFill: 520 });
      });
    }
    function replay() {
      cells.forEach((c) => c.set(0, { instant: true }));
      shown = [undefined, undefined, undefined, undefined];
      setTimeout(() => show(timeDigits(), { from: 200 }), 60);
    }
    return { show, replay };
  }

  /* ------------------------------------------------------------------ */
  /* Shared helpers                                                      */
  /* ------------------------------------------------------------------ */
  function fillBars(scope, delay = 250) {
    $$('.progress .fill', scope).forEach((f) => {
      f.style.transition = 'none';
      f.style.width = '0';
      void f.offsetWidth;
      f.style.transition = '';
      setTimeout(() => { f.style.width = (f.dataset.w || 0) + '%'; }, delay);
    });
  }
  const fmtNum = (v, dec = 0) => v.toLocaleString('en-US', { minimumFractionDigits: dec, maximumFractionDigits: dec });
  function countUp(node, to, { decimals = 0, ms = 900, prefix = '' } = {}) {
    if (reduced) { node.textContent = prefix + fmtNum(to, decimals); return; }
    const t0 = Date.now();
    const tick = () => {
      const p = Math.min(1, (Date.now() - t0) / ms);
      node.textContent = prefix + fmtNum(to * (1 - Math.pow(1 - p, 3)), decimals);
      if (p < 1) setTimeout(tick, 30);
    };
    tick();
  }
  function subSwitch(scene, name) { $$('.sub', scene).forEach((s) => s.classList.toggle('on', s.dataset.sub === name)); }

  /* ------------------------------------------------------------------ */
  /* Hero                                                                */
  /* ------------------------------------------------------------------ */
  const heroClock = makeClock($('#heroClock'), 'gooHero');
  heroClock.replay();

  /* ------------------------------------------------------------------ */
  /* Monitor scenes                                                      */
  /* ------------------------------------------------------------------ */
  const scenes = {};

  /* ---- one big digit + coil duty meters ---- */
  scenes.digit = (() => {
    const svg = $('#sDigit');
    const X = 46, Y = 28, S = 1.5;
    const shoes = el('g', { transform: `translate(${X} ${Y}) scale(${S})` }, svg);
    for (const k of KEYS) for (const [x1, y1, x2, y2] of STROKES[k]) el('path', { d: `M${x1} ${y1} L${x2} ${y2}`, class: 'shoe', 'stroke-width': 22 }, shoes);
    el('line', { x1: 24, x2: 248, y1: 380, y2: 380, stroke: '#c9c6bf', 'stroke-width': 2, 'stroke-dasharray': '6 5' }, svg);
    txt(svg, 248, 372, 'bezel', { 'text-anchor': 'end', 'font-size': 11, fill: '#9a968c', 'font-family': 'Tahoma, sans-serif' });
    const fluid = ferroDefs(svg, 'gooDigit', 520, 440);
    const d = makeDigit(fluid, X, Y, S);
    el('ellipse', { cx: 136, cy: 410, rx: 84, ry: 13, fill: '#0c0c0c' }, fluid);
    const drop = el('circle', { cx: 136, cy: 410, r: 15, fill: '#0c0c0c', class: 'drop' }, fluid);

    const mx0 = 268, mw = 24, mg = 7, my0 = 74, mh = 270;
    txt(svg, mx0, 40, 'COIL DUTY %', { class: 'meter-key', 'font-size': 12, 'letter-spacing': 1.5 });
    const meters = {};
    'abcdefgL'.split('').forEach((k, i) => {
      const x = mx0 + i * (mw + mg);
      el('rect', { x, y: my0, width: mw, height: mh, class: 'meter-bg' }, svg);
      const lvl = el('rect', { x: x + 3, y: my0 + 3, width: mw - 6, height: mh - 6, fill: k === 'L' ? '#e5801f' : '#0a246a', class: 'meter-lvl' }, svg);
      const val = txt(svg, x + mw / 2, my0 - 8, '0', { 'text-anchor': 'middle', class: 'meter-txt' });
      txt(svg, x + mw / 2, my0 + mh + 20, k.toUpperCase(), { 'text-anchor': 'middle', class: 'meter-key', fill: k === 'L' ? '#b45f0e' : '#111' });
      meters[k] = { lvl, val };
    });
    const meter = (k, pct) => { meters[k].lvl.style.transform = `scaleY(${pct / 100})`; meters[k].val.textContent = pct; };
    const metersFor = (mask, pct) => KEYS.split('').forEach((k, i) => meter(k, (mask >> i) & 1 ? pct : 0));

    let token = 0;
    const later = (fn, ms) => { const t = token; setTimeout(() => { if (t === token) fn(); }, ms); };
    const STAGE = { eight: 0, drain: 1, lift: 2, snap: 3 };
    let stage = -1;

    function state(s) {
      token++;
      stage = STAGE[s] ?? -1;
      drop.style.transform = '';
      meter('L', 0);
      switch (s) {
        case 'ghost':
          d.set(0, { stepDrain: 60, durDrain: 360 });
          metersFor(0, 0);
          break;
        case 'one':
          if (d.mask !== FONT[1]) d.set(0, { instant: true });
          metersFor(0, 0);
          later(() => { d.set(FONT[1], { stepFill: 150, durFill: 560 }); metersFor(FONT[1], 100); }, 150);
          break;
        case 'eight':
          d.set(FONT[8], { stepFill: 130, durFill: 480, stepDrain: 60 });
          metersFor(FONT[8], 100);
          later(() => metersFor(FONT[8], 30), 1100);
          break;
        case 'drain':
          if (d.mask !== FONT[8]) d.set(FONT[8], { instant: true });
          metersFor(FONT[8], 30);
          later(() => {
            d.set(FONT[1], { stepDrain: 150, durDrain: 540 });
            'adefg'.split('').forEach((k) => later(() => meter(k, 0), DRAIN[k] * 150 + 200));
          }, 300);
          break;
        case 'lift':
          if (d.mask !== FONT[1]) d.set(FONT[1], { instant: true });
          metersFor(FONT[1], 30);
          later(() => { meter('L', 100); drop.style.transform = 'translateY(-46px)'; }, 200);
          later(() => {
            meter('L', 0);
            drop.style.transform = '';
            d.fill(['d', 'g', 'a'], { step: 170, dur: 540 });
            'dga'.split('').forEach((k) => later(() => meter(k, 100), FILL[k] * 170 + 80));
          }, 800);
          break;
        case 'snap':
          if (d.mask !== FONT[3]) d.set(FONT[3], { instant: true });
          metersFor(FONT[3], 100);
          later(() => metersFor(FONT[3], 30), 900);
          break;
        default:
      }
    }
    return {
      enter: state, state,
      caption: () => '<div class="chips">' + ['Hold', 'Drain', 'Lift', 'Snap'].map((n, i) => `<span class="${i === stage ? 'cur' : ''}">${i + 1} · ${n}</span>`).join('') + '</div>',
      leave() { token++; },
    };
  })();

  /* ---- live four-digit clock ---- */
  const monClock = makeClock($('#sClock'), 'gooClock');
  scenes.clock = { enter() { monClock.replay(); }, state() {} };

  /* ---- the board, exploded layer by layer ---- */
  scenes.board = (() => {
    const b = $('#b3d');
    const planes = {};
    $$('.plane', b).forEach((p) => { planes[p.dataset.p] = p; });
    const keys = {};
    $$('#skey span').forEach((s) => { keys[s.dataset.l] = s; });
    const ON = { edge: [0, 0], in1: [1, 5], in2: [2, 5], b: [3, 5], f: [4, 5], silk: [5, 5] };
    const KEY = { in1: 1, in2: 2, b: 3, f: 4 };
    function state(s) {
      const n = +s;
      b.classList.toggle('flat', n === 0);
      b.classList.toggle('iso', n > 0);
      b.classList.toggle('tight', n >= 5);
      b.classList.toggle('done', n >= 6);
      for (const p in planes) planes[p].classList.toggle('on', n >= ON[p][0] && n <= ON[p][1]);
      for (const k in keys) keys[k].classList.toggle('on', n >= KEY[k]);
    }
    return { enter: state, state };
  })();

  /* ---- system block diagram, built up in four steps ---- */
  scenes.system = (() => {
    const svg = $('#sSys');
    const defs = el('defs', {}, svg);
    const mk = el('marker', { id: 'arw', viewBox: '0 0 10 10', refX: 9, refY: 5, markerWidth: 6, markerHeight: 6, orient: 'auto-start-reverse' }, defs);
    el('path', { d: 'M0 0 L10 5 L0 10z', fill: '#2a2a2a' }, mk);
    const CAT = { pwr: '#e5801f', log: '#0089ad', drv: '#74489c', flu: '#d23d5c' };
    const parts = [];
    const wires = [
      { s: 1, d: 'M118 68 V94' }, { s: 1, d: 'M118 154 V180' },
      { s: 2, d: 'M118 240 V266' }, { s: 2, d: 'M224 297 H250 V46 H274', l: ['3.3 V', 228, 315] },
      { s: 3, d: 'M382 82 V110', l: ['I²S · 12.8 MHz', 391, 101], flow: true },
      { s: 4, d: 'M382 170 V198' }, { s: 4, d: 'M382 258 V286' },
      { s: 4, d: 'M12 211 H3 V386 H382 V348', l: ['+12 V coil rail', 118, 379] },
    ];
    const blocks = [
      { s: 1, x: 12, y: 10, h: 58, c: 'pwr', t: '12 V brick', u: '8–10 A · 5.5 × 2.5 mm plug' },
      { s: 1, x: 12, y: 96, h: 58, c: 'pwr', t: 'Input protection', u: 'FET · 24 V TVS · 940 µF' },
      { s: 1, x: 12, y: 182, h: 58, c: 'pwr', t: '+12 V plane', u: 'In2 · feeds all 32 drivers' },
      { s: 2, x: 12, y: 268, h: 58, c: 'pwr', t: '3.3 V buck', u: 'LMR51430 · 3 A · 500 kHz' },
      { s: 2, x: 276, y: 10, h: 72, c: 'log', t: 'ESP32 DevKit', u: 'Wi-Fi time, OTA, rail watch', u2: '+ BM8563 backup RTC', big: true },
      { s: 3, x: 276, y: 112, h: 58, c: 'drv', t: '4× 74HC595D', u: 'one byte per digit, chained' },
      { s: 4, x: 276, y: 200, h: 58, c: 'drv', t: '32× AO3400A', u: 'low-side FETs · SS14 flyback' },
      { s: 4, x: 276, y: 288, h: 58, c: 'flu', t: '27 coils', u: '23 segments + 4 lift' },
    ];
    for (const w of wires) {
      parts.push([w.s, el('path', { d: w.d, class: 'wire', pathLength: 1, 'marker-end': 'url(#arw)' }, svg)]);
      if (w.flow) parts.push([w.s, el('path', { d: w.d, class: 'flow' }, svg)]);
      if (w.l) parts.push([w.s, txt(svg, w.l[1], w.l[2], w.l[0], { class: 'wl' })]);
    }
    for (const b of blocks) {
      const g = el('g', { class: 'blk' + (b.big ? ' big' : '') }, svg);
      el('rect', { class: 'body', x: b.x, y: b.y, width: 212, height: b.h }, g);
      el('rect', { x: b.x + 3, y: b.y + 3, width: 206, height: 6, fill: CAT[b.c] }, g);
      txt(g, b.x + 12, b.y + 30, b.t, { class: 't' });
      txt(g, b.x + 12, b.y + 47, b.u, { class: 's' });
      if (b.u2) txt(g, b.x + 12, b.y + 63, b.u2, { class: 's' });
      parts.push([b.s, g]);
    }
    function state(s) { const n = +s; parts.forEach(([k, node]) => node.classList.toggle('on', k <= n)); }
    return { enter: state, state };
  })();

  /* ---- four staggered PWM lanes ---- */
  (() => {
    const svg = $('#pwm');
    const X0 = 110, W = 430, per = W / 50;
    const font = 'Tahoma, Verdana, sans-serif';
    ['Hour tens', 'Hour ones', 'Min tens', 'Min ones'].forEach((name, i) => {
      const y = 22 + i * 52, h = 30, hi = y, lo = y + h;
      txt(svg, 0, y + h - 8, name, { 'font-size': 15, fill: '#3c3c3c', 'font-family': font });
      const on0 = 12.5 * i, on1 = on0 + 15; // 30 % of 50 us
      const segs = on1 <= 50 ? [[on0, on1]] : [[0, on1 - 50], [on0, 50]];
      const pts = [[0, lo]];
      for (const [a, b] of segs) pts.push([a, lo], [a, hi], [b, hi], [b, lo]);
      pts.push([50, lo]);
      el('polyline', { points: pts.map(([t, yy]) => `${X0 + t * per},${yy}`).join(' '), fill: 'none', stroke: '#0a246a', 'stroke-width': 3 }, svg);
      for (const [a, b] of segs) el('rect', { x: X0 + a * per, y: hi, width: (b - a) * per, height: h, fill: '#0a246a', opacity: 0.12 }, svg);
    });
    const yAxis = 22 + 4 * 52 + 2;
    el('line', { x1: X0, x2: X0 + W, y1: yAxis, y2: yAxis, stroke: '#808080', 'stroke-width': 1.5 }, svg);
    [0, 12.5, 25, 37.5, 50].forEach((t) => {
      el('line', { x1: X0 + t * per, x2: X0 + t * per, y1: yAxis, y2: yAxis + 6, stroke: '#808080', 'stroke-width': 1.5 }, svg);
      txt(svg, X0 + t * per, yAxis + 22, t === 50 ? '50 µs' : String(t), { 'text-anchor': 'middle', 'font-size': 13, fill: '#66625a', 'font-family': font });
    });
    el('line', { x1: X0, x2: X0, y1: 12, y2: yAxis, stroke: '#e5801f', 'stroke-width': 2.5, class: 'pwm-cursor' }, svg);
  })();
  scenes.pwm = { enter() {}, state() {} };

  /* ---- the 12.8 MHz bus ---- */
  scenes.bus = (() => {
    const cmp = $('#cmp');
    let cur = '';
    function state(s) {
      if (s === cur) return;
      cur = s;
      cmp.classList.toggle('dimmed', s !== 'fix');
      if (s === 'fix') fillBars(cmp, 200);
      else $$('.fill', cmp).forEach((f) => { f.style.width = '0'; });
    }
    return {
      enter(s) { cur = ''; countUp($('#mhz'), 12.8, { decimals: 1, ms: 1000 }); state(s); },
      state,
    };
  })();

  /* ---- firmware ---- */
  scenes.fw = (() => {
    const scene = $('[data-sc="fw"]');
    let token = 0;
    function state(s) {
      token++;
      const t = token;
      subSwitch(scene, s);
      if (s === 'boot') {
        const items = $$('#bootseq li');
        items.forEach((li) => li.classList.remove('lit'));
        items.forEach((li, i) => setTimeout(() => { if (t === token) li.classList.add('lit'); }, 300 + i * 420));
      }
      if (s === 'tests') {
        $$('[data-count]', scene).forEach((n) => countUp(n, +n.dataset.count, { ms: 1000 }));
        fillBars(scene, 200);
      }
    }
    return { enter: state, state, leave() { token++; } };
  })();

  /* ---- power ---- */
  scenes.power = { enter() { fillBars($('[data-sc="power"]'), 300); }, state() {} };

  /* ---- enclosure & cartridge ---- */
  scenes.box = (() => {
    const scene = $('[data-sc="box"]');
    return { enter: (s) => subSwitch(scene, s), state: (s) => subSwitch(scene, s) };
  })();

  /* ---- coil map: 23 segment coils + 4 lift coils ---- */
  scenes.coils = (() => {
    const svg = $('#sCoils');
    let n = 0;
    [20, 175, 445, 600].forEach((x0, i) => {
      const only = i === 0 ? 'bc' : KEYS;
      for (const k of only) {
        for (const [x1, y1, x2, y2] of STROKES[k]) {
          el('path', { d: `M${x0 + x1} ${39 + y1} L${x0 + x2} ${39 + y2}`, stroke: '#0089ad', 'stroke-width': 18, 'stroke-linecap': 'round', class: 'coil', style: `--n:${n}` }, svg);
        }
        n++;
      }
      el('circle', { cx: x0 + 60, cy: 316, r: 20, fill: '#e5801f', stroke: '#7a3f08', 'stroke-width': 2, class: 'coil', style: `--n:${n + 4}` }, svg);
    });
    for (const cy of [117, 183]) el('circle', { cx: 370, cy, r: 10, fill: '#b9bdc3', stroke: '#5d6168', 'stroke-width': 1.5 }, svg);
    el('line', { x1: 0, x2: 740, y1: 282, y2: 282, stroke: '#c9c6bf', 'stroke-width': 2, 'stroke-dasharray': '6 5' }, svg);
    return { enter() {}, state() {} };
  })();

  /* ---- cost (animated by CSS when the scene shows) ---- */
  scenes.cost = { enter() {}, state() {} };

  /* ---- complete project: live clock + verified bar ---- */
  const nextClock = makeClock($('#sNext'), 'gooNext');
  scenes.next = { enter() { nextClock.replay(); fillBars($('[data-sc="next"]'), 150); }, state() {} };

  /* ------------------------------------------------------------------ */
  /* Inline: segment editor                                              */
  /* ------------------------------------------------------------------ */
  const editor = (() => {
    const svg = $('#editDigit');
    const fluid = ferroDefs(svg, 'gooEdit', 220, 352);
    const d = makeDigit(fluid, 35, 6, 1.25);
    el('ellipse', { cx: 110, cy: 308, rx: 56, ry: 8, fill: '#0c0c0c' }, fluid);
    const liftBox = el('rect', { x: 62, y: 294, width: 96, height: 28, fill: 'none', stroke: '#808080', 'stroke-width': 2, 'stroke-dasharray': '5 4' }, svg);
    txt(svg, 110, 344, 'lift coil (L)', { 'text-anchor': 'middle', 'font-size': 13, fill: '#66625a', 'font-family': 'Tahoma, sans-serif' });

    let byte = 0;
    const names = { a: 'top', b: 'upper right', c: 'lower right', d: 'bottom', e: 'lower left', f: 'upper left', g: 'middle', l: 'lift' };
    const boxes = [];
    [...'abcdefgl'].forEach((k, i) => {
      const lab = document.createElement('label');
      lab.className = 'check';
      lab.innerHTML = `<input type="checkbox"><span class="box"></span><span><b>${k.toUpperCase()}</b> ${names[k]}</span>`;
      const input = lab.querySelector('input');
      input.addEventListener('change', () => setByte(input.checked ? byte | (1 << i) : byte & ~(1 << i)));
      $('#segChecks').appendChild(lab);
      boxes.push(input);
    });
    const pad = $('#numPad');
    for (let n = 0; n <= 9; n++) {
      const b = document.createElement('button');
      b.className = 'btn';
      b.textContent = n;
      b.addEventListener('click', () => setByte(FONT[n]));
      pad.appendChild(b);
    }
    const clr = document.createElement('button');
    clr.className = 'btn wide';
    clr.textContent = 'Clear all coils';
    clr.addEventListener('click', () => setByte(0));
    pad.appendChild(clr);

    const bitEls = [];
    for (let i = 7; i >= 0; i--) {
      const div = document.createElement('div');
      div.className = 'bit' + (i === 7 ? ' lift' : '');
      div.innerHTML = `<div class="s">${i === 7 ? 'L' : 'ABCDEFG'[i]}</div><div class="v">0</div><div class="q">Q${'ABCDEFGH'[i]}</div>`;
      $('#bits').appendChild(div);
      bitEls[i] = div;
    }

    function setByte(v) {
      byte = v & 0xff;
      boxes.forEach((b, i) => { b.checked = !!((byte >> i) & 1); });
      bitEls.forEach((div, i) => {
        const on = (byte >> i) & 1;
        div.classList.toggle('one', !!on);
        div.querySelector('.v').textContent = on;
      });
      $('#hex').textContent = '0x' + byte.toString(16).toUpperCase().padStart(2, '0');
      d.set(byte & 0x7f, { stepDrain: 60, durDrain: 360, stepFill: 90, durFill: 420 });
      const lit = !!(byte & 0x80);
      liftBox.setAttribute('fill', lit ? '#e5801f' : 'none');
      liftBox.setAttribute('stroke', lit ? '#7a3f08' : '#808080');
      liftBox.setAttribute('stroke-dasharray', lit ? '' : '5 4');
    }

    function renderWord() {
      const t = timeDigits();
      const only = ['bc', KEYS, KEYS, KEYS];
      const masks = t.map((v, i) => maskForDigit(v, only[i]));
      const labels = ['H10', 'H1', 'M10', 'M1'];
      const word = $('#word');
      word.innerHTML = [3, 2, 1, 0].map((i) => `<div class="byte"><div class="h"><b>${labels[i]}</b></div><div class="x">${masks[i].toString(16).toUpperCase().padStart(2, '0')}</div></div>`).join('');
      const w = ((masks[3] << 24) | (masks[2] << 16) | (masks[1] << 8) | masks[0]) >>> 0;
      let all = word.parentElement.querySelector('.word-all');
      if (!all) { all = document.createElement('div'); all.className = 'word-all'; word.after(all); }
      all.innerHTML = `${t[0] ?? ''}${t[1]}:${t[2]}${t[3]} &nbsp;→&nbsp; <b>0x${w.toString(16).toUpperCase().padStart(8, '0')}</b>`;
    }
    renderWord();
    // fill in a 5 the first time the editor scrolls into view
    const io = new IntersectionObserver((es) => { if (es.some((e) => e.isIntersecting)) { setByte(FONT[5]); io.disconnect(); } }, { threshold: 0.4 });
    io.observe(svg);
    return { renderWord };
  })();

  /* ------------------------------------------------------------------ */
  /* Inline: magnet table sorting                                        */
  /* ------------------------------------------------------------------ */
  (() => {
    const table = $('#magTable');
    const tbody = table.tBodies[0];
    let key = null, dir = 1;
    $$('th[data-k]', table).forEach((th) => {
      th.insertAdjacentHTML('beforeend', '<span class="ar"></span>');
      th.addEventListener('click', () => {
        const k = th.dataset.k;
        dir = key === k ? -dir : 1;
        key = k;
        const num = th.hasAttribute('data-num');
        [...tbody.rows].sort((a, b) => {
          const x = a.dataset[k], y = b.dataset[k];
          return (num ? parseFloat(x) - parseFloat(y) : x.localeCompare(y)) * dir;
        }).forEach((r) => tbody.appendChild(r));
        $$('th .ar', table).forEach((s) => { s.textContent = ''; });
        th.querySelector('.ar').textContent = dir > 0 ? '▲' : '▼';
      });
    });
    [...tbody.rows].forEach((r) => r.addEventListener('click', () => [...tbody.rows].forEach((x) => x.classList.toggle('sel', x === r))));
  })();

  /* ------------------------------------------------------------------ */
  /* Inline: BOM subsystem filter & search                               */
  /* ------------------------------------------------------------------ */
  (() => {
    const bar = $('#bomBar');
    const search = $('#bomSearch');
    const rows = $$('#bomTable tbody tr');
    const count = $('#bomCount');
    if (!bar || !rows.length) return;
    let activeSub = 'all';
    function applyBomFilter() {
      const q = (search?.value || '').trim().toLowerCase();
      let shown = 0;
      for (const r of rows) {
        const subMatch = activeSub === 'all' || r.dataset.sub === activeSub;
        const textMatch = !q || r.textContent.toLowerCase().includes(q);
        const vis = subMatch && textMatch;
        r.style.display = vis ? '' : 'none';
        if (vis) shown++;
      }
      if (count) count.textContent = `Showing ${shown} of ${rows.length} BOM line items · 187 PCB parts + 4 M3 holes + 28 external`;
    }
    $$('button[data-sub]', bar).forEach((btn) => {
      btn.addEventListener('click', () => {
        activeSub = btn.dataset.sub;
        $$('button[data-sub]', bar).forEach((b) => b.setAttribute('aria-pressed', String(b === btn)));
        applyBomFilter();
      });
    });
    if (search) search.addEventListener('input', applyBomFilter);
    applyBomFilter();
  })();

  /* ------------------------------------------------------------------ */
  /* Figure viewer                                                       */
  /* ------------------------------------------------------------------ */
  const viewer = $('#viewer');
  const closeFig = () => viewer.classList.remove('open');
  $$('[data-fig]').forEach((b) => b.addEventListener('click', (e) => {
    e.stopPropagation();
    $('#vImg').src = b.dataset.fig;
    $('#vImg').alt = b.dataset.figt;
    $('#vTitle').textContent = b.dataset.figt;
    viewer.classList.add('open');
  }));
  $('#vClose').addEventListener('click', closeFig);
  $('#vClose').addEventListener('keydown', (e) => { if (e.key === 'Enter' || e.key === ' ') closeFig(); });
  viewer.addEventListener('click', (e) => { if (e.target === viewer) closeFig(); });
  document.addEventListener('keydown', (e) => { if (e.key === 'Escape') closeFig(); });

  /* ------------------------------------------------------------------ */
  /* Project monitor: chapters, metrics, scroll engine                   */
  /* ------------------------------------------------------------------ */
  const hud = $('.hud');
  const chapters = $$('.chap');
  const chapColor = (c) => getComputedStyle(c).getPropertyValue('--c').trim();

  // CDE-style chapter switcher
  const pips = chapters.map((c, i) => {
    const b = document.createElement('button');
    b.className = 'pip';
    b.textContent = String(i + 1).padStart(2, '0');
    b.title = c.dataset.name;
    b.setAttribute('aria-label', `Chapter ${i + 1}: ${c.dataset.name}`);
    b.style.setProperty('--pc', chapColor(c));
    b.addEventListener('click', () => c.scrollIntoView({ behavior: reduced ? 'auto' : 'smooth', block: 'start' }));
    $('#pips').appendChild(b);
    return b;
  });

  // metrics: they fill in as the story reaches them
  const METRICS = [
    { id: 'coils', k: 'Coils' },
    { id: 'parts', k: 'Parts' },
    { id: 'layers', k: 'Layers', unit: '/ 4' },
    { id: 'clock', k: 'Shift clock', unit: 'MHz', dec: 1 },
    { id: 'tests', k: 'Tests', unit: '/ 28' },
    { id: 'power', k: 'Typical', unit: 'W', dec: 1 },
    { id: 'fluid', k: 'Fluid', unit: 'mL' },
    { id: 'cost', k: 'Build cost', pre: '$' },
  ];
  const metEls = {};
  for (const m of METRICS) {
    const d = document.createElement('div');
    d.className = 'met empty';
    d.innerHTML = `<div class="k">${m.k}</div><div class="v"><span>—</span>${m.unit ? `<small>${m.unit}</small>` : ''}</div>`;
    $('#metrics').appendChild(d);
    metEls[m.id] = { m, d, span: d.querySelector('.v span'), shown: undefined };
  }
  function setMetrics(vals) {
    for (const id in metEls) {
      const o = metEls[id], v = vals[id];
      if (v === o.shown) continue;
      o.shown = v;
      if (v === undefined) {
        o.d.classList.add('empty');
        o.span.textContent = '—';
        continue;
      }
      o.d.classList.remove('empty', 'pop');
      void o.d.offsetWidth;
      o.d.classList.add('pop');
      countUp(o.span, v, { decimals: o.m.dec || 0, ms: 700, prefix: o.m.pre || '' });
    }
  }

  const beats = $$('.beat[data-scene]');
  const beatChap = beats.map((b) => chapters.indexOf(b.closest('.chap')));
  const beatHud = beats.map((b) => {
    const o = {};
    (b.dataset.hud || '').split(/\s+/).filter(Boolean).forEach((kv) => { const [k, v] = kv.split('='); o[k] = parseFloat(v); });
    return o;
  });
  const sceneEls = {};
  $$('#vis .scene').forEach((s) => { sceneEls[s.dataset.sc] = s; });

  let cur = -1, curScene = null, curChap = -1;
  function activate(i) {
    const b = beats[i];
    beats.forEach((x, j) => x.classList.toggle('cur', j === i));

    // chapter
    const ci = beatChap[i];
    if (ci !== curChap) {
      curChap = ci;
      const ch = chapters[ci];
      hud.style.setProperty('--c', chapColor(ch));
      $('#hudPh').textContent = `${String(ci + 1).padStart(2, '0')} · ${ch.dataset.name}`;
      $('#hudStatus').textContent = ch.dataset.status || '';
      pips.forEach((p, j) => { p.classList.toggle('on', j === ci); p.classList.toggle('done', j <= ci); });
    }

    // scene
    const name = b.dataset.scene, st = b.dataset.state;
    if (name !== curScene) {
      if (curScene) { scenes[curScene].leave?.(); sceneEls[curScene].classList.remove('on'); }
      curScene = name;
      sceneEls[name].classList.add('on');
      scenes[name].enter(st);
    } else {
      scenes[name].state(st);
    }

    // caption
    $('#cap').innerHTML = (scenes[name].caption ? scenes[name].caption() : '') + `<div>${b.dataset.cap || ''}</div>`;

    // metrics: everything reached so far
    const vals = {};
    for (let j = 0; j <= i; j++) Object.assign(vals, beatHud[j]);
    setMetrics(vals);
    cur = i;
  }

  let ticking = false;
  function onScroll() {
    ticking = false;
    const line = innerHeight * 0.55;
    let idx = 0;
    for (let i = 0; i < beats.length; i++) {
      if (beats[i].getBoundingClientRect().top <= line) idx = i; else break;
    }
    if (idx !== cur) activate(idx);
    const max = document.documentElement.scrollHeight - innerHeight;
    const p = max > 0 ? Math.min(1, Math.max(0, scrollY / max)) : 0;
    document.documentElement.style.setProperty('--p', p.toFixed(4));
    $('#hudPct').textContent = Math.round(p * 100) + ' %';
  }
  const requestTick = () => { if (!ticking) { ticking = true; requestAnimationFrame(onScroll); } };
  addEventListener('scroll', requestTick, { passive: true });
  addEventListener('resize', requestTick);

  // entrance animations
  const rises = $$('.rise');
  if ('IntersectionObserver' in window && !reduced) {
    const io = new IntersectionObserver((es) => es.forEach((e) => { if (e.isIntersecting) { e.target.classList.add('in'); io.unobserve(e.target); } }), { threshold: 0.12, rootMargin: '0px 0px -6% 0px' });
    rises.forEach((r) => io.observe(r));
  } else rises.forEach((r) => r.classList.add('in'));

  /* ------------------------------------------------------------------ */
  /* Clock: LCD + all ferrofluid clocks                                  */
  /* ------------------------------------------------------------------ */
  let lastMin = -1;
  function tick() {
    const d = new Date();
    let h = d.getHours() % 12;
    if (h === 0) h = 12;
    $('#lcdT').textContent = `${h}:${String(d.getMinutes()).padStart(2, '0')}`;
    $('#lcdD').textContent = d.toLocaleDateString('en-US', { weekday: 'short', day: '2-digit', month: 'short' }).toUpperCase();
    if (d.getMinutes() !== lastMin) {
      const first = lastMin === -1;
      lastMin = d.getMinutes();
      if (!first) {
        const t = timeDigits(d);
        heroClock.show(t);
        monClock.show(t);
        nextClock.show(t);
        editor.renderWord();
      }
    }
  }
  tick();
  setInterval(tick, 1000);

  onScroll();
})();
