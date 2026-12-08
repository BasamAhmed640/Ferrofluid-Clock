/* Ferrofluid Desk Clock — presentation runtime */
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
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

  /* ------------------------------------------------------------------ */
  /* Stage scaling                                                       */
  /* ------------------------------------------------------------------ */
  const stage = $('#stage');
  function fit() {
    const s = Math.min(innerWidth / 1600, innerHeight / 900);
    stage.style.setProperty('--s', s.toFixed(4));
  }
  addEventListener('resize', fit);
  fit();

  /* ------------------------------------------------------------------ */
  /* Ferrofluid digits                                                   */
  /* ------------------------------------------------------------------ */
  // Firmware font (pwm_composer.cpp): bit 0 = A ... bit 6 = G, bit 7 = lift (QH)
  const FONT = [0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f];
  const KEYS = 'abcdefg';
  // strokes in a 120 x 222 cell; each stroke starts where the fluid enters it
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
    const f = el('filter', { id, filterUnits: 'userSpaceOnUse', x: -20, y: -20, width: w + 40, height: h + 40, 'color-interpolation-filters': 'sRGB' }, defs);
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
      g,
      has: (k) => !!segs[k],
      // remove segments top-down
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
      // add segments bottom-up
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
    if (only !== KEYS) {
      // a digit cell that only has some coils (hour tens: b, c)
      KEYS.split('').forEach((k, i) => { if (!only.includes(k)) m &= ~(1 << i); });
    }
    return m;
  }

  function timeDigits(d = new Date()) {
    let h = d.getHours() % 12;
    if (h === 0) h = 12;
    const m = d.getMinutes();
    return [h >= 10 ? 1 : null, h % 10, Math.floor(m / 10), m % 10];
  }

  /* ---------- hero clock (slide 1) ---------- */
  const hero = (() => {
    const svg = $('#heroClock');
    const fluid = ferroDefs(svg, 'gooHero', 740, 300);
    const cells = [
      makeDigit(fluid, 20, 39, 1, 'bc'),
      makeDigit(fluid, 175, 39, 1),
      makeDigit(fluid, 445, 39, 1),
      makeDigit(fluid, 600, 39, 1),
    ];
    const only = ['bc', KEYS, KEYS, KEYS];
    for (const cy of [117, 183]) {
      el('circle', { cx: 370, cy, r: 13, fill: 'url(#gooHero-stud)', stroke: '#4a4d52', 'stroke-width': 1, class: 'stud' }, svg);
    }
    let shown = [undefined, undefined, undefined, undefined];
    function show(digits, { instant = false, from = 0 } = {}) {
      let k = 0;
      digits.forEach((v, i) => {
        if (v === shown[i]) return;
        shown[i] = v;
        cells[i].set(maskForDigit(v, only[i]), {
          instant, delay: from + k++ * 650, stepDrain: 70, durDrain: 460, stepFill: 120, durFill: 520,
        });
      });
    }
    function replay() {
      cells.forEach((c) => c.set(0, { instant: true }));
      shown = [undefined, undefined, undefined, undefined];
      setTimeout(() => show(timeDigits(), { from: 250 }), 60);
    }
    return { show, replay };
  })();

  /* ---------- segment editor (slide 3) ---------- */
  const editor = (() => {
    const svg = $('#editDigit');
    const fluid = ferroDefs(svg, 'gooEdit', 220, 330);
    const d = makeDigit(fluid, 35, 6, 1.25);
    el('ellipse', { cx: 110, cy: 308, rx: 56, ry: 8, fill: '#0c0c0c' }, fluid);
    const lift = el('g', {}, svg);
    const liftBox = el('rect', { x: 62, y: 294, width: 96, height: 28, fill: 'none', stroke: '#808080', 'stroke-width': 2, 'stroke-dasharray': '5 4' }, lift);
    const liftTxt = el('text', { x: 110, y: 344, 'text-anchor': 'middle', 'font-size': 13, fill: '#66625a', 'font-family': 'Tahoma, sans-serif' }, lift);
    liftTxt.textContent = 'lift coil (L)';

    let byte = 0;
    const checks = $('#segChecks');
    const names = { a: 'top', b: 'upper right', c: 'lower right', d: 'bottom', e: 'lower left', f: 'upper left', g: 'middle', l: 'lift / park' };
    const boxes = [];
    [...'abcdefgl'].forEach((k, i) => {
      const lab = document.createElement('label');
      lab.className = 'check';
      lab.innerHTML = `<input type="checkbox"><span class="box"></span><span><b>${k.toUpperCase()}</b> ${names[k]}</span>`;
      const input = lab.querySelector('input');
      input.addEventListener('change', () => setByte(input.checked ? byte | (1 << i) : byte & ~(1 << i)));
      checks.appendChild(lab);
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

    const bits = $('#bits');
    const bitEls = [];
    for (let i = 7; i >= 0; i--) {
      const q = 'ABCDEFGH'[i];
      const s = i === 7 ? 'L' : 'ABCDEFG'[i];
      const div = document.createElement('div');
      div.className = 'bit' + (i === 7 ? ' lift' : '');
      div.innerHTML = `<div class="s">${s}</div><div class="v">0</div><div class="q">Q${q}</div>`;
      bits.appendChild(div);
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
      const names = ['H10', 'H1', 'M10', 'M1'];
      const order = [3, 2, 1, 0]; // M1 shifted first -> bits 31..24
      const word = $('#word');
      word.innerHTML = order.map((i) => {
        return `<div class="byte"><div class="h"><b>${names[i]}</b> · bits ${i * 8 + 7}–${i * 8}</div><div class="x">${masks[i].toString(16).toUpperCase().padStart(2, '0')}</div></div>`;
      }).join('');
      const w = (masks[3] << 24 | masks[2] << 16 | masks[1] << 8 | masks[0]) >>> 0;
      let all = word.parentElement.querySelector('.word-all');
      if (!all) { all = document.createElement('div'); all.className = 'word-all'; word.after(all); }
      const hm = `${t[0] ?? ''}${t[1]}:${t[2]}${t[3]}`;
      all.innerHTML = `${hm} &nbsp;→&nbsp; <b>0x${w.toString(16).toUpperCase().padStart(8, '0')}</b>`;
    }

    let started = false;
    return {
      enter() {
        renderWord();
        if (!started) { started = true; setTimeout(() => setByte(FONT[5]), 450); }
      },
      renderWord,
    };
  })();

  /* ---------- choreography simulator (slide 4) ---------- */
  const sim = (() => {
    const svg = $('#simDigit');
    const fluid = ferroDefs(svg, 'gooSim', 240, 420);
    const S = 1.5, X = 30, Y = 14;
    const d = makeDigit(fluid, X, Y, S);
    const pool = el('ellipse', { cx: 120, cy: 394, rx: 72, ry: 13, fill: '#0c0c0c', style: 'transform-box:fill-box;transform-origin:center;transition:transform .35s ease' }, fluid);
    const drop = el('circle', { cx: 120, cy: 394, r: 15, fill: '#0c0c0c', style: 'transition:transform .3s cubic-bezier(.5,0,.3,1), opacity .2s' }, fluid);
    el('line', { x1: 30, x2: 210, y1: 372, y2: 372, stroke: '#c9c6bf', 'stroke-width': 2, 'stroke-dasharray': '6 5' }, svg);

    const meters = $('#meters');
    const mEl = {};
    [...'abcdefgL'].forEach((k) => {
      const div = document.createElement('div');
      div.className = 'meter' + (k === 'L' ? ' lift' : '');
      div.innerHTML = `<div class="v">0%</div><div class="bar"><div class="lvl"></div></div><div class="k">${k.toUpperCase()}</div>`;
      meters.appendChild(div);
      mEl[k] = div;
    });
    const meter = (k, pct) => {
      mEl[k].querySelector('.lvl').style.height = pct + '%';
      mEl[k].querySelector('.v').textContent = pct + '%';
    };
    const stages = $$('#stages li');
    const stageOn = (i) => stages.forEach((li, j) => li.classList.toggle('cur', i === j));

    let run = 0, playing = true, slow = 3;
    const playBtn = $('#simPlay'), speedBtn = $('#simSpeed');
    const speedLabel = () => { speedBtn.textContent = slow > 1 ? 'Speed: ⅓' : 'Speed: real'; };
    speedLabel();
    playBtn.addEventListener('click', () => { playing = !playing; playBtn.textContent = playing ? '❚❚ Pause' : '▶ Play'; });
    speedBtn.addEventListener('click', () => { slow = slow > 1 ? 1 : 3; speedLabel(); });

    async function wait(ms, id) {
      let t = 0;
      while (t < ms) {
        if (id !== run) throw new Error('stop');
        await sleep(40);
        if (playing) t += 40;
      }
    }

    async function loop() {
      const id = ++run;
      let n = 7;
      d.set(FONT[n], { instant: true });
      KEYS.split('').forEach((k, i) => meter(k, (FONT[n] >> i) & 1 ? 30 : 0));
      meter('L', 0);
      pool.style.transform = 'scale(1)';
      try {
        for (;;) {
          const next = (n + 1) % 10;
          const from = FONT[n], to = FONT[next];
          const outs = KEYS.split('').filter((k, i) => (from >> i) & 1 && !((to >> i) & 1));
          const ins = KEYS.split('').filter((k, i) => !((from >> i) & 1) && (to >> i) & 1);
          // 1 · idle / hold
          stageOn(0);
          await wait(1800, id);
          // 2 · release & drain (top-down, 50 ms steps)
          stageOn(1);
          const k = slow;
          const dEnd = d.drain(outs, { step: 50 * k, dur: 260 * k });
          outs.forEach((s) => setTimeout(() => id === run && meter(s, 0), DRAIN[s] * 50 * k));
          pool.style.transform = `scale(${1 + outs.length * 0.05}, ${1 + outs.length * 0.09})`;
          await wait(Math.max(dEnd, 350 * k), id);
          // 3 · lift & cascade (bottom-up, overlapping 80-150 ms)
          stageOn(2);
          meter('L', 100);
          drop.style.transform = `translateY(${(Y + 210 * S) - 394 + 10}px)`;
          await wait(240 * k, id);
          meter('L', 0);
          const fEnd = d.fill(ins, { step: 120 * k, dur: 280 * k });
          ins.forEach((s) => setTimeout(() => id === run && meter(s, 100), FILL[s] * 120 * k));
          drop.style.transform = 'translateY(0)';
          pool.style.transform = 'scale(1)';
          await wait(Math.max(fEnd, 300 * k), id);
          // 4 · snap & hold
          stageOn(3);
          ins.forEach((s) => meter(s, 100));
          await wait(220 * k, id);
          KEYS.split('').forEach((s, i) => meter(s, (to >> i) & 1 ? 30 : 0));
          await wait(300, id);
          n = next;
        }
      } catch (e) { /* stopped */ }
    }
    return {
      enter() { if (!reduced) loop(); else { d.set(FONT[8], { instant: true }); stageOn(0); } },
      leave() { run++; stageOn(-1); },
    };
  })();

  /* ---------- staggered PWM lanes (slide 7) ---------- */
  (() => {
    const svg = $('#pwm');
    const X0 = 110, W = 430, per = W / 50; // px per microsecond
    const lanes = ['Hour tens', 'Hour ones', 'Min tens', 'Min ones'];
    const font = 'Tahoma, Verdana, sans-serif';
    lanes.forEach((name, i) => {
      const y = 22 + i * 52, h = 30;
      el('text', { x: 0, y: y + h - 8, 'font-size': 15, fill: '#3c3c3c', 'font-family': font }, svg).textContent = name;
      const on0 = 12.5 * i, on1 = on0 + 15; // 30 % of 50 us
      const pts = [];
      const hi = y, lo = y + h;
      const segs = on1 <= 50 ? [[on0, on1]] : [[0, on1 - 50], [on0, 50]];
      let cur = 0;
      pts.push([0, lo]);
      for (const [a, b] of segs) {
        pts.push([a, lo], [a, hi], [b, hi], [b, lo]);
        cur = b;
      }
      pts.push([50, lo]);
      el('polyline', { points: pts.map(([t, yy]) => `${X0 + t * per},${yy}`).join(' '), fill: 'none', stroke: '#0a246a', 'stroke-width': 3, 'stroke-linejoin': 'miter' }, svg);
      for (const [a, b] of segs) el('rect', { x: X0 + a * per, y: hi, width: (b - a) * per, height: h, fill: '#0a246a', opacity: 0.12 }, svg);
    });
    const yAxis = 22 + 4 * 52 + 2;
    el('line', { x1: X0, x2: X0 + W, y1: yAxis, y2: yAxis, stroke: '#808080', 'stroke-width': 1.5 }, svg);
    [0, 12.5, 25, 37.5, 50].forEach((t) => {
      el('line', { x1: X0 + t * per, x2: X0 + t * per, y1: yAxis, y2: yAxis + 6, stroke: '#808080', 'stroke-width': 1.5 }, svg);
      el('text', { x: X0 + t * per, y: yAxis + 22, 'text-anchor': 'middle', 'font-size': 13, fill: '#66625a', 'font-family': font }, svg).textContent = t === 50 ? '50 µs' : t;
    });
    el('line', { x1: X0, x2: X0, y1: 12, y2: yAxis, stroke: '#e5801f', 'stroke-width': 2.5, class: 'pwm-cursor' }, svg);
  })();

  /* ---------- count-ups ---------- */
  function countUp(node, to, { decimals = 0, ms = 900 } = {}) {
    if (reduced) { node.textContent = to.toLocaleString('en-US', { minimumFractionDigits: decimals, maximumFractionDigits: decimals }); return; }
    const t0 = Date.now();
    const fmt = (v) => v.toLocaleString('en-US', { minimumFractionDigits: decimals, maximumFractionDigits: decimals });
    const tick = () => {
      const p = Math.min(1, (Date.now() - t0) / ms);
      node.textContent = fmt(to * (1 - Math.pow(1 - p, 3)));
      if (p < 1) setTimeout(tick, 30);
    };
    tick();
  }

  /* ---------- layer viewer (slide 11) ---------- */
  const layers = (() => {
    const view = $('#layerView');
    const imgs = $$('.ly-img', view);
    const st = { f: true, in1: false, in2: false, b: true, pour: false, silk: true, '3d': false };
    const boxes = $$('[data-layer]');
    function render() {
      const vis = {
        b: st.b && !st.pour, bp: st.b && st.pour, f: st.f && !st.pour, fp: st.f && st.pour,
        in1: st.in1, in2: st.in2, silk: st.silk, edge: true,
      };
      imgs.forEach((im) => {
        const l = im.dataset.l;
        im.classList.toggle('show', st['3d'] ? l === '3d' : !!vis[l]);
      });
      boxes.forEach((b) => { b.checked = !!st[b.dataset.layer]; });
    }
    boxes.forEach((b) => b.addEventListener('change', () => { st[b.dataset.layer] = b.checked; st['3d'] = false; render(); }));
    const presets = {
      signals: { f: true, b: true, in1: false, in2: false, pour: false, silk: true, '3d': false },
      planes: { f: false, b: false, in1: true, in2: true, pour: false, silk: false, '3d': false },
      all: { f: true, b: true, in1: true, in2: true, pour: true, silk: true, '3d': false },
      '3d': { '3d': true },
    };
    $$('[data-preset]').forEach((b) => b.addEventListener('click', () => { Object.assign(st, presets[b.dataset.preset]); render(); }));
    render();
    return {
      enter() { imgs.forEach((im) => { if (im.dataset.src && !im.src) im.src = im.dataset.src; }); },
    };
  })();

  /* ---------- magnet table sorting (slide 12) ---------- */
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
        const num = th.hasAttribute('data-num') || k === 'v' || k === 'size';
        const rows = [...tbody.rows].sort((a, b) => {
          const x = a.dataset[k], y = b.dataset[k];
          return (num ? parseFloat(x) - parseFloat(y) : x.localeCompare(y)) * dir;
        });
        rows.forEach((r) => tbody.appendChild(r));
        $$('th .ar', table).forEach((s) => { s.textContent = ''; });
        th.querySelector('.ar').textContent = dir > 0 ? '▲' : '▼';
      });
    });
    [...tbody.rows].forEach((r) => r.addEventListener('click', () => {
      [...tbody.rows].forEach((x) => x.classList.toggle('sel', x === r));
    }));
  })();

  /* ---------- tabs (slide 6) ---------- */
  function fillBars(scope) {
    $$('.progress .fill', scope).forEach((f) => {
      f.style.transition = 'none';
      f.style.width = '0';
      void f.offsetWidth;
      f.style.transition = '';
      setTimeout(() => { f.style.width = f.dataset.w + '%'; }, 380);
    });
  }
  $$('.tab').forEach((t) => t.addEventListener('click', () => {
    const group = t.parentElement;
    $$('.tab', group).forEach((x) => x.setAttribute('aria-selected', x === t ? 'true' : 'false'));
    const sec = t.closest('.slide');
    $$('.tabpanel', sec).forEach((p) => { p.hidden = p.id !== t.dataset.tab; });
    fillBars($('#' + t.dataset.tab));
  }));

  /* ---------- bring-up checklist, saved locally (slide 16) ---------- */
  (() => {
    const KEY = 'ferro-bringup';
    const boxes = $$('#bring input');
    let saved = [];
    try { saved = JSON.parse(localStorage.getItem(KEY) || '[]'); } catch (e) { saved = []; }
    boxes.forEach((b, i) => {
      b.checked = !!saved[i];
      b.addEventListener('change', () => {
        try { localStorage.setItem(KEY, JSON.stringify(boxes.map((x) => x.checked))); } catch (e) { /* private mode */ }
      });
    });
  })();

  /* cost bars: stagger each row's segments left to right */
  $$('.bar').forEach((bar) => $$('i', bar).forEach((i, n) => i.style.setProperty('--n', n)));

  /* ------------------------------------------------------------------ */
  /* Figure viewer                                                       */
  /* ------------------------------------------------------------------ */
  const viewer = $('#viewer');
  function openFig(src, title) {
    $('#vImg').src = src;
    $('#vImg').alt = title;
    $('#vTitle').textContent = title;
    viewer.classList.add('open');
  }
  const closeFig = () => viewer.classList.remove('open');
  $$('[data-fig]').forEach((b) => {
    const well = b.closest('.well');
    const open = (e) => { e.stopPropagation(); openFig(b.dataset.fig, b.dataset.figt); };
    b.addEventListener('click', open);
    if (well) { well.classList.add('zoomable'); well.addEventListener('click', open); }
  });
  $('#vClose').addEventListener('click', closeFig);
  $('#vClose').addEventListener('keydown', (e) => { if (e.key === 'Enter' || e.key === ' ') closeFig(); });
  viewer.addEventListener('click', (e) => { if (e.target === viewer) closeFig(); });

  /* ------------------------------------------------------------------ */
  /* Navigation                                                          */
  /* ------------------------------------------------------------------ */
  const slides = $$('.slide');
  const N = slides.length;
  const WS = [
    { name: 'Idea', c: 'var(--bondi)' },
    { name: 'Electronics', c: 'var(--tangerine)' },
    { name: 'Board', c: 'var(--lime)' },
    { name: 'Build', c: 'var(--grape)' },
  ];
  const hooks = new Map([
    ['s1', { enter: () => hero.replay() }],
    ['s3', { enter: () => editor.enter() }],
    ['s4', { enter: () => sim.enter(), leave: () => sim.leave() }],
    ['s8', { enter: () => countUp($('#mhz'), 12.8, { decimals: 1, ms: 1100 }) }],
    ['s9', { enter: () => $$('[data-count]').forEach((n) => countUp(n, +n.dataset.count, { ms: 1000 })) }],
    ['s11', { enter: () => layers.enter() }],
  ]);
  const hookFor = (s) => hooks.get([...s.classList].find((c) => hooks.has(c)));

  // workspace switcher
  const wsBox = $('#ws');
  const wsBtns = WS.map((w, i) => {
    const b = document.createElement('button');
    b.style.setProperty('--c', w.c);
    const count = slides.filter((s) => +s.dataset.ws === i).length;
    b.innerHTML = `<span class="n">${i + 1}</span>${w.name}<span class="dots">${'<i></i>'.repeat(count)}</span>`;
    b.addEventListener('click', () => go(slides.findIndex((s) => +s.dataset.ws === i)));
    wsBox.appendChild(b);
    return b;
  });

  // index menu
  const menu = $('#menu'), list = $('#menuList');
  WS.forEach((w, i) => {
    const h = document.createElement('li');
    h.className = 'h';
    h.style.setProperty('--c', w.c);
    h.textContent = w.name;
    list.appendChild(h);
    slides.forEach((s, n) => {
      if (+s.dataset.ws !== i) return;
      const li = document.createElement('li');
      const h1 = s.querySelector('h1');
      const tmp = document.createElement('div');
      if (h1) tmp.innerHTML = h1.innerHTML.replace(/<br\s*\/?>/gi, ' ');
      const title = (h1 ? tmp.textContent : (s.dataset.bare != null ? 'Shut down' : s.dataset.app)).replace(/\s+/g, ' ').trim();
      li.innerHTML = `<button data-n="${n}"><span>${String(n + 1).padStart(2, '0')}</span>${title}</button>`;
      li.querySelector('button').addEventListener('click', () => { closeMenu(); go(n); });
      list.appendChild(li);
    });
  });
  const openMenu = () => { menu.classList.add('open'); $('#menuBtn').classList.add('on'); };
  const closeMenu = () => { menu.classList.remove('open'); $('#menuBtn').classList.remove('on'); };
  $('#menuBtn').addEventListener('click', (e) => { e.stopPropagation(); menu.classList.contains('open') ? closeMenu() : openMenu(); });
  document.addEventListener('click', (e) => { if (!menu.contains(e.target)) closeMenu(); });

  const main = $('#main');
  let cur = -1;
  function go(n) {
    n = Math.max(0, Math.min(N - 1, n));
    if (n === cur) return;
    if (cur >= 0) {
      const prev = slides[cur];
      prev.classList.remove('active', 'enter');
      hookFor(prev)?.leave?.();
    }
    cur = n;
    const s = slides[n];
    s.classList.add('active');
    s.classList.remove('enter');
    void s.offsetWidth;
    s.classList.add('enter');

    const bare = s.hasAttribute('data-bare');
    stage.classList.toggle('bare', bare);
    if (!bare) {
      $('#tText').textContent = s.dataset.app;
      $('#tIcon use').setAttribute('href', '#' + s.dataset.icon);
      $('#sLeft').textContent = s.dataset.status;
      $('#sRight').textContent = `Slide ${n + 1} of ${N}`;
      main.classList.remove('opening');
      void main.offsetWidth;
      main.classList.add('opening');
    }
    const ws = +s.dataset.ws;
    main.style.setProperty('--ws', WS[ws].c);
    s.style.setProperty('--ws', WS[ws].c);
    $('#counter').textContent = `${String(n + 1).padStart(2, '0')} / ${N}`;
    wsBtns.forEach((b, i) => {
      b.classList.toggle('on', i === ws);
      const inWs = slides.map((x, j) => [x, j]).filter(([x]) => +x.dataset.ws === i);
      $$('.dots i', b).forEach((d, k) => d.classList.toggle('cur', inWs[k][1] === n));
    });
    $$('#menuList button').forEach((b) => b.classList.toggle('cur', +b.dataset.n === n));
    history.replaceState(null, '', '#' + (n + 1));
    fillBars(s);
    hookFor(s)?.enter?.();
  }
  const next = () => go(cur + 1), prev = () => go(cur - 1);
  $('#next').addEventListener('click', next);
  $('#prev').addEventListener('click', prev);
  $$('[data-go="next"]').forEach((b) => b.addEventListener('click', next));

  function toggleFs() {
    if (!document.fullscreenElement) document.documentElement.requestFullscreen?.();
    else document.exitFullscreen?.();
  }
  $('#fsBtn').addEventListener('click', toggleFs);

  document.addEventListener('keydown', (e) => {
    if (e.altKey || e.ctrlKey || e.metaKey) return;
    const tag = e.target.tagName;
    const onControl = tag === 'BUTTON' || tag === 'INPUT' || e.target.getAttribute?.('role') === 'button';
    if (e.key === 'Escape') { closeMenu(); closeFig(); return; }
    if (viewer.classList.contains('open')) return;
    switch (e.key) {
      case 'ArrowRight': case 'PageDown': next(); e.preventDefault(); break;
      case 'ArrowLeft': case 'PageUp': prev(); e.preventDefault(); break;
      case ' ': if (!onControl) { next(); e.preventDefault(); } break;
      case 'Home': go(0); e.preventDefault(); break;
      case 'End': go(N - 1); e.preventDefault(); break;
      case 'f': case 'F': toggleFs(); break;
      case 'm': case 'M': menu.classList.contains('open') ? closeMenu() : openMenu(); break;
      default:
    }
  });

  /* ------------------------------------------------------------------ */
  /* Clock: front panel + hero                                           */
  /* ------------------------------------------------------------------ */
  let lastMin = -1;
  function tick() {
    const d = new Date();
    let h = d.getHours() % 12;
    if (h === 0) h = 12;
    const mm = String(d.getMinutes()).padStart(2, '0');
    $('#pTime').textContent = `${h}:${mm}`;
    $('#pDate').textContent = d.toLocaleDateString('en-US', { weekday: 'short', day: '2-digit', month: 'short' }).toUpperCase();
    if (d.getMinutes() !== lastMin) {
      const first = lastMin === -1;
      lastMin = d.getMinutes();
      if (!first) {
        hero.show(timeDigits(d));
        if (slides[cur]?.classList.contains('s3')) editor.renderWord();
      }
    }
  }
  tick();
  setInterval(tick, 1000);

  const fromHash = () => parseInt(location.hash.slice(1), 10);
  addEventListener('hashchange', () => { const h = fromHash(); if (Number.isFinite(h)) go(h - 1); });
  const start = fromHash();
  go(Number.isFinite(start) ? start - 1 : 0);
})();
