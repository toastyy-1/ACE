// draws one plot card: a stack of panels (one per unit) that share an x axis

const PAD = { left: 70, right: 14, top: 18, bottom: 36, gap: 14 };
const FACTORS = { "rad>deg": 180 / Math.PI, "deg>rad": Math.PI / 180, "rad/s>deg/s": 180 / Math.PI, "deg/s>rad/s": Math.PI / 180 };
const KILO = { m: "km", N: "kN", Pa: "kPa", "N m": "kN m" };
const FONT = "11px system-ui, sans-serif";

/** Picks the unit to show values in: display_units first, then km, kN and kPa for large values. plain keeps it as it is. */
function displayUnit(unit, biggest, displayUnits, plain) {
  if (plain) return { unit, k: 1, plain };
  const to = displayUnits[unit], k = FACTORS[`${unit}>${to}`];
  if (k) return { unit: to, k };
  if (KILO[unit] && biggest >= 1e4) return { unit: KILO[unit], k: 1e-3 };
  return { unit, k: 1 };
}

function ticks(lo, hi, count) {
  const raw = (hi - lo) / Math.max(count, 1), p = 10 ** Math.floor(Math.log10(raw));
  const step = p * [1, 2, 5, 10].find(m => m * p >= raw * 0.999);
  const out = [];
  for (let i = Math.ceil(lo / step - 1e-9); i * step <= hi + step * 1e-9; i++) out.push(i * step);
  return { step, values: out };
}

/** Formats a number with enough digits to tell steps of the given size apart. plain never uses 1e+7 for large ones. */
export function format(v, step = Math.abs(v) / 1e4, plain = false) {
  if (!Number.isFinite(v)) return "–";
  if (v === 0) return "0";
  const big = Math.max(Math.abs(v), step);
  if ((big >= 1e7 && !plain) || big < 1e-3) return v.toExponential(Math.min(4, Math.max(1, Math.ceil(Math.log10(Math.abs(v) / step)))));
  return v.toFixed(Math.min(8, Math.max(0, Math.ceil(-Math.log10(step) - 1e-9))));
}

/** Finds the row closest to time t, or -1 if the data doesn't cover it. */
export function rowAt(times, t) {
  let lo = 0, hi = times.length - 1;
  if (hi < 0 || t < times[0] - 1e-6 || t > times[hi] + 1e-6) return -1;
  while (hi - lo > 1) { const mid = (lo + hi) >> 1; if (times[mid] <= t) lo = mid; else hi = mid; }
  return t - times[lo] <= times[hi] - t ? lo : hi;
}

function extent(arrays, keep = () => true) {
  let lo = Infinity, hi = -Infinity;
  arrays.forEach((a, k) => {
    for (let i = 0; i < a.length; i++) {
      const v = a[i];
      if (Number.isFinite(v) && keep(k, i)) { if (v < lo) lo = v; if (v > hi) hi = v; }
    }
  });
  return lo <= hi ? [lo, hi] : null;
}

function padded(range, share, flat = 1) {
  if (!range) return [0, 1];
  const [lo, hi] = range, size = hi - lo;
  // treat rounding noise on a constant as a flat line
  if (size <= 1e-9 * Math.max(Math.abs(lo), Math.abs(hi))) { const p = Math.abs(lo) * 0.1 || flat; return [lo - p, hi + p]; }
  return [lo - size * share, hi + size * share];
}

export class Chart {
  /** hooks: onHover(t or null), onZoom(x range or null) */
  constructor(box, hooks) {
    this.box = box;
    this.hooks = hooks;
    this.main = box.appendChild(document.createElement("canvas"));
    this.over = box.appendChild(document.createElement("canvas"));
    this.over.className = "over";
    this.yZoom = new Map();
    this.panels = [];
    this.observer = new ResizeObserver(() => this.draw());
    this.observer.observe(box);
    box.addEventListener("pointermove", e => this.move(e));
    box.addEventListener("pointerdown", e => this.down(e));
    box.addEventListener("pointerup", e => this.up(e));
    box.addEventListener("pointercancel", () => { this.drag = null; this.drawOver(null); });
    box.addEventListener("pointerleave", () => { if (!this.drag) hooks.onHover(null); });
    box.addEventListener("dblclick", () => { this.yZoom.clear(); hooks.onZoom(null); });
  }

