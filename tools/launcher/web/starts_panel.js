// the start positions of a single run: a map with all rockets, and the exact numbers of one

import { h, api } from "./ui.js";
import { store, subscribe, changed } from "./store.js";
import { field } from "./forms.js";
import { StartMap } from "./start_map.js";
import { startFields, usualFrame, vectorsOf, movedVectors, keepOrder } from "./starts.js";

const SITE = { lat: "origin_lat", lon: "origin_lon" };  // the keys of a launch site

export function startsPanel() {
  let entries = [], chosen = 0, relativeTo = null, setupName = null;
  let fill = () => {};      // shows the chosen rocket's start in its fields
  let held = null;          // what the user drags: {index, from, order, frame, changes, done}
  let sending = false, unsent = false, asking = false, again = false, built = false;

  const rockets = () => store.config?.rocket?.rockets ?? [];
  const entryOf = index => entries.find(e => e.index === index);
  const frameOf = e => (e.index === chosen ? relativeTo : null) ?? usualFrame(e.starts);

  const map = new StartMap({ onChoose: choose, onMove: move, onDrop: drop });
  const fields = h("div", { className: "form" });
  const el = h("div", { className: "panel" }, h("h2", {}, "Start positions"), h("div", { className: "placement" }, fields, map.el));

  function choose(index) {
    chosen = index;
    relativeTo = null;
    drawFields();
    drawMap();
  }

  function drawFields() {
    const r = rockets()[chosen], entry = entryOf(chosen), { readonly } = store.setup, base = `rocket.rockets.${chosen}`;
    const names = rockets().map((q, i) => ({ value: String(i), label: q.name ?? `rocket_${i}` })), pick = { rocket: String(chosen) };
    const picker = names.length > 1 ? h("div", { className: "form" }, field({ key: "rocket", label: "Rocket", type: "choice", options: names }, pick, { onChange: () => choose(Number(pick.rocket)) })) : null;
    let own;
    fill = () => {};
    if (entry?.start === "eci") {
      own = startFields(r, { base, readonly, onFrame: frame => { relativeTo = frame; fill(); drawMap(); } });
      fill = () => { const now = entryOf(chosen); if (now?.starts) own.fill(now.starts, relativeTo); };
    } else if (entry?.start === "ground") {
      const order = Object.keys(r), keys = store.schema.rocket.flatMap(g => g.keys).filter(k => Object.values(SITE).includes(k.key));
      const inputs = keys.map(k => field(k, r, { readonly, onChange: () => { keepOrder(r, order); changed(); } }));
      own = h("div", { className: "form" }, inputs);
      fill = () => keys.forEach((k, i) => { if (!inputs[i].contains(document.activeElement)) inputs[i].write(r[k.key]); });
    } else own = h("a", { className: "button", href: `#rockets/${chosen}` }, entry ? "Edit orbit" : "Edit start");
    fields.replaceChildren(...[picker, own].filter(Boolean));
    fill();
  }

  function drawMap() {
    map.el.hidden = !entries.length;
    map.show(entries.map(e => {
      const { index, name, place: [lat, lon, heading], start, starts } = e, movable = start !== "orbit" && !store.setup.readonly;
      return { index, name, lat, lon, heading, movable, ...starts && starts[frameOf(e)], ...held?.index === index ? held.changes : {} };
    }), chosen);
  }

  // ---- dragging ----

  /** All moves of one drag start from the same state, so nothing drifts. */
  function move(index, changes) {
    const r = rockets()[index], entry = entryOf(index);
    if (!held || held.done) {
      if (sending || !r || !entry) return;
      held = { index, from: vectorsOf(r), order: Object.keys(r), frame: entry.starts && frameOf(entry), done: false };
    }
    held.changes = changes;
    drawMap();
    send();
  }

  function drop() {
    if (!held) return;
    held.done = true;
    refresh();
  }

  /** Puts the drag into the config, one request at a time. */
  async function send() {
    if (sending) { unsent = true; return; }
    sending = true;
    do {
      unsent = false;
      if (!held) break;
      const { index, from, order, frame, changes } = held, r = rockets()[index];
      const values = frame ? await movedVectors(r, from, frame, changes) : Object.fromEntries(Object.entries(changes).map(([k, v]) => [SITE[k], v]));
      if (!values || !rockets().includes(r)) continue;
      Object.assign(r, values);
      keepOrder(r, order);
      changed();
    } while (unsent);
    sending = false;
    if (held?.done) refresh();
  }

  /** Asks where the rockets are now, one question at a time. */
  async function refresh() {
    if (el.offsetParent === null) return;
    if (asking) { again = true; return; }
    asking = true;
    do {
      again = false;
      const before = entryOf(chosen)?.start, settled = held?.done && !sending;
      try { entries = await api("/api/starts", { config: { sim: store.config.sim, rocket: store.config.rocket } }); } catch { break; /* saving and running report real errors */ }
      if (settled && !again) held = null;
      if (!built || entryOf(chosen)?.start !== before) drawFields(); else fill();
      built = true;
      drawMap();
    } while (again);
    asking = false;
  }

  /** Builds everything again, the other sections may have changed the config. */
  function show() {
    if (!store.setup) return;
    el.hidden = !rockets().length;
    chosen = Math.max(0, Math.min(chosen, rockets().length - 1));
    built = false;
    refresh();
  }

  subscribe(what => {
    if (what === "config") return refresh();
    held = null;
    if (what === "setup") {
      if (setupName !== store.setup.name) { chosen = 0; entries = []; }
      setupName = store.setup.name;
      relativeTo = null;
      map.moved = false;
    }
    show();
  });
  return { el, show };
}
