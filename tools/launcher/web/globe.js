// a map of the Earth seen from above. Drag to turn it, scroll to zoom, click to move the center, also onto another rocket.
// start_map.js is the same map for the rockets of a single run

import { h } from "./ui.js";
import coast from "./coast.js";

export const RAD = Math.PI / 180, GRAB = 11;  // GRAB is in px
const EARTH = 6378.137;  // km
const FULL = 0.94, FILL = 0.6;                // share of the box for the whole Earth, and for a shape
const COAST_FROM = 200;                       // km across, the outlines are too coarse for less
const CLICK = 4;                              // px
const NEARBY = 6;                             // other rockets are in view up to this many times the size of the shape
const STEPS = [30, 10, 5, 2, 1];

/** Where a way of `km` at a bearing ends. */
export function along({ lat, lon }, bearing, km) {
  const a = lat * RAD, b = bearing * RAD, d = km / EARTH, sin = Math.sin(a) * Math.cos(d) + Math.cos(a) * Math.sin(d) * Math.cos(b);
  const east = Math.atan2(Math.sin(b) * Math.sin(d) * Math.cos(a), Math.cos(d) - Math.sin(a) * sin);
  return { lat: Math.asin(Math.max(-1, Math.min(1, sin))) / RAD, lon: lon + east / RAD };
}

/** {km, bearing} from one place to another. */
export function between(from, to) {
  const a = from.lat * RAD, b = to.lat * RAD, l = (to.lon - from.lon) * RAD;
  const half = Math.sin((b - a) / 2) ** 2 + Math.cos(a) * Math.cos(b) * Math.sin(l / 2) ** 2;
  return { km: 2 * EARTH * Math.asin(Math.sqrt(Math.min(1, half))), bearing: Math.atan2(Math.sin(l) * Math.cos(b), Math.cos(a) * Math.sin(b) - Math.sin(a) * Math.cos(b) * Math.cos(l)) / RAD };
}

const wrap = lon => ((lon + 180) % 360 + 360) % 360 - 180;
/** A round number at or below v: 1, 2 or 5 and zeros. */
const roundDown = v => { const p = 10 ** Math.floor(Math.log10(v)); return [5, 2, 1].find(n => n * p <= v) * p; };
const degrees = (v, digits, names) => `${Math.abs(v).toFixed(digits)}° ${v < 0 ? names[1] : names[0]}`;

export class Globe {
  /** onCenter({lat, lon}) and onEdge({km, bearing}) get what the user dragged or clicked. */
  constructor({ onCenter, onEdge }) {
    Object.assign(this, { onCenter, onEdge, view: { lat: 0, lon: 0, scale: 0 }, moved: false, shown: null, marks: [] });
    this.canvas = h("canvas", { role: "img", ariaLabel: "Map of the start positions" });
    this.readout = h("span", { className: "readout small dim" });
    this.fitButton = h("button", { className: "unzoom", hidden: true, onclick: () => { this.moved = false; this.draw(); } }, "Fit");
    this.el = h("div", { className: "globe" }, this.canvas, this.readout, this.fitButton);
    new ResizeObserver(() => this.draw()).observe(this.canvas);
    addEventListener("themechange", () => this.draw());
    this.listen();
  }

  /** shown: {center, start, reach in km, edge: {bearing, km} or null, outline: [{bearing, km}], rockets: [{index, places: [[lat, lon, heading]]}], others: [{index, name, place}]} */
  show(shown) {
    this.shown = shown;
    this.draw();
  }

  fit(half) {
    const { center, others } = this.shown, away = others.map(o => between(center, { lat: o.place[0], lon: o.place[1] }).km);
    this.lookAt(center, Math.max(this.shown.reach, ...away.filter(km => km < NEARBY * this.shown.reach)), half);
  }

  lookAt(center, reach, half) {
    const angle = Math.min(Math.max(reach / EARTH, 1e-6), Math.PI / 2);
    this.view = { ...center, scale: Math.max(half * FULL, half * FILL / Math.sin(angle)) };
  }