  destroy() { this.observer.disconnect(); }

  /**
   * data: {x: {label, unit, isTime, plain}, series: [{label, unit, color, dash, x, y, t, hidden, plain}],
   *        events: [{t, label}], limit: {unit, y, label} or null, displayUnits}. series.x, y and t have one value per row
   */
  setData(data) {
    this.data = data;
    const units = [...new Set(data.series.map(s => s.unit))];
    this.panels = units.map(unit => {
      const series = data.series.filter(s => s.unit === unit);
      const e = extent(series.map(s => s.y)) ?? [0, 0];
      return { key: unit, series, ...displayUnit(unit, Math.max(-e[0], e[1]), data.displayUnits, series.some(s => s.plain)) };
    });
    const e = extent(data.series.map(s => s.x)) ?? [0, 0];
    this.xUnit = displayUnit(data.x.unit, Math.max(-e[0], e[1]), data.displayUnits, data.x.plain);
    // the first row is one step in, so start the time axis at 0
    const t0 = e[0] > 0 && e[0] < 0.02 * e[1] ? 0 : e[0];
    this.xFull = data.x.isTime && e[1] > e[0] ? [t0, e[1]] : padded(e, 0.03);
    this.box.style.height = `${this.panels.length > 1 ? 60 + 150 * this.panels.length : 260}px`;
    this.draw();
  }

  setZoom(range) { this.xZoom = range; this.draw(); }

  layout(width, height) {
    const n = Math.max(this.panels.length, 1);
    const h = (height - PAD.top - PAD.bottom - PAD.gap * (n - 1)) / n;
    this.area = { x: PAD.left, w: width - PAD.left - PAD.right, y: PAD.top, h: height - PAD.top - PAD.bottom };
    this.xRange = this.xZoom ?? this.xFull;
    const [x0, x1] = this.xRange;
    for (const [i, p] of this.panels.entries()) {
      p.y = PAD.top + i * (h + PAD.gap);
      p.h = h;
      const shown = p.series.some(s => !s.hidden) ? p.series.filter(s => !s.hidden) : p.series;
      const visible = extent(shown.map(s => s.y), (k, r) => shown[k].x[r] >= x0 && shown[k].x[r] <= x1);
      p.range = this.yZoom.get(p.key) ?? padded(visible, 0.06, 1 / p.k);
    }
  }

  px(x) { return this.area.x + (x - this.xRange[0]) / (this.xRange[1] - this.xRange[0]) * this.area.w; }
  py(p, y) { return p.y + p.h - (y - p.range[0]) / (p.range[1] - p.range[0]) * p.h; }
  xAt(px) { return this.xRange[0] + (px - this.area.x) / this.area.w * (this.xRange[1] - this.xRange[0]); }
  yAt(p, py) { return p.range[0] + (p.y + p.h - py) / p.h * (p.range[1] - p.range[0]); }

  prepare(canvas) {
    const { clientWidth: w, clientHeight: h } = this.box, dpr = window.devicePixelRatio || 1;
    canvas.width = Math.round(w * dpr);
    canvas.height = Math.round(h * dpr);
    const g = canvas.getContext("2d");
    g.scale(dpr, dpr);
    return g;
  }

  draw() {
    if (!this.data || !this.box.clientWidth) return;
    this.layout(this.box.clientWidth, this.box.clientHeight);
    this.paint(this.prepare(this.main));
    this.drawOver(null);
  }

