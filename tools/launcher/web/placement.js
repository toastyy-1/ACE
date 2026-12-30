// the start positions of a batch: a shape, its center and size, and a map of where the rockets start

import { h, api, number } from "./ui.js";
import { store } from "./store.js";
import { form, problemWith } from "./forms.js";
import { Globe } from "./globe.js";

// name, dots of its icon in a 20 x 20 box, the keys it has
const SHAPES = {
  "": ["As set", [[10, 10]], []],
  ring: ["Ring", [0, 1, 2, 3, 4, 5, 6, 7].map(i => [10 + 7 * Math.sin(i * Math.PI / 4), 10 - 7 * Math.cos(i * Math.PI / 4)]), ["radius_km"]],
  disc: ["Disc", Array.from({ length: 13 }, (_, i) => [10 + 2.2 * Math.sqrt(i) * Math.sin(2.4 * i), 10 - 2.2 * Math.sqrt(i) * Math.cos(2.4 * i)]), ["radius_km"]],
  grid: ["Grid", [4, 10, 16].flatMap(x => [4, 10, 16].map(y => [x, y])), ["width_km", "height_km", "turn", "columns"]],
  line: ["Line", [[3, 16], [7.7, 12], [12.3, 8], [17, 4]], ["length_km", "turn"]],
  random: ["Random", [[6, 5], [13, 3], [16, 9], [9, 9], [4, 13], [12, 14], [8, 17], [16, 16]], ["radius_km"]],
  globe: ["Whole Earth", null, []],
};
const HEADINGS = [["same", "As set"], ["inward", "To the center"], ["outward", "Away from the center"], ["around", "Clockwise around it"]].map(([value, label]) => ({ value, label }));
const FRAMES = [{ value: "over_ground", label: "Over ground" }, { value: "inertial", label: "Inertial" }];
const HALF_WAY = Math.PI * 6378.137;  // km to the other side of the Earth

export const blankPlacement = () => ({ shape: "", radius_km: 100, width_km: 200, height_km: 200, length_km: 200, count: 10, heading: "same" });
export const loadPlacement = given => ({ ...blankPlacement(), ...given, rocket: given?.rocket === undefined ? undefined : String(given.rocket) });

function icon(dots) {
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  svg.setAttribute("viewBox", "0 0 20 20");
  svg.innerHTML = dots ? dots.map(([x, y]) => `<circle cx="${x}" cy="${y}" r="1.5"/>`).join("")
    : `<g fill="none" stroke="currentColor"><circle cx="10" cy="10" r="8"/><ellipse cx="10" cy="10" rx="3.5" ry="8"/><path d="M2 10h16"/></g>`;
  return svg;
}

/**
 * The panel. get() is the definition's placement, count() and seed() are the batch's, sweep() is true for a sweep.
 * onEdit is called after every change, onAnswer once it is known which parameters the positions take.
 */