  /** [x, y, in front] in pixels. */
  project(lat, lon) {
    const { view, w, h: height } = this, a = lat * RAD, l = (lon - view.lon) * RAD, c = view.lat * RAD;
    const x = Math.cos(a) * Math.sin(l), y = Math.cos(c) * Math.sin(a) - Math.sin(c) * Math.cos(a) * Math.cos(l);
    return [w / 2 + x * view.scale, height / 2 - y * view.scale, Math.sin(c) * Math.sin(a) + Math.cos(c) * Math.cos(a) * Math.cos(l) > 0];
  }

  /** The place under a pixel, null beside the Earth. */
  placeAt(px, py) {
    const { view, w, h: height } = this, x = (px - w / 2) / view.scale, y = (height / 2 - py) / view.scale, r2 = x * x + y * y;
    if (r2 > 1) return null;
    const z = Math.sqrt(1 - r2), c = view.lat * RAD;
    return { lat: Math.asin(Math.max(-1, Math.min(1, z * Math.sin(c) + y * Math.cos(c)))) / RAD, lon: wrap(view.lon + Math.atan2(x, z * Math.cos(c) - y * Math.sin(c)) / RAD) };
  }

  /** Decimals that a pixel is worth at this zoom. */
  get digits() { return Math.max(0, Math.min(6, Math.ceil(Math.log10(this.view.scale * RAD)))); }

  round({ lat, lon }) { return { lat: Number(lat.toFixed(this.digits)), lon: Number(lon.toFixed(this.digits)) }; }

  /** What is under the mouse: {cursor, drag(at, place), click(), drop()}, all but the cursor optional. Undefined for the bare Earth. */
  grab(at) {
    const near = place => { if (!place) return false; const [x, y, front] = this.project(place.lat, place.lon); return front && Math.hypot(x - at[0], y - at[1]) < GRAB; };
    const other = ([x, y]) => this.marks.find(m => Math.hypot(m.x - x, m.y - y) < GRAB), mark = other(at);
    if (near(this.edge)) return { cursor: "move", drag: (_, place) => { this.moved = true; if (place) this.onEdge(between(this.shown.center, place)); } };
    if (near(this.shown?.center)) return { cursor: "move", drag: (now, place) => { this.moved = true; if (place) this.onCenter(other(now)?.place ?? this.round(place)); } };
    return mark && { cursor: "pointer", click: () => { this.moved = false; this.onCenter(mark.place); } };
  }

  listen() {
    const { canvas } = this;
    let drag = null, awake = false;
    const spot = e => { const box = canvas.getBoundingClientRect(); return [e.clientX - box.left, e.clientY - box.top]; };
    const hold = () => { this.moved = true; };

    canvas.addEventListener("pointerdown", e => {
      if (e.button || !this.shown) return;
      const at = spot(e);
      drag = { held: this.grab(at), at, view: { ...this.view }, far: false };
      canvas.setPointerCapture(e.pointerId);
    });
    canvas.addEventListener("pointermove", e => {
      if (!this.shown) return;
      if (e.movementX || e.movementY) awake = true;
      const at = spot(e), place = this.placeAt(...at);
      this.readout.textContent = place ? `${degrees(place.lat, this.digits, "NS")}, ${degrees(place.lon, this.digits, "EW")}` : "";
      if (!drag) { canvas.style.cursor = this.grab(at)?.cursor ?? (place && this.onCenter ? "crosshair" : "default"); return; }
      const [dx, dy] = [at[0] - drag.at[0], at[1] - drag.at[1]];
      drag.far ||= Math.hypot(dx, dy) > CLICK;
      if (!drag.far) return;
      if (drag.held?.drag) drag.held.drag(at, place);
      else {
        hold();
        const { lat, lon, scale } = drag.view;
        this.view = { lat: Math.max(-90, Math.min(90, lat + dy / scale / RAD)), lon: wrap(lon - dx / scale / RAD / Math.max(0.1, Math.cos(lat * RAD))), scale };
        canvas.style.cursor = "grabbing";
        this.draw();
      }
    });
    canvas.addEventListener("pointerup", e => {
      if (!drag) return;
      const { held, far } = drag, place = !held && !far && this.onCenter && this.placeAt(...spot(e));
      drag = null;
      canvas.style.cursor = "";
      if (far) held?.drop?.(); else held?.click?.();
      if (place) { hold(); this.onCenter(this.round(place)); }
    });
    canvas.addEventListener("pointercancel", () => { if (drag?.far) drag.held?.drop?.(); drag = null; });
    canvas.addEventListener("pointerleave", () => { awake = false; if (!drag) this.readout.textContent = ""; });
    canvas.addEventListener("wheel", e => {
      // scrolling the page past the map must not zoom it
      if (!awake || !this.shown) return;
      e.preventDefault();
      hold();
      const least = Math.min(this.w, this.h) / 2 * FULL;
      this.view.scale = Math.max(least, Math.min(least * 1e5, this.view.scale * Math.exp(-e.deltaY * (e.deltaMode ? 0.05 : 0.0015))));
      this.draw();
    }, { passive: false });
  }