  paint(g) {
    const css = getComputedStyle(document.documentElement), color = n => css.getPropertyValue(`--${n}`).trim();
    const { x, w } = this.area, k = this.xUnit.k;
    this.color = color;
    g.font = FONT;
    g.lineWidth = 1;

    const xt = ticks(this.xRange[0] * k, this.xRange[1] * k, w / 90);
    for (const p of this.panels) {
      const yt = ticks(p.range[0] * p.k, p.range[1] * p.k, p.h / 38);
      g.strokeStyle = color("grid");
      g.beginPath();
      for (const v of xt.values) { const a = Math.round(this.px(v / k)) + 0.5; g.moveTo(a, p.y); g.lineTo(a, p.y + p.h); }
      for (const v of yt.values) { const a = Math.round(this.py(p, v / p.k)) + 0.5; g.moveTo(x, a); g.lineTo(x + w, a); }
      g.stroke();
      g.strokeStyle = color("line");
      g.strokeRect(x + 0.5, p.y + 0.5, w - 1, p.h - 1);
      g.fillStyle = color("text-2");
      g.textAlign = "right";
      g.textBaseline = "middle";
      for (const v of yt.values) g.fillText(format(v, yt.step, p.plain), x - 6, this.py(p, v / p.k));
      if (p.unit) {
        g.save();
        g.translate(10, p.y + p.h / 2);
        g.rotate(-Math.PI / 2);
        g.textAlign = "center";
        g.fillText(p.unit, 0, 0);
        g.restore();
      }
    }

    g.textAlign = "center";
    g.textBaseline = "top";
    const bottom = this.area.y + this.area.h;
    for (const v of xt.values) g.fillText(format(v, xt.step, this.xUnit.plain), this.px(v / k), bottom + 5);
    g.fillText(this.data.x.label + (this.xUnit.unit ? ` (${this.xUnit.unit})` : ""), x + w / 2, bottom + 20);

    if (this.data.x.isTime) this.paintEventLines(g);
    for (const p of this.panels) {
      g.save();
      g.beginPath();
      g.rect(x, p.y, w, p.h);
      g.clip();
      for (const s of p.series) if (!s.hidden) this.paintLine(g, p, s);
      if (!this.data.x.isTime) this.paintEventDots(g, p);
      if (this.data.limit?.unit === p.key) this.paintLimit(g, p, this.data.limit);
      g.restore();
    }
  }

  paintLine(g, p, s) {
    g.strokeStyle = this.color(s.color);
    g.lineWidth = 1.75;
    g.lineJoin = "round";
    g.setLineDash(s.dash);
    g.beginPath();
    let pen = false, lastX = 0, lastY = 0;
    for (let i = 0; i < s.y.length; i++) {
      const a = this.px(s.x[i]), b = this.py(p, s.y[i]);
      if (!Number.isFinite(a) || !Number.isFinite(b)) { pen = false; continue; }
      if (pen && Math.abs(a - lastX) < 0.4 && Math.abs(b - lastY) < 0.4) continue;
      // canvas misdraws coordinates that are far outside of it
      const y = Math.max(-1e5, Math.min(1e5, b));
      if (pen) g.lineTo(a, y); else g.moveTo(a, y);
      pen = true; lastX = a; lastY = b;
    }
    g.stroke();
    g.setLineDash([]);
  }

  paintLimit(g, p, { y, label }) {
    const { x, w } = this.area, b = Math.round(this.py(p, y)) + 0.5;
    g.strokeStyle = g.fillStyle = this.color("bad");
    g.lineWidth = 1;
    g.setLineDash([6, 4]);
    g.beginPath();
    g.moveTo(x, b);
    g.lineTo(x + w, b);
    g.stroke();
    g.setLineDash([]);
    g.textAlign = "right";
    g.textBaseline = "bottom";
    g.fillText(label, x + w - 6, b - 2);
  }

