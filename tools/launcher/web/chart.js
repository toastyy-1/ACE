// draws one plot card: a stack of panels (one per unit) that share an x axis

import { h, attempt, download } from "./ui.js";

const PAD = { left: 70, right: 14, top: 18, bottom: 36, gap: 14 };
const FACTORS = { "rad>deg": 180 / Math.PI, "deg>rad": Math.PI / 180, "rad/s>deg/s": 180 / Math.PI, "deg/s>rad/s": Math.PI / 180 };
const KILO = { m: "km", N: "kN", Pa: "kPa", "N m": "kN m" };
const FONT = "11px system-ui, sans-serif";
const WIDTH = 1.75, DOT = 4; // of a line and a dot, in px
const REACH = 24; // how close in px the mouse has to be to a point to count as on it

/** Picks the unit to show values in: display_units first, then km, kN and kPa for large values. plain keeps it as it is. */
export function displayUnit(unit, biggest, displayUnits = {}, plain = false) {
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

const axisLabel = (text, unit) => text && unit ? `${text} (${unit})` : text || unit;

/** Formats a number with enough digits to tell steps of the given size apart. plain never uses 1e+7 for large ones. */
export function format(v, step = Math.abs(v) / 1e4, plain = false) {
  if (!Number.isFinite(v)) return "–";
  if (v === 0) return "0";
  const big = Math.max(Math.abs(v), step);
  if ((big >= 1e7 && !plain) || big < 1e-3) return v.toExponential(Math.min(4, Math.max(1, Math.ceil(Math.log10(Math.abs(v) / step)))));
  return v.toFixed(Math.min(8, Math.max(0, Math.ceil(-Math.log10(step) - 1e-9))));
}

/** A value with its unit as text, in the unit the plots would use for it. */
export function quantity(v, unit, displayUnits, plain) {
  if (!Number.isFinite(v)) return "–";
  const d = displayUnit(unit, Math.abs(v), displayUnits, plain);
  return `${format(v * d.k, undefined, d.plain)} ${d.unit}`.trim();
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
  /**
   * hooks: onHover(t or null, hit), onZoom(x range or null), onPick(series, index) for clicks.
   * hit is the {series, index} under the mouse, or null
   */
  constructor(box, hooks) {
    this.box = box;
    this.hooks = hooks;
    this.main = box.appendChild(document.createElement("canvas"));
    this.over = box.appendChild(document.createElement("canvas"));
    this.over.className = "over";
    this.yZoom = new Map();
    this.unzoom = box.appendChild(Object.assign(document.createElement("button"), { type: "button", className: "unzoom", textContent: "Reset zoom", hidden: true, onclick: () => this.resetZoom() }));
    for (const type of ["pointerdown", "dblclick"]) this.unzoom.addEventListener(type, e => e.stopPropagation());
    this.panels = [];
    this.observer = new ResizeObserver(() => this.draw());
    this.observer.observe(box);
    this.onTheme = () => this.draw(); // the colours are painted, so css can't change them
    addEventListener("themechange", this.onTheme);
    box.addEventListener("pointermove", e => this.move(e));
    box.addEventListener("pointerdown", e => this.down(e));
    box.addEventListener("pointerup", e => this.up(e));
    box.addEventListener("pointercancel", () => { this.drag = null; this.drawOver(null); });
    box.addEventListener("pointerleave", () => { if (!this.drag) hooks.onHover(null, null); });
    box.addEventListener("dblclick", () => this.resetZoom());
  }

  destroy() { this.observer.disconnect(); removeEventListener("themechange", this.onTheme); }

  /**
   * data: {
   *   x: {label, unit, isTime, plain},
   *   series: [{label, unit, color, dash, x, y, t, hidden, plain,   x, y and t have one value per row
   *             mark: "line" | "dots" | "bars",                     bars: x has the edges, one more than y
   *             alpha, width,                                       alpha is for many faint lines, they stay out of legends
   *             name, group,                                        for saved files: what the axis is called, and the faint lines in the legend
   *             colors, size}],                                     dots: a colour per point, radius
   *   bands: [{unit, x, low, high, color, name, label}],
   *   events: [{t, label}], lines: [{x, label}] upright lines, limit: {unit, y, label} or null,
   *   shapes: [{x, y, a, b, angle, label, color}] ellipses, or crosses without a and b,
   *   yLabel, equal: same scale on both axes, height in px, displayUnits}
   */
  setData(data) {
    // the server sends null where there is no value
    const numbers = v => Array.isArray(v) ? Float64Array.from(v, a => a ?? NaN) : v;
    data.series = data.series.map(s => ({ dash: [], mark: "line", ...s, x: numbers(s.x), y: numbers(s.y), t: numbers(s.t ?? s.x) }));
    data.bands = (data.bands ?? []).map(b => ({ ...b, x: numbers(b.x), low: numbers(b.low), high: numbers(b.high) }));
    data.events ??= [];
    data.lines ??= [];
    data.shapes ??= [];
    data.displayUnits ??= {};
    this.data = data;
    const outline = data.shapes.map(s => ({ s, x: [s.x - (s.a ?? 0), s.x + (s.a ?? 0)], y: [s.y - (s.a ?? 0), s.y + (s.a ?? 0)] }));
    const units = [...new Set([...data.series, ...data.bands].map(s => s.unit))];
    this.panels = units.map(unit => {
      const series = data.series.filter(s => s.unit === unit), bands = data.bands.filter(b => b.unit === unit);
      const p = { key: unit, series, bands, outline, bars: series.some(s => s.mark === "bars") };
      const e = this.yExtent(p) ?? [0, 0];
      return Object.assign(p, displayUnit(unit, Math.max(-e[0], e[1]), data.displayUnits, series.some(s => s.plain)));
    });
    const e = extent([...data.series, ...data.bands, ...outline].map(s => s.x)) ?? [0, 0];
    this.xUnit = displayUnit(data.x.unit, Math.max(-e[0], e[1]), data.displayUnits, data.x.plain);
    if (data.equal) for (const p of this.panels) if (p.k !== this.xUnit.k) Object.assign(p, this.xUnit.k < 1 ? this.xUnit : { unit: p.unit });
    if (data.equal && this.panels[0]) this.xUnit = { ...this.xUnit, unit: this.panels[0].unit, k: this.panels[0].k };
    // the first row is one step in, so start the time axis at 0
    const t0 = e[0] > 0 && e[0] < 0.02 * e[1] ? 0 : e[0];
    this.xFull = data.x.isTime && e[1] > e[0] ? [t0, e[1]] : padded(e, 0.03);
    this.box.style.height = `${data.height ?? (this.panels.length > 1 ? 60 + 150 * this.panels.length : 260)}px`;
    this.draw();
  }

  /** Lowest and highest value of a panel between x0 and x1. */
  yExtent(p, x0 = -Infinity, x1 = Infinity) {
    const shown = p.series.some(s => !s.hidden) ? p.series.filter(s => !s.hidden) : p.series;
    const inside = x => (k, r) => x(k)[r] >= x0 && x(k)[r] <= x1;
    const parts = [
      extent(shown.map(s => s.y), inside(k => shown[k].x)),
      extent(p.bands.flatMap(b => [b.low, b.high]), inside(k => p.bands[k >> 1].x)),
      extent(p.outline.map(o => o.y)),
    ];
    return extent(parts.filter(Boolean));
  }

  setZoom(range) { this.xZoom = range; this.draw(); }

  resetZoom() { this.yZoom.clear(); this.hooks.onZoom(null); }

  layout(width, height) {
    const n = Math.max(this.panels.length, 1);
    const h = (height - PAD.top - PAD.bottom - PAD.gap * (n - 1)) / n;
    this.area = { x: PAD.left, w: width - PAD.left - PAD.right, y: PAD.top, h: height - PAD.top - PAD.bottom };
    this.xRange = this.xZoom ?? this.xFull;
    for (const [i, p] of this.panels.entries()) {
      p.y = PAD.top + i * (h + PAD.gap);
      p.h = h;
      p.range = this.yRange(p);
    }
    if (this.data.equal && this.panels[0]) this.equalize(this.panels[0]);
  }

  yRange(p) {
    const visible = p.bars ? this.yExtent(p) : this.yExtent(p, ...this.xZoom ?? this.xFull);
    return this.yZoom.get(p.key) ?? (p.bars ? [0, (visible?.[1] || 1) * 1.08] : padded(visible, 0.06, 1 / p.k));
  }

  /** Widens one of the two ranges until a meter is as long on both axes. */
  equalize(p) {
    const widen = ([lo, hi], size) => [(lo + hi - size) / 2, (lo + hi + size) / 2];
    const perX = (this.xRange[1] - this.xRange[0]) / this.area.w, perY = (p.range[1] - p.range[0]) / p.h;
    if (perX > perY) p.range = widen(p.range, perX * p.h); else this.xRange = widen(this.xRange, perY * this.area.w);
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
    this.unzoom.hidden = !this.xZoom && !this.yZoom.size;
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
      const yt = ticks(p.range[0] * p.k, p.range[1] * p.k, p.bars ? Math.min(p.h / 38, p.range[1]) : p.h / 38);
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
      const name = axisLabel(this.data.yLabel, p.unit);
      if (name) {
        g.save();
        g.translate(10, p.y + p.h / 2);
        g.rotate(-Math.PI / 2);
        g.textAlign = "center";
        g.fillText(name, 0, 0);
        g.restore();
      }
    }

    g.textAlign = "center";
    g.textBaseline = "top";
    const bottom = this.area.y + this.area.h;
    for (const v of xt.values) g.fillText(format(v, xt.step, this.xUnit.plain), this.px(v / k), bottom + 5);
    g.fillText(axisLabel(this.data.x.label, this.xUnit.unit), x + w / 2, bottom + 20);

    if (this.data.x.isTime) this.paintUprights(g, this.uprights());
    for (const p of this.panels) {
      g.save();
      g.beginPath();
      g.rect(x, p.y, w, p.h);
      g.clip();
      for (const b of p.bands) this.paintBand(g, p, b);
      for (const s of p.series) if (!s.hidden) this.paintSeries(g, p, s);
      for (const s of this.data.shapes) this.paintShape(g, p, s);
      if (!this.data.x.isTime) this.paintEventDots(g, p);
      if (this.data.limit?.unit === p.key) this.paintLimit(g, p, this.data.limit);
      g.restore();
    }
    if (!this.data.x.isTime) this.paintUprights(g, this.uprights());
  }

  paintSeries(g, p, s) {
    g.globalAlpha = s.alpha ?? 1;
    this[{ line: "paintLine", dots: "paintDots", bars: "paintBars" }[s.mark]](g, p, s);
    g.globalAlpha = 1;
  }

  paintDots(g, p, s) {
    const size = s.size ?? DOT;
    for (let i = 0; i < s.y.length; i++) {
      const a = this.px(s.x[i]), b = this.py(p, s.y[i]);
      if (Number.isFinite(a) && Number.isFinite(b)) this.dot(g, a, b, this.color(s.colors?.[i] ?? s.color), size, size > 3 ? 1 : 0);
    }
  }

  /** Left, top, width and height of a bar, with a gap to the next one. */
  barBox(p, s, i) {
    const a = this.px(s.x[i]), w = this.px(s.x[i + 1]) - a, gap = w > 4 ? 1 : 0, top = this.py(p, s.y[i]);
    return [a + gap, top, w - 2 * gap, this.py(p, 0) - top];
  }

  paintBars(g, p, s) {
    g.fillStyle = this.color(s.color);
    for (let i = 0; i < s.y.length; i++) if (s.y[i] > 0) g.fillRect(...this.barBox(p, s, i));
  }

  paintBand(g, p, b) {
    const rows = [...b.x.keys()].filter(i => Number.isFinite(b.x[i]) && Number.isFinite(b.low[i]) && Number.isFinite(b.high[i]));
    g.fillStyle = this.color(b.color);
    g.globalAlpha = 0.2;
    g.beginPath();
    for (const i of rows) g.lineTo(this.px(b.x[i]), this.py(p, b.high[i]));
    for (const i of rows.reverse()) g.lineTo(this.px(b.x[i]), this.py(p, b.low[i]));
    g.fill();
    g.globalAlpha = 1;
  }

  paintShape(g, p, s) {
    const a = this.px(s.x), b = this.py(p, s.y);
    let labelX = a + 8, labelY = b - 8;
    g.strokeStyle = this.color(s.color ?? "text-2");
    g.lineWidth = 1.5;
    g.beginPath();
    if (s.a === undefined) {
      g.moveTo(a - 6, b); g.lineTo(a + 6, b); g.moveTo(a, b - 6); g.lineTo(a, b + 6);
    } else {
      const cos = Math.cos(s.angle), sin = Math.sin(s.angle);
      labelY = Infinity;
      for (let k = 0; k <= 72; k++) {
        const u = s.a * Math.cos(k * Math.PI / 36), v = s.b * Math.sin(k * Math.PI / 36);
        const x = this.px(s.x + u * cos - v * sin), y = this.py(p, s.y + u * sin + v * cos);
        g.lineTo(x, y);
        if (y < labelY) { labelX = x; labelY = y; }
      }
      labelX -= 6;
      labelY += 1;
    }
    g.stroke();
    if (!s.label) return;
    g.textAlign = "left";
    g.textBaseline = "middle";
    this.haloText(g, s.label, labelX, labelY);
  }

  /** Text that stays readable on top of lines. */
  haloText(g, text, x, y) {
    g.lineWidth = 4;
    g.strokeStyle = this.color("surface");
    g.strokeText(text, x, y);
    g.fillStyle = this.color("text-2");
    g.fillText(text, x, y);
  }

  paintLine(g, p, s) {
    g.strokeStyle = this.color(s.color);
    g.lineWidth = s.width ?? WIDTH;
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

  /** Upright lines: the events if x is time, and the ones the plot was given. */
  uprights() {
    const { x, events, lines } = this.data;
    return [...x.isTime ? events.map(e => ({ x: e.t, label: e.label })) : [], ...lines];
  }

  /** Where the events are on the first line of a plot that isn't over time. */
  eventPoints(p) {
    const s = p.series.find(q => !q.hidden);
    if (!s) return [];
    return this.data.events.map(({ t, label }) => ({ label, i: rowAt(s.t, t) })).filter(e => e.i >= 0)
      .map(({ label, i }) => ({ label, x: s.x[i], y: s.y[i] })).filter(e => Number.isFinite(e.x) && Number.isFinite(e.y));
  }

  paintUprights(g, lines) {
    const { x, w } = this.area;
    let labelEnd = -Infinity;
    g.textAlign = "left";
    g.textBaseline = "alphabetic";
    for (const e of lines) {
      const a = Math.round(this.px(e.x)) + 0.5;
      if (a < x || a > x + w + 1) continue;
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
    const taken = [];
    g.textAlign = "left";
    g.textBaseline = "middle";
    for (const e of this.eventPoints(p)) {
      const a = this.px(e.x), b = this.py(p, e.y);
      this.dot(g, a, b, this.color("text-2"), 3);
      const width = g.measureText(e.label).width, left = a + 8 + width > this.area.x + this.area.w ? a - 8 - width : a + 8;
      if (taken.some(q => Math.abs(q.b - b) < 13 && left < q.right && left + width > q.left)) continue;
      taken.push({ left, right: left + width, b });
      this.haloText(g, e.label, left, b);
    }
  }

  dot(g, a, b, color, r = 4, ring = 2) {
    g.beginPath();
    g.arc(a, b, r, 0, 2 * Math.PI);
    g.fillStyle = color;
    g.fill();
    if (!ring) return;
    g.lineWidth = ring;
    g.strokeStyle = this.color("surface");
    g.stroke();
  }

  /** Marks time t and the hit on the plot, and returns the values at t (null where there is no data). */
  drawOver(t, hit = null) {
    if (!this.area || !this.color) return [];
    const g = this.prepare(this.over), { x, w } = this.area;
    if (t !== null && this.data.x.isTime && t >= this.xRange[0] && t <= this.xRange[1]) {
      const a = Math.round(this.px(t)) + 0.5;
      g.strokeStyle = this.color("text-2");
      g.beginPath();
      for (const p of this.panels) { g.moveTo(a, p.y); g.lineTo(a, p.y + p.h); }
      g.stroke();
    }
    if (hit) this.paintHit(g, hit);
    const values = this.data.series.map(s => {
      if (s.alpha !== undefined || s.mark === "bars") return null;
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

  paintHit(g, { series: s, index: i }) {
    const p = this.panels.find(q => q.series.includes(s)), { x, w } = this.area;
    if (!p) return;
    g.save();
    g.beginPath();
    g.rect(x, p.y, w, p.h);
    g.clip();
    g.strokeStyle = this.color("text");
    g.lineWidth = 1.5;
    if (s.mark === "bars") g.strokeRect(...this.barBox(p, s, i));
    else if (s.alpha !== undefined) {
      this.paintLine(g, p, { ...s, width: 1.75 });
      this.dot(g, this.px(s.x[i]), this.py(p, s.y[i]), this.color(s.color));
    } else if (s.mark === "dots") {
      g.beginPath();
      g.arc(this.px(s.x[i]), this.py(p, s.y[i]), (s.size ?? 4) + 2.5, 0, 2 * Math.PI);
      g.stroke();
    }
    g.restore();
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

  /** The time under the mouse, by x on time plots and the closest point's on others, and the point it is on. */
  nearest(mx, my, panel) {
    const { isTime } = this.data.x, at = this.xAt(mx);
    let best = Infinity, hit = null;
    const offer = (s, i) => {
      const d = (isTime ? 0 : (this.px(s.x[i]) - mx) ** 2) + (this.py(panel, s.y[i]) - my) ** 2;
      if (d < best) { best = d; hit = { series: s, index: i }; }
    };
    for (const s of panel.series) {
      if (s.hidden) continue;
      if (s.mark === "bars") {
        const i = s.x.findLastIndex(edge => edge <= at);
        if (i >= 0 && i < s.y.length) return { t: null, hit: { series: s, index: i } };
      } else if (isTime) {
        const i = rowAt(s.t, at);
        if (i >= 0) offer(s, i);
      } else for (let i = 0; i < s.y.length; i++) offer(s, i);
    }
    return { t: isTime ? at : hit ? hit.series.t[hit.index] : null, hit: best <= REACH ** 2 ? hit : null };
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
    const { t, hit } = this.nearest(mx, my, panel);
    if (this.hooks.onPick) this.box.style.cursor = hit ? "pointer" : "";
    this.hooks.onHover(t, hit);
  }

  down(e) {
    if (e.button !== 0 || !this.panels.length || !this.area) return;
    const { mx, my, panel } = this.locate(e);
    this.box.setPointerCapture(e.pointerId);
    this.drag = { x0: mx, y0: my, x1: mx, y1: my, panel, moved: false };
  }

  up(e) {
    if (!this.drag) return;
    const r = this.selection(), moved = this.drag.moved;
    const x = [this.xAt(r.x), this.xAt(r.x + r.w)], y = r.zoomY && [this.yAt(r.p, r.y + r.h), this.yAt(r.p, r.y)];
    this.drag = null;
    if (moved && r.zoomY) this.yZoom.set(r.p.key, y);
    if (moved && r.zoomX) this.hooks.onZoom(x);
    else this.draw();
    if (moved || !this.hooks.onPick) return;
    const { mx, my, panel } = this.locate(e), { hit } = this.nearest(mx, my, panel);
    if (hit) this.hooks.onPick(hit.series, hit.index);
  }

  /** The plot as it is shown now, for backend/figure.py to draw. Values are in the units of the axes. */
  figure(title) {
    const { x, bands, shapes, lines, limit, yLabel, equal } = this.data, kx = this.xUnit.k;
    const scaled = (v, k) => Array.from(v, a => a * k);
    const keyOf = s => (s.alpha === undefined ? s.label : s.group) ?? "";
    const panels = this.panels.filter(p => p.bands.length || p.series.some(s => !s.hidden)).map(p => {
      const series = p.series.filter(s => !s.hidden), { k } = p;
      // what all lines have in common names the axis, and the legend tells them apart
      const names = new Set([...series, ...p.bands].map(s => s.name).filter(Boolean)), name = names.size === 1 ? [...names][0] : "";
      const keys = new Set([...series, ...p.bands].map(keyOf).filter(Boolean));
      return {
        label: axisLabel(yLabel ?? name, p.unit), range: scaled(this.yRange(p), k), plain: !!p.plain, bars: p.bars,
        legend: keys.size > 1 || (name !== "" && keys.size === 1 && !keys.has(name)),
        series: series.map(s => ({ label: keyOf(s), mark: s.mark, color: s.color, dash: s.dash, width: s.width ?? WIDTH, size: s.size ?? DOT, alpha: s.alpha ?? 1, x: scaled(s.x, kx), y: scaled(s.y, k) })),
        bands: p.bands.map(b => ({ label: keyOf(b), color: b.color, x: scaled(b.x, kx), low: scaled(b.low, k), high: scaled(b.high, k) })),
        shapes: shapes.map(s => ({ ...s, color: s.color ?? "text-2", x: s.x * kx, y: s.y * k, ...s.a !== undefined && { a: s.a * k, b: s.b * k } })),
        points: x.isTime ? [] : this.eventPoints(p).map(e => ({ ...e, x: e.x * kx, y: e.y * k })),
        limit: limit?.unit === p.key ? { ...limit, y: limit.y * k } : null,
      };
    });
    return { title, panels, equal: !!equal, uprights: this.uprights().map(e => ({ ...e, x: e.x * kx })),
      x: { label: axisLabel(x.label, this.xUnit.unit), range: scaled(this.xZoom ?? this.xFull, kx), plain: !!this.xUnit.plain } };
  }
}

/** Buttons that save the plot as a file. names gives its title and what the file's name starts with. */
export const saveButtons = (chart, names) => ["PNG", "PDF"].map(type => {
  const format = type.toLowerCase();
  const button = h("button", { onclick: async () => {
    button.disabled = true;
    await attempt("save", () => {
      const { title, start } = names();
      return download("/api/figure", { ...chart.figure(title), format }, `${start}_${title}.${format}`);
    });
    button.disabled = false;
  } }, type);
  return button;
});

/** Fills el with a button per line that hides or shows it. Returns a span for each, for its value under the mouse. */
export function legend(el, chart, onToggle = () => {}) {
  const series = chart.data.series.filter(s => s.alpha === undefined);
  const values = series.map(() => document.createElement("span"));
  el.replaceChildren(...series.map((s, i) => {
    const b = document.createElement("button");
    b.className = "legend-key";
    b.innerHTML = s.mark === "line"
      ? `<svg width="20" height="8" aria-hidden="true"><path d="M0 4H20" stroke="var(--${s.color})" stroke-width="2.5" stroke-dasharray="${s.dash.join(" ")}"/></svg>`
      : `<svg width="10" height="10" aria-hidden="true"><circle cx="5" cy="5" r="4" fill="var(--${s.color})"/></svg>`;
    b.append(s.label, values[i]);
    b.setAttribute("aria-pressed", !s.hidden);
    b.onclick = () => {
      s.hidden = !s.hidden;
      b.setAttribute("aria-pressed", !s.hidden);
      onToggle(s);
      chart.draw();
    };
    return b;
  }));
  return values;
}

/**
 * Two-sided bars as a table, for sensitivities.
 * rows: [{label, low, high, texts, title}], the bars go from middle to low and to high. heads: names of the columns, or [name, "low" or "high"] for the colour of a side
 */
export function barTable(heads, rows, middle, [from, to]) {
  const make = (tag, text = "", className = "") => Object.assign(document.createElement(tag), { textContent: text, className });
  const share = v => 100 * (Math.min(to, Math.max(from, v)) - from) / (to - from || 1);
  const table = make("table", "", "bars"), head = table.createTHead().insertRow(), body = table.createTBody();
  head.append(...heads.map((t, i) => make("th", [t].flat()[0], `${i > 1 ? "num" : ""} ${[t].flat()[1] ?? ""}`)));
  for (const row of rows) {
    const tr = body.insertRow(), cell = make("td", "", "track"), axis = make("i", "", "axis");
    tr.title = row.title ?? "";
    for (const [side, v] of [["low", row.low], ["high", row.high]]) {
      if (!Number.isFinite(v)) continue;
      const bar = make("i", "", side), a = share(middle), b = share(v);
      bar.style.left = `${Math.min(a, b)}%`;
      bar.style.width = `${Math.abs(b - a)}%`;
      cell.append(bar);
    }
    axis.style.left = `${share(middle)}%`;
    cell.append(axis);
    tr.append(make("td", row.label), cell, ...row.texts.map(t => make("td", t, "num")));
  }
  return table;
}