  draw() {
    const { canvas, shown } = this, w = this.w = canvas.clientWidth, height = this.h = canvas.clientHeight;
    if (!w || !height || !shown) return;
    if (!this.moved) this.fit(Math.min(w, height) / 2);
    this.fitButton.hidden = !this.moved;
    const ratio = devicePixelRatio || 1, g = this.g = canvas.getContext("2d");
    canvas.width = w * ratio;
    canvas.height = height * ratio;
    g.scale(ratio, ratio);
    const css = getComputedStyle(document.documentElement), color = n => css.getPropertyValue(`--${n}`).trim();
    const { scale } = this.view, across = Math.min(180, Math.max(w, height) / scale / RAD), km = across * RAD * EARTH;

    g.save();
    g.beginPath();
    if (scale < Math.hypot(w, height)) g.arc(w / 2, height / 2, scale, 0, 2 * Math.PI); else g.rect(0, 0, w, height);
    g.fillStyle = color("page");
    g.fill();
    g.clip();
    if (km > COAST_FROM) this.drawLand(color("grid"), color("text-2"));
    this.drawGrid(across, color("line"), color("text-2"));
    g.restore();
    if (scale < Math.hypot(w, height)) { g.beginPath(); g.arc(w / 2, height / 2, scale, 0, 2 * Math.PI); g.strokeStyle = color("text-2"); g.stroke(); }
    this.drawScale(color("text-2"));
    this.drawShape(color);
  }

  /** Points behind the Earth slide to its rim, so an outline that is half behind still closes. */
  drawLand(fill, stroke) {
    const { g, w, h: height, view } = this;
    g.beginPath();
    for (const ring of coast) {
      const points = [];
      let seen = false;
      for (let i = 0; i < ring.length; i += 2) {
        let [x, y, front] = this.project(ring[i + 1] / 10, ring[i] / 10);
        if (!front) { const dx = x - w / 2, dy = y - height / 2, k = view.scale * 1.01 / (Math.hypot(dx, dy) || 1); x = w / 2 + dx * k; y = height / 2 + dy * k; }
        seen ||= front;
        points.push([x, y]);
      }
      if (seen) { points.forEach(([x, y], i) => i ? g.lineTo(x, y) : g.moveTo(x, y)); g.closePath(); }
    }
    g.fillStyle = fill;
    g.fill();
    g.strokeStyle = stroke;
    g.lineWidth = 0.7;
    g.stroke();
  }

  /** Draws a line through places, broken where it goes behind the Earth. Returns its visible pixels. */
  trace(places) {
    const { g, w, h: height } = this, seen = [];
    let down = false;
    for (const { lat, lon } of places) {
      const [x, y, front] = this.project(lat, lon);
      if (front && down) g.lineTo(x, y); else if (front) g.moveTo(x, y);
      down = front;
      if (front && x >= 0 && x <= w && y >= 0 && y <= height) seen.push([x, y]);
    }
    return seen;
  }