  paintEventLines(g) {
    const { x, w } = this.area;
    let labelEnd = -Infinity;
    g.textAlign = "left";
    g.textBaseline = "alphabetic";
    for (const e of this.data.events) {
      const a = Math.round(this.px(e.t)) + 0.5;
      if (a < x || a > x + w) continue;
      g.strokeStyle = this.color("text-2");
      g.globalAlpha = 0.6;
      g.setLineDash([3, 3]);
      g.beginPath();
      for (const p of this.panels) { g.moveTo(a, p.y); g.lineTo(a, p.y + p.h); }
      g.stroke();
      g.setLineDash([]);
      g.globalAlpha = 1;
      // labels sit above the plot, and are left out where they would overlap
      const width = g.measureText(e.label).width, left = Math.min(a - 2, x + w - width);
      if (left > labelEnd + 6) {
        g.fillStyle = this.color("text-2");
        g.fillText(e.label, left, this.area.y - 5);
        labelEnd = left + width;
      }
    }
  }

  paintEventDots(g, p) {
    const s = p.series.find(q => !q.hidden);
    if (!s) return;
    const taken = [];
    g.textAlign = "left";
    g.textBaseline = "middle";
    for (const e of this.data.events) {
      const i = rowAt(s.t, e.t);
      if (i < 0) continue;
      const a = this.px(s.x[i]), b = this.py(p, s.y[i]);
      if (!Number.isFinite(a) || !Number.isFinite(b)) continue;
      this.dot(g, a, b, this.color("text-2"), 3);
      const width = g.measureText(e.label).width, left = a + 8 + width > this.area.x + this.area.w ? a - 8 - width : a + 8;
      if (taken.some(q => Math.abs(q.b - b) < 13 && left < q.right && left + width > q.left)) continue;
      taken.push({ left, right: left + width, b });
      g.lineWidth = 4;
      g.strokeStyle = this.color("surface");
      g.strokeText(e.label, left, b);
      g.fillStyle = this.color("text-2");
      g.fillText(e.label, left, b);
    }
  }

  dot(g, a, b, color, r = 4) {
    g.beginPath();
    g.arc(a, b, r, 0, 2 * Math.PI);
    g.fillStyle = color;
    g.fill();
    g.lineWidth = 2;
    g.strokeStyle = this.color("surface");
    g.stroke();
  }

  /** Marks time t on the plot, and returns the values there (null where there is no data). */
  drawOver(t) {
    if (!this.area || !this.color) return [];
    const g = this.prepare(this.over), { x, w } = this.area;
    if (t !== null && this.data.x.isTime && t >= this.xRange[0] && t <= this.xRange[1]) {
      const a = Math.round(this.px(t)) + 0.5;
      g.strokeStyle = this.color("text-2");
      g.beginPath();
      for (const p of this.panels) { g.moveTo(a, p.y); g.lineTo(a, p.y + p.h); }
      g.stroke();
    }
    const values = this.data.series.map(s => {
      const p = this.panels.find(q => q.series.includes(s)), i = t === null ? -1 : rowAt(s.t, t);
      if (i < 0) return null;
      const a = this.px(s.x[i]), b = this.py(p, s.y[i]);
      if (!s.hidden && a >= x - 1 && a <= x + w + 1 && b >= p.y - 1 && b <= p.y + p.h + 1) this.dot(g, a, b, this.color(s.color));
      return { x: s.x[i] * this.xUnit.k, y: s.y[i] * p.k, xUnit: this.xUnit.unit, unit: p.unit, plain: p.plain, xPlain: this.xUnit.plain };
    });
    if (this.drag?.moved) {
      const r = this.selection();
      g.fillStyle = this.color("accent");
      g.globalAlpha = 0.15;
      g.fillRect(r.x, r.y, r.w, r.h);
      g.globalAlpha = 1;
    }
    return values;
  }

