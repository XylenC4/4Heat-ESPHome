/* Heating chart card: temperatures as curves, on/off outputs as dashed step lines in the same plot
   (off = 10 % of the plot height, on = 90 %), without a scale of their own. An output with "open" and "close"
   entities is a mixer without position feedback: its position is estimated from the pulses, once starting at 0 %
   and once at 100 %; both stop at the ends and so come together. The band between them is what is not known yet.
   "references" are other sensors drawn between their own lowest (10 %) and highest value (90 %) of the period. */
(() => {
/* Texts in the language of the user's Home Assistant profile; English if a language or a text is missing.
   In heating.yaml "t:key" stands for one of these texts. States (on, off, unavailable) come from Home Assistant. */
const TEXT = {
  en: { title: 'Temperatures and outputs, last 24 hours', t1: 'T1 outside', t2: 'T2 buffer bottom', t3: 'T3 buffer middle', t4: 'T4 heating flow', t5: 'T5 buffer top', b2: 'T2 boiler bottom', b3: 'T3 boiler middle', b5: 'T5 boiler top',
    p3: 'P3 mixer opens', p4: 'P4 mixer closes', p5: 'P5 burner request (unconfirmed)', p6: 'P6 heating pump', pump: 'Heating pump', opens: 'Mixer opens', closes: 'Mixer closes', burner: 'Burner request (unconfirmed)',
    circuit: 'Heating circuit', mixer: 'Mixer position (estimated)', unknown: 'not known yet', toggle: 'Click: show or hide', failed: 'History could not be loaded: ' },
  de: { title: 'Temperaturen und Ausgänge, letzte 24 Stunden', t1: 'T1 Außen', t2: 'T2 Puffer unten', t3: 'T3 Puffer Mitte', t4: 'T4 Heizungsvorlauf', t5: 'T5 Puffer oben', b2: 'T2 Kessel unten', b3: 'T3 Kessel Mitte', b5: 'T5 Kessel oben',
    p3: 'P3 Mischer öffnet', p4: 'P4 Mischer schließt', p5: 'P5 Brenneranforderung (unbestätigt)', p6: 'P6 Heizungspumpe', pump: 'Heizungspumpe', opens: 'Mischer öffnet', closes: 'Mischer schließt', burner: 'Brenneranforderung (unbestätigt)',
    circuit: 'Heizkreis', mixer: 'Mischerstellung (geschätzt)', unknown: 'noch unbekannt', toggle: 'Klick: ein- oder ausblenden', failed: 'Verlauf konnte nicht geladen werden: ' },
  fr: { title: 'Températures et sorties, dernières 24 heures', t1: 'T1 extérieur', t2: 'T2 ballon tampon bas', t3: 'T3 ballon tampon milieu', t4: 'T4 départ chauffage', t5: 'T5 ballon tampon haut', b2: 'T2 chaudière bas', b3: 'T3 chaudière milieu', b5: 'T5 chaudière haut',
    p3: 'P3 vanne mélangeuse ouvre', p4: 'P4 vanne mélangeuse ferme', p5: 'P5 demande brûleur (non confirmé)', p6: 'P6 pompe de chauffage', pump: 'Pompe de chauffage', opens: 'Vanne mélangeuse ouvre', closes: 'Vanne mélangeuse ferme', burner: 'Demande brûleur (non confirmé)',
    circuit: 'Circuit de chauffage', mixer: 'Position de la vanne (estimée)', unknown: 'pas encore connue', toggle: 'Clic : afficher ou masquer', failed: "Impossible de charger l'historique : " },
  it: { title: 'Temperature e uscite, ultime 24 ore', t1: 'T1 esterna', t2: 'T2 puffer basso', t3: 'T3 puffer centro', t4: 'T4 mandata riscaldamento', t5: 'T5 puffer alto', b2: 'T2 caldaia basso', b3: 'T3 caldaia centro', b5: 'T5 caldaia alto',
    p3: 'P3 miscelatrice apre', p4: 'P4 miscelatrice chiude', p5: 'P5 richiesta bruciatore (non confermato)', p6: 'P6 pompa riscaldamento', pump: 'Pompa riscaldamento', opens: 'Miscelatrice apre', closes: 'Miscelatrice chiude', burner: 'Richiesta bruciatore (non confermato)',
    circuit: 'Circuito di riscaldamento', mixer: 'Posizione miscelatrice (stimata)', unknown: 'non ancora nota', toggle: 'Clic: mostra o nascondi', failed: 'Impossibile caricare lo storico: ' },
};
const lang = h => (h && ((h.locale && h.locale.language) || h.language)) || 'en';
const text = (h, k) => { const l = lang(h); return (TEXT[l] || TEXT[l.split('-')[0]] || TEXT.en)[k] || TEXT.en[k] || k; };
const fill = (h, x) => typeof x === 'string' ? (x.startsWith('t:') ? text(h, x.slice(2)) : x) : Array.isArray(x) ? x.map(y => fill(h, y)) : x && typeof x === 'object' ? Object.fromEntries(Object.entries(x).map(([k, v]) => [k, fill(h, v)])) : x;
const LIGHT = ['#257de0', '#f47230', '#00b894', '#f2a600', '#ee7fac', '#008a17', '#ec4647', '#6a4ce2', '#7a7a7a'];
const DARK = ['#338ced', '#e76624', '#00a888', '#d28e05', '#e24d8b', '#0aac23', '#eb6263', '#9887ef', '#a5a5a5'];
const NS = 'http://www.w3.org/2000/svg';
const el = (n, a, p, t) => { const e = document.createElementNS(NS, n); for (const k in a) e.setAttribute(k, a[k]); if (t !== undefined) e.textContent = t; if (p) p.appendChild(e); return e; };
const div = (c, p, t) => { const e = document.createElement('div'); e.className = c; if (t !== undefined) e.textContent = t; if (p) p.appendChild(e); return e; };
class HeatingChart extends HTMLElement {
  setConfig(c) {
    if (!Array.isArray(c.sensors) || !c.sensors.length) throw new Error('sensors missing');
    this._c = c; this._h = c.hours_to_show || 24;
    this._s = [...c.sensors.map(x => ({ ...x, bin: false })), ...(c.outputs || []).map(x => ({ ...x, bin: true })), ...(c.references || []).map(x => ({ ...x, bin: false, ref: true }))].map((x, i) => ({ ...x, i, d: [], hide: !!x.hidden }));
    this._l = []; for (const s of this._s) { if (s.open) { s.o1 = { entity: s.open, d: [] }; s.c1 = { entity: s.close, d: [] }; this._l.push(s.o1, s.c1); } else this._l.push(s); }
    this._built = false; this._loaded = false; if (this._hass) this._start();
  }
  set hass(h) {
    const first = !this._hass; this._hass = h; if (!this._c) return;
    if (first || !this._built) { this._start(); return; }
    let ch = false;
    for (const s of this._l) { const o = h.states[s.entity]; if (o && o !== s.o) { s.o = o; this._add(s, Date.parse(o.last_updated), o.state); ch = true; } }
    const dark = !!(h.themes && h.themes.darkMode); if (dark !== this._dark) { this._dark = dark; ch = true; }
    if (ch) this._draw();
  }
  getCardSize() { return 7; }
  connectedCallback() { if (this._hass && this._c) this._start(); }
  disconnectedCallback() { clearInterval(this._t); this._t = 0; if (this._ro) this._ro.disconnect(); this._ro = null; }
  _add(s, t, v) { const l = s.d[s.d.length - 1]; if (l && t < l.t) return; if (l && l.v === v) return; s.d.push({ t, v }); }
  _start() {
    if (!this._built) this._build();
    this._dark = !!(this._hass.themes && this._hass.themes.darkMode);
    if (!this._ro) { this._ro = new ResizeObserver(() => this._draw()); this._ro.observe(this._plot); }
    if (!this._t) { let n = 0; this._t = setInterval(() => { n++; if (!this._loaded || n % 10 === 0) this._load(); else this._draw(); }, 60000); this._load(); }
  }
  async _load() {
    if (this._busy) return; this._busy = true;
    try {
      const end = Date.now(), get = (l, h) => !l.length ? {} : this._hass.callWS({ type: 'history/history_during_period', start_time: new Date(end - h * 3600e3).toISOString(), end_time: new Date(end).toISOString(), entity_ids: l.map(s => s.entity), minimal_response: true, no_attributes: true, significant_changes_only: false });
      const mix = this._l.filter(x => !this._s.includes(x));      /* pulses: two days more, to find the position */
      const [r1, r2] = await Promise.all([get(this._l.filter(x => this._s.includes(x)), this._h), get(mix, this._h + 48)]), r = { ...r1, ...r2 };
      for (const s of this._l) {
        s.d = []; for (const p of r[s.entity] || []) this._add(s, (p.lu || p.lc) * 1000, p.s);
        const o = this._hass.states[s.entity]; s.o = o; if (o) this._add(s, Date.parse(o.last_updated), o.state);
      }
      this._loaded = true; this._msg.textContent = '';
    } catch (e) { this._msg.textContent = text(this._hass, 'failed') + (e && e.message || e); }
    this._busy = false; this._draw();
  }
  _build() {
    this._built = true; const root = this.shadowRoot || this.attachShadow({ mode: 'open' }); root.textContent = '';
    const st = document.createElement('style'); st.textContent = `
      ha-card{display:block;padding:16px;--ink:var(--primary-text-color,#191919);--ink2:var(--secondary-text-color,#666)}
      .title{font-size:18px;color:var(--ink);margin-bottom:8px}.plot{position:relative;height:300px;touch-action:pan-y;outline-offset:2px}
      svg{display:block;width:100%;height:100%}svg text{fill:var(--ink2);font-size:12px;font-family:inherit}
      .legend{display:flex;flex-wrap:wrap;gap:4px 16px;margin-top:8px}.legend button{display:flex;align-items:center;gap:6px;border:0;background:none;padding:4px 0;font:inherit;font-size:13px;color:var(--ink2);cursor:pointer}
      .legend button[aria-pressed=false]{opacity:.4}.legend b,.tip b{color:var(--ink);font-weight:600}.key{width:18px;height:0;border-top:2px solid;flex:none}.key.bin{border-top-style:dashed}
      .tip{position:absolute;top:4px;pointer-events:none;display:none;background:var(--card-background-color,#fff);border:1px solid var(--divider-color,#ddd);border-radius:8px;padding:8px 10px;font-size:12px;color:var(--ink2);z-index:2;white-space:nowrap}
      .tip .r{display:flex;align-items:center;gap:6px;line-height:1.5}.tip b{min-width:44px}.msg{font-size:12px;color:var(--error-color,#c00)}`;
    const card = document.createElement('ha-card'); root.append(st, card);
    if (this._c.title) div('title', card, this._c.title);
    this._plot = div('plot', card); this._plot.tabIndex = 0; this._plot.setAttribute('role', 'img'); this._plot.setAttribute('aria-label', this._c.title || 'Heating chart');
    this._svg = el('svg', {}, this._plot); this._tip = div('tip', this._plot); this._msg = div('msg', card); this._leg = div('legend', card);
    for (const s of this._s) {
      const b = document.createElement('button'); b.setAttribute('aria-pressed', String(!s.hide)); b.title = text(this._hass, 'toggle');
      s.k = div('key' + (s.bin && !s.open ? ' bin' : ''), b); b.append(s.name + ' '); s.b = document.createElement('b'); b.append(s.b);
      b.onclick = () => { s.hide = !s.hide; b.setAttribute('aria-pressed', String(!s.hide)); this._draw(); }; this._leg.append(b);
    }
    this._plot.onpointermove = e => this._hover(e.clientX - this._plot.getBoundingClientRect().left);
    this._plot.onpointerleave = this._plot.onblur = () => this._hover(null);
    this._plot.onkeydown = e => { const d = { ArrowLeft: -8, ArrowRight: 8 }[e.key]; if (d && this._g) { e.preventDefault(); this._hover(Math.min(this._g.R, Math.max(this._g.L, (this._hx == null ? this._g.R : this._hx) + d))); } };
  }
  _color(s) { return s.ref ? (this._dark ? '#84b9f3' : '#0f4a96') : (this._dark ? DARK : LIGHT)[s.i % 9]; }
  _state(s, v) { const h = this._hass, o = h && h.states[s.entity]; try { if (o && h.formatEntityState) return h.formatEntityState(o, v); } catch (e) { /* plain state */ } return v; }
  _num(v) { return v === '' || v == null || isNaN(v) ? null : +v; }
  _val(s, v) { if (s.open) { if (!v) return '–'; const d = (v.hi - v.lo) / 2; return d > 30 ? text(this._hass, 'unknown') : '≈ ' + Math.round((v.lo + v.hi) / 2) + ' %' + (d >= 1 ? ' ± ' + Math.round(d) : ''); } return v == null || v === 'unavailable' || v === 'unknown' ? '–' : s.bin ? this._state(s, v) : s.ref ? (this._num(v) == null ? '–' : this._num(v).toLocaleString(lang(this._hass), { minimumFractionDigits: 1, maximumFractionDigits: 1 }) + ' ' + (s.unit || '')) : (this._num(v) == null ? '–' : this._num(v) + ' °C'); }
  /* position over time: [{ t, v: { lo, hi } }] */
  _pos(s, now) {
    const step = s.pulse_seconds || 4, full = s.travel_seconds || 90, lag = 2, ev = [];
    for (const [q, dir] of [[s.o1, 1], [s.c1, -1]]) q.d.forEach((p, i) => {
      const e = i + 1 < q.d.length ? q.d[i + 1].t : now, sec = (e - p.t) / 1000;
      if (p.v === 'on') ev.push({ t: e, a: dir * Math.max(step, sec - lag) / full * 100, b: 0 });      /* seen 2 s longer than it is: polling */
      else if (p.v !== 'off') ev.push({ t: e, a: 0, b: sec / 64 * step / full * 100 });                /* no data: up to one pulse per 64 s missed */
    });
    const t0 = Math.min(...[s.o1, s.c1].map(q => q.d.length ? q.d[0].t : Infinity)); if (t0 === Infinity) return [];
    ev.sort((x, y) => x.t - y.t); let lo = 0, hi = 100; const c = v => Math.min(100, Math.max(0, v)), out = [{ t: t0, v: { lo, hi } }];
    for (const x of ev) { lo = c(lo + x.a - x.b); hi = c(hi + x.a + x.b); out.push({ t: x.t, v: { lo, hi } }); }
    return out;
  }
  _at(s, t) { let r = null; for (const p of s.d) { if (p.t > t) break; r = p.v; } return r; }
  _draw() { if (this._raf) return; this._raf = requestAnimationFrame(() => { this._raf = 0; this._render(); }); }
  _render() {
    const W = this._plot.clientWidth, H = this._plot.clientHeight; if (W < 80) return;
    const L = 40, R = W - 12, T = 8, B = H - 24, t1 = Date.now(), t0 = t1 - this._h * 3600e3, svg = this._svg; svg.textContent = ''; svg.setAttribute('viewBox', `0 0 ${W} ${H}`);
    let lo = Infinity, hi = -Infinity;
    for (const s of this._s) if (s.open) s.d = this._pos(s, t1);
    for (const s of this._s) if (s.ref) { const n = s.d.filter((q, i) => (i + 1 < s.d.length ? s.d[i + 1].t : t1) >= t0).map(q => this._num(q.v)).filter(x => x != null); s.mn = n.reduce((a, b) => Math.min(a, b), Infinity); s.mx = n.reduce((a, b) => Math.max(a, b), -Infinity); }
    for (const s of this._s) if (!s.bin && !s.ref && !s.hide) for (const p of s.d) { const n = this._num(p.v); if (n != null) { lo = Math.min(lo, n); hi = Math.max(hi, n); } }
    if (lo > hi) { lo = 0; hi = 100; }
    const step = [1, 2, 5, 10, 20, 50, 100, 200].find(x => (hi - lo) / x <= 5) || 500; lo = Math.floor(lo / step) * step; hi = Math.ceil(hi / step) * step; if (hi === lo) hi += step;
    const X = t => L + (Math.max(t, t0) - t0) / (t1 - t0) * (R - L), Y = v => B - (v - lo) / (hi - lo) * (B - T), grid = this._dark ? '#303030' : '#e7e7e7';
    for (let v = lo; v <= hi + 1e-9; v += step) { el('line', { x1: L, x2: R, y1: Y(v), y2: Y(v), stroke: grid }, svg); el('text', { x: L - 6, y: Y(v) + 4, 'text-anchor': 'end' }, svg, v + '°'); }
    const hs = [1, 2, 3, 4, 6, 12, 24].find(h => (R - L) / (this._h / h) >= 60) || 24, d = new Date(t0); d.setMinutes(0, 0, 0); d.setHours(d.getHours() + 1);
    for (; +d <= t1; d.setHours(d.getHours() + 1)) if (d.getHours() % hs === 0) { const x = X(+d); if (x > L + 14 && x < R - 14) el('text', { x, y: H - 6, 'text-anchor': 'middle' }, svg, String(d.getHours()).padStart(2, '0') + ':00'); }
    const nb = this._s.filter(s => s.bin).length; let k = 0;
    for (const s of this._s) {
      const off = s.bin ? (k++ - (nb - 1) / 2) * 3 : 0;       /* 3 px apart, so equal states do not hide each other */
      const yp = q => B - (.1 + .8 * q / 100) * (B - T);
      s.y = v => { if (s.open) return v && v.hi - v.lo <= 60 ? yp((v.lo + v.hi) / 2) : null; if (s.ref) { const n = this._num(v); return n == null ? null : yp(s.mx > s.mn ? Math.min(1, Math.max(0, (n - s.mn) / (s.mx - s.mn))) * 100 : 0); } if (s.bin) return v === 'on' ? B - .9 * (B - T) + off : v === 'off' ? B - .1 * (B - T) + off : null; const n = this._num(v); return n == null ? null : Y(n); };
      const c = this._color(s); s.k.style.borderColor = c; s.b.textContent = this._val(s, s.d.length ? s.d[s.d.length - 1].v : null); if (s.hide) continue;
      if (s.open && s.d.length) {
        let u = '', w = []; s.d.forEach((q, i) => { const e = i + 1 < s.d.length ? s.d[i + 1].t : t1; if (e < t0) return; const a = X(q.t).toFixed(1), b = X(e).toFixed(1); u += (u ? 'L' : 'M') + a + ' ' + yp(q.v.hi).toFixed(1) + 'H' + b; w.push('L' + b + ' ' + yp(q.v.lo).toFixed(1) + 'H' + a); });
        if (s.d.some((q, i) => (i + 1 < s.d.length ? s.d[i + 1].t : t1) >= t0 && q.v.hi - q.v.lo > 2)) el('path', { d: u + w.reverse().join('') + 'Z', fill: c, 'fill-opacity': .12, class: 'band' }, svg);
      }
      if (s.ref) { let u = ''; s.d.forEach((q, i) => { const e = i + 1 < s.d.length ? s.d[i + 1].t : t1, y = s.y(q.v); if (e < t0 || y == null) return; u += 'M' + X(q.t).toFixed(1) + ' ' + yp(0).toFixed(1) + 'V' + y.toFixed(1) + 'H' + X(e).toFixed(1) + 'V' + yp(0).toFixed(1) + 'Z'; }); if (u) el('path', { d: u, fill: c, 'fill-opacity': .15, class: 'band' }, svg); }
      let p = '', open = false; s.d.forEach((q, i) => {
        const e = i + 1 < s.d.length ? s.d[i + 1].t : t1; if (e < t0) return; const y = s.y(q.v); if (y == null) { open = false; return; }
        p += (open ? 'V' + y.toFixed(1) : 'M' + X(q.t).toFixed(1) + ' ' + y.toFixed(1)) + 'H' + X(e).toFixed(1); open = true; });
      if (p) el('path', { d: p, fill: 'none', stroke: c, 'stroke-width': s.ref ? 1.25 : s.bin ? 1.75 : 2, 'stroke-linejoin': 'round', ...(s.bin && !s.open ? { 'stroke-dasharray': '6 3' } : {}) }, svg);
    }
    this._cross = el('g', {}, svg); this._g = { L, R, T, B, t0, t1, W, X }; if (this._hx != null) this._hover(this._hx);
  }
  _hover(x) {
    const g = this._g; if (!g) return; this._cross.textContent = ''; if (x == null || x < g.L - 8 || x > g.R + 8) { this._hx = null; this._tip.style.display = 'none'; return; }
    x = Math.min(g.R, Math.max(g.L, x)); this._hx = x; const t = g.t0 + (x - g.L) / (g.R - g.L) * (g.t1 - g.t0);
    el('line', { x1: x, x2: x, y1: g.T, y2: g.B, stroke: this._dark ? '#777' : '#999' }, this._cross);
    const tip = this._tip; tip.textContent = ''; div('', tip, new Date(t).toLocaleString(lang(this._hass), { weekday: 'short', hour: '2-digit', minute: '2-digit', hour12: false }));
    for (const s of this._s) { if (s.hide) continue; const v = this._at(s, t), y = s.y(v); if (y != null) el('circle', { cx: x, cy: y, r: 4, fill: this._color(s), stroke: 'var(--card-background-color,#fff)', 'stroke-width': 2 }, this._cross);
      const r = div('r', tip); div('key' + (s.bin && !s.open ? ' bin' : ''), r).style.borderColor = this._color(s); const b = document.createElement('b'); b.textContent = this._val(s, v); r.append(b, s.name); }
    tip.style.display = 'block'; const w = tip.offsetWidth; tip.style.left = (x + 14 + w > g.W ? Math.max(0, x - 14 - w) : x + 14) + 'px';
  }
}
/* Wraps any card and replaces "t:key" in its configuration by the text in the user's language. */
class HeatingTranslate extends HTMLElement {
  setConfig(c) { if (!c.card) throw new Error('card missing'); this._c = c; this._l = null; if (this._hass) this._make(); }
  set hass(h) { this._hass = h; if (this._c && this._l !== lang(h)) this._make(); else if (this._e) this._e.hass = h; }
  getCardSize() { return this._e && this._e.getCardSize ? this._e.getCardSize() : 12; }
  async _make() {
    const l = this._l = lang(this._hass), c = this._c, helpers = await window.loadCardHelpers(); if (l !== this._l || c !== this._c) return;
    const e = helpers.createCardElement(fill(this._hass, c.card)); e.hass = this._hass;
    e.addEventListener('ll-rebuild', ev => { ev.stopPropagation(); this._make(); }, { once: true });
    this._e = e; this.style.display = 'block'; this.replaceChildren(e);
  }
}
if (!customElements.get('heating-translate-card')) customElements.define('heating-translate-card', HeatingTranslate);
if (!customElements.get('heating-chart-card')) customElements.define('heating-chart-card', HeatingChart);
})();