  drawGrid(across, line, text) {
    const { g, view, h: height } = this, wanted = across / 4, step = STEPS.find(s => s <= wanted) ?? roundDown(wanted);
    const close = across < 60, digits = Math.max(0, -Math.floor(Math.log10(step) + 1e-9)), labels = [];
    const latSpan = close ? across : 90, lonSpan = close ? Math.min(180, across / Math.max(0.02, Math.cos(view.lat * RAD))) : 180;
    const low = Math.max(-90, view.lat - latSpan), high = Math.min(90, view.lat + latSpan), part = (a, b) => Array.from({ length: 91 }, (_, i) => a + (b - a) * i / 90);
    g.beginPath();
    for (let lat = Math.ceil(low / step) * step; lat <= high + 1e-9; lat += step) {
      const seen = this.trace(part(view.lon - lonSpan, view.lon + lonSpan).map(lon => ({ lat, lon })));
      if (close && seen.length) labels.push([degrees(lat, digits, "NS"), 5, seen[0][1] - 4]);
    }
    const count = Math.min(360 / step, 2 * lonSpan / step + 1), first = Math.ceil((view.lon - lonSpan) / step - 1e-9);
    for (let i = 0; i < count; i++) {
      const lon = (first + i) * step, seen = this.trace(part(low, high).map(lat => ({ lat, lon })));
      if (close && seen.length) labels.push([degrees(wrap(lon), digits, "EW"), seen.reduce((a, b) => b[1] < a[1] ? b : a)[0] + 4, 13]);
    }
    g.strokeStyle = line;
    g.lineWidth = 0.8;
    g.stroke();
    g.fillStyle = text;
    g.font = "10px system-ui, sans-serif";
    for (const [label, x, y] of labels) if (y > 20 && y < height - 24 || y === 13 && x > 50) g.fillText(label, x, y);
  }

  drawScale(color) {
    const { g, w, h: height, view } = this, km = roundDown(90 / view.scale * EARTH), size = km / EARTH * view.scale;
    if (view.scale < 2 * w) return; // no single scale for a whole globe
    g.fillStyle = g.strokeStyle = color;
    g.lineWidth = 1;
    g.beginPath();
    g.moveTo(w - 10 - size, height - 14); g.lineTo(w - 10 - size, height - 10); g.lineTo(w - 10, height - 10); g.lineTo(w - 10, height - 14);
    g.stroke();
    g.textAlign = "right";
    g.fillText(km < 1 ? `${Number((km * 1000).toPrecision(1))} m` : `${km} km`, w - 10, height - 17);
    g.textAlign = "left";
  }

  drawShape(color) {
    const { g, shown, view } = this, { center, start, edge, outline, rockets } = shown;
    this.edge = edge && along(center, edge.bearing, edge.km);
    g.lineWidth = 1;
    g.strokeStyle = color("accent");
    g.setLineDash([4, 4]);
    g.beginPath();
    this.trace(outline.map(({ bearing, km }) => along(center, bearing, km)));
    g.stroke();
    g.setLineDash([]);

    const count = Math.max(0, ...rockets.map(r => r.places.length)), size = count > 1000 ? 1.5 : count > 200 ? 2.2 : 3;
    rockets.forEach(({ index, places }) => {
      g.fillStyle = g.strokeStyle = color(`s${index % 8 + 1}`);
      g.lineWidth = 1.2;
      for (const [lat, lon, heading] of places) {
        const [x, y, front] = this.project(lat, lon);
        if (!front) continue;
        g.beginPath();
        g.arc(x, y, size, 0, 2 * Math.PI);
        g.fill();
        if (heading === null || count > 1000) continue;
        const tip = along({ lat, lon }, heading, 5 * size / view.scale * EARTH), [tx, ty] = this.project(tip.lat, tip.lon);
        g.beginPath();
        g.moveTo(x, y);
        g.lineTo(tx, ty);
        g.stroke();
      }
    });

    const mark = (place, draw) => { const [x, y, front] = this.project(place.lat, place.lon); if (front) { g.beginPath(); draw(x, y); g.stroke(); } };
    g.lineWidth = 1.5;
    g.strokeStyle = color("text-2");
    if (start && between(start, center).km > 1e-3) mark(start, (x, y) => g.arc(x, y, 4.5, 0, 2 * Math.PI));
    g.strokeStyle = color("text");
    mark(center, (x, y) => { g.moveTo(x - 7, y); g.lineTo(x + 7, y); g.moveTo(x, y - 7); g.lineTo(x, y + 7); });
    this.drawOthers(color);
    if (this.edge) {
      g.fillStyle = color("surface");
      g.strokeStyle = color("accent");
      mark(this.edge, (x, y) => { g.rect(x - 4.5, y - 4.5, 9, 9); g.fill(); });
    }
  }