export function placementPanel({ get, count, seed, sweep, onEdit, onAnswer }) {
  let answer = null, fields = new Map(), built = "", busy = false, again = false, bearing = 90;

  const buttons = Object.entries(SHAPES).map(([shape, [label, dots]]) => h("button", { type: "button", value: shape, onclick: () => { get().shape = shape; globe.moved = false; changed(); } }, icon(dots), label));
  const fieldsBox = h("div"), note = h("a", { className: "bad" });
  const globe = new Globe({
    onCenter: place => { write(place); },
    onEdge: edge => {
      const p = get(), km = v => Number(Math.max(v, 1e-3).toPrecision(3));
      if (p.shape === "line") write({ length_km: km(2 * edge.km), turn: Math.round(edge.bearing) });
      else if (p.shape === "grid") {
        const angle = (edge.bearing - (p.turn ?? 0)) * Math.PI / 180;
        write({ width_km: km(2 * edge.km * Math.abs(Math.sin(angle))), height_km: km(2 * edge.km * Math.abs(Math.cos(angle))) });
      } else { bearing = edge.bearing; write({ radius_km: km(edge.km) }); }
    },
  });
  const body = h("div", { className: "placement" }, h("div", {}, fieldsBox, note), globe.el);
  const el = h("div", { className: "panel" }, h("div", { className: "row" }, h("h2", {}, "Start positions"), h("div", { className: "row shapes", role: "group", ariaLabel: "Shape" }, buttons)), body);

  const flies = () => answer?.start ? answer.start.altitude !== null : true;

  function keys() {
    const p = get(), rockets = store.config.rocket?.rockets ?? [], has = SHAPES[p.shape][2], size = { type: "number", unit: "km", above: 0, required: true };
    const start = key => answer?.start && Number.isFinite(answer.start[key]) ? number(answer.start[key], 7) : "";
    return [
      rockets.length > 1 && { key: "rocket", label: "Rocket", type: "choice", default: "", options: [{ value: "", label: "All, in formation" }, ...rockets.map((r, i) => ({ value: String(i), label: r.name ?? `rocket_${i}` }))] },
      sweep() && { key: "count", label: "Positions", type: "integer", min: 1, max: 5000, required: true },
      { key: "lat", label: "Center latitude", type: "number", unit: "deg", min: -90, max: 90, placeholder: start("lat") },
      { key: "lon", label: "Center longitude", type: "number", unit: "deg", min: -180, max: 180, placeholder: start("lon") },
      flies() && { key: "altitude", label: "Altitude", type: "number", unit: "m", min: 0, placeholder: start("altitude") },
      has.includes("radius_km") && { ...size, key: "radius_km", label: "Radius" },
      has.includes("width_km") && { ...size, key: "width_km", label: "Width" },
      has.includes("height_km") && { ...size, key: "height_km", label: "Height" },
      has.includes("length_km") && { ...size, key: "length_km", label: "Length" },
      has.includes("turn") && { key: "turn", label: p.shape === "line" ? "Direction" : "Turned by", type: "number", unit: "deg", min: -360, max: 360, placeholder: "0", help: "Clockwise from north" },
      has.includes("columns") && { key: "columns", label: "Columns", type: "integer", min: 1, placeholder: "auto" },
      flies() && { key: "heading", label: "Heading", type: "choice", options: HEADINGS },
      flies() && { key: "frame", label: "Keep speed", type: "choice", options: FRAMES, default: answer?.relative_to ?? "over_ground", help: "The speed and heading that stay the same wherever a rocket starts" },
    ].filter(Boolean);
  }

  /** Builds the form again if other fields apply, else only updates the defaults in the empty boxes. */
  function drawFields() {
    const list = keys(), now = JSON.stringify([get().shape, list.map(k => [k.key, k.options])]);
    if (now !== built) {
      built = now;
      const made = form(list, get(), { onChange: changed });
      fields = new Map(list.map((k, i) => [k.key, made.children[i]]));
      for (const [key, field] of fields) field.dataset.key = key;
      fieldsBox.replaceChildren(made);
      return;
    }
    for (const k of list) {
      const input = fields.get(k.key).querySelector("input, select");
      if (k.key === "frame") input.value = get().frame ?? k.default; else if (k.placeholder !== undefined) input.placeholder = k.placeholder;
    }
  }

  /** Puts values from the map into the form. */
  function write(values) {
    for (const [key, v] of Object.entries(values)) fields.get(key)?.write(v);
    changed();
  }

  function changed() {
    draw();
    onEdit();
  }

  function draw() {
    const p = get();
    for (const b of buttons) b.setAttribute("aria-pressed", b.value === p.shape);
    body.hidden = !p.shape;
    if (!p.shape) { answer = null; built = ""; onAnswer(new Set()); return; }
    drawFields();
    drawMap();
    ask();
  }

  function drawMap() {
    const p = get(), start = answer?.start, lat = p.lat ?? start?.lat, lon = p.lon ?? start?.lon;
    globe.el.hidden = fieldsBox.hidden = !!answer && !start; // nothing to place, the note says why
    note.hidden = !answer || !!start || !answer.problems.length;
    note.textContent = answer?.problems[0] ?? "";
    note.href = `#rockets/${p.rocket || 0}`;
    if (!Number.isFinite(lat) || !Number.isFinite(lon)) return;
    const ok = key => p[key] > 0 ? p[key] : 0, turn = p.turn || 0;
    const corner = (x, y) => ({ bearing: turn + Math.atan2(x, y) * 180 / Math.PI, km: Math.hypot(x, y) });
    let reach = HALF_WAY, edge = null, outline = [];
    if (SHAPES[p.shape][2].includes("radius_km")) {
      reach = ok("radius_km");
      edge = { bearing, km: Math.min(reach, HALF_WAY) };
      outline = Array.from({ length: 121 }, (_, i) => ({ bearing: 3 * i, km: edge.km }));
    } else if (p.shape === "line") {
      reach = ok("length_km") / 2;
      edge = { bearing: turn, km: reach };
      outline = Array.from({ length: 61 }, (_, i) => ({ bearing: turn, km: (i / 30 - 1) * reach }));
    } else if (p.shape === "grid") {
      const w = ok("width_km") / 2, t = ok("height_km") / 2, corners = [[w, t], [w, -t], [-w, -t], [-w, t], [w, t]];
      reach = Math.hypot(w, t);
      edge = corner(w, t);
      outline = corners.slice(1).flatMap(([x, y], i) => Array.from({ length: 31 }, (_, n) => corner(corners[i][0] + (x - corners[i][0]) * n / 30, corners[i][1] + (y - corners[i][1]) * n / 30)));
    }
    globe.show({ center: { lat, lon }, start, reach, edge: reach && edge, outline, rockets: answer?.rockets ?? [], others: answer?.others ?? [] });
  }

  /** Asks where the rockets go, one question at a time, so the dots keep up with a drag. */
  async function ask() {
    if (busy) { again = true; return; }
    busy = true;
    do {
      again = false;
      try { answer = await api("/api/places", { config: { sim: store.config.sim, rocket: store.config.rocket }, placement: cleaned(), count: count(), seed: seed() }); } catch { break; /* the preview reports it */ }
      if (!get().shape) break;
      drawFields();
      drawMap();
    } while (again);
    busy = false;
    onAnswer(new Set(get().shape ? answer?.taken : []));
  }

  /** The placement as the server wants it, undefined without one. */
  function cleaned() {
    const p = get();
    if (!p.shape) return undefined;
    const { shape, lat, lon, rocket, heading, frame, altitude } = p, own = Object.fromEntries(SHAPES[shape][2].map(k => [k, p[k]]));
    return { shape, lat, lon, ...own, ...flies() ? { altitude, heading, frame } : {}, ...rocket ? { rocket: Number(rocket) } : {}, ...sweep() ? { count: p.count } : {} };
  }

  const problems = () => get().shape ? keys().map(k => [k, problemWith(k, get()[k.key])]).filter(([, p]) => p).map(([k, p]) => `${k.label} ${p}.`) : [];
  return { el, draw, cleaned, problems, rebuild() { built = ""; globe.moved = false; draw(); } };
}