  /** Dragged rectangle. A mostly flat or mostly upright drag covers the whole other axis. */
  selection() {
    const { x0, y0, x1, y1, panel: p } = this.drag;
    let x = Math.min(x0, x1), y = Math.min(y0, y1), w = Math.abs(x1 - x0), h = Math.abs(y1 - y0);
    const zoomX = w >= 12, zoomY = h >= 25;
    if (!zoomX && zoomY) { x = this.area.x; w = this.area.w; }
    if (!zoomY) { y = this.area.y; h = this.area.h; }
    return { x, y, w, h, zoomX, zoomY, p };
  }

  /** Time of the closest point: by x on time plots, by distance on the others. */
  nearest(mx, my, panel) {
    if (this.data.x.isTime) return this.xAt(mx);
    let best = Infinity, t = null;
    for (const s of panel.series) {
      if (s.hidden) continue;
      for (let i = 0; i < s.y.length; i++) {
        const d = (this.px(s.x[i]) - mx) ** 2 + (this.py(panel, s.y[i]) - my) ** 2;
        if (d < best) { best = d; t = s.t[i]; }
      }
    }
    return t;
  }

  /** Mouse position kept inside the plot area, and the panel under it. */
  locate(e) {
    const r = this.box.getBoundingClientRect(), { x, w, y, h } = this.area;
    const mx = e.clientX - r.left, my = e.clientY - r.top;
    const panel = this.panels.find(p => my <= p.y + p.h + PAD.gap / 2) ?? this.panels.at(-1);
    return { mx: Math.max(x, Math.min(x + w, mx)), my: Math.max(y, Math.min(y + h, my)), panel };
  }

  move(e) {
    if (!this.panels.length || !this.area) return;
    const { mx, my, panel } = this.locate(e);
    if (this.drag) {
      const d = this.drag, p = d.panel;
      d.x1 = mx;
      d.y1 = Math.max(p.y, Math.min(p.y + p.h, my));
      d.moved ||= Math.hypot(d.x1 - d.x0, d.y1 - d.y0) > 5;
    }
    this.hooks.onHover(this.nearest(mx, my, panel));
  }

  down(e) {
    if (e.button !== 0 || !this.panels.length || !this.area) return;
    const { mx, my, panel } = this.locate(e);
    this.box.setPointerCapture(e.pointerId);
    this.drag = { x0: mx, y0: my, x1: mx, y1: my, panel, moved: false };
  }

  up() {
    if (!this.drag) return;
    const r = this.selection(), moved = this.drag.moved;
    const x = [this.xAt(r.x), this.xAt(r.x + r.w)], y = r.zoomY && [this.yAt(r.p, r.y + r.h), this.yAt(r.p, r.y)];
    this.drag = null;
    if (moved && r.zoomY) this.yZoom.set(r.p.key, y);
    if (moved && r.zoomX) this.hooks.onZoom(x);
    else this.draw();
  }

  /** Saves the plot with its title and legend as a PNG. */
  save(title, filename) {
    const scale = 2, w = this.box.clientWidth, h = this.box.clientHeight, top = 48;
    const canvas = document.createElement("canvas");
    canvas.width = w * scale;
    canvas.height = (h + top) * scale;
    const g = canvas.getContext("2d");
    g.scale(scale, scale);
    g.fillStyle = this.color("surface");
    g.fillRect(0, 0, w, h + top);
    g.fillStyle = this.color("text");
    g.font = "600 15px system-ui, sans-serif";
    g.fillText(title, 12, 20);
    g.font = FONT;
    let x = 12;
    for (const s of this.data.series.filter(q => !q.hidden)) {
      g.strokeStyle = this.color(s.color);
      g.lineWidth = 2;
      g.setLineDash(s.dash);
      g.beginPath(); g.moveTo(x, 36); g.lineTo(x + 18, 36); g.stroke();
      g.setLineDash([]);
      g.fillText(s.label, x + 24, 40);
      x += 40 + g.measureText(s.label).width;
    }
    g.translate(0, top);
    this.paint(g);
    const a = document.createElement("a");
    a.href = canvas.toDataURL("image/png");
    a.download = filename;
    a.click();
  }
}