  /** The end of a rocket's heading line in pixels, null without one. */
  tipOf({ place: [lat, lon, heading] }) {
    if (heading === null) return null;
    const tip = along({ lat, lon }, heading, 17 / this.view.scale * EARTH);
    return this.project(tip.lat, tip.lon);
  }

  /** Rockets with their names: a diamond, or an arrow at the rim that points to one out of view. */
  drawOthers(color) {
    const { g, shown, view, w, h: height } = this, labels = [];
    this.marks = shown.others.map(other => {
      const { index, name, place: [lat, lon] } = other, tip = this.tipOf(other), place = { lat: Number(lat.toFixed(6)), lon: Number(lon.toFixed(6)) }, { km } = between(shown.center, place);
      let [x, y, seen] = this.project(lat, lon);
      seen &&= x > 8 && x < w - 8 && y > 8 && y < height - 8;
      g.save();
      g.lineWidth = 1.5;
      g.strokeStyle = g.fillStyle = color(`s${index % 8 + 1}`);
      if (seen) {
        if (tip) { g.beginPath(); g.moveTo(x, y); g.lineTo(tip[0], tip[1]); g.stroke(); }
        g.translate(x, y);
        g.beginPath(); g.moveTo(0, -6); g.lineTo(6, 0); g.lineTo(0, 6); g.lineTo(-6, 0); g.closePath();
        g.fillStyle = color("surface");
        g.fill(); g.stroke();
      } else {
        const angle = between(view, place).bearing * Math.PI / 180, dx = Math.sin(angle), dy = -Math.cos(angle);
        const out = Math.min((w / 2 - 14) / Math.abs(dx || 1e-9), (height / 2 - 14) / Math.abs(dy || 1e-9), view.scale + 12);
        x = w / 2 + dx * out; y = height / 2 + dy * out;
        g.translate(x, y);
        g.rotate(angle);
        g.beginPath(); g.moveTo(0, -7); g.lineTo(5, 5); g.lineTo(-5, 5); g.closePath(); g.fill();
      }
      g.restore();
      const left = seen && tip && tip[0] - x > 21; // beside a long arrow, not on it
      labels.push({ x, y, left, gap: seen && tip && !left ? 21 : 12, text: km < 0.001 ? name : `${name}, ${km < 1 ? `${Math.round(km * 1000)} m` : `${Number(km.toPrecision(3))} km`}` });
      return { x, y, place, index, seen, tip: seen ? tip : null };
    });
    g.save();
    g.font = "12px system-ui, sans-serif";
    g.lineWidth = 3;
    g.lineJoin = "round";
    g.strokeStyle = color("page");
    g.fillStyle = color("text");
    const taken = [];
    for (const { x, y, gap, text, left: before } of labels) {
      const wide = g.measureText(text).width, left = x + gap + wide > w || before && x > gap + wide ? x - gap - wide : x + gap;
      let line = Math.max(14, y + 4);
      while (taken.some(t => Math.abs(t.line - line) < 14 && t.left < left + wide && left < t.left + t.wide)) line += 14;
      taken.push({ left, wide, line });
      g.strokeText(text, left, line); // a rim, so it can be read over the grid
      g.fillText(text, left, line);
    }
    g.restore();
  }
}
