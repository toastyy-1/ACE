// page logic: loads files and views, builds the cards, channel list and inputs

import { Dataset, FUNCTIONS, parseCsv, parseItem, parseSpec, formatSpec, namesIn } from "./expr.js";
import { Chart, format } from "./chart.js";
import { Pair, SEPARATION } from "./separation.js";

const CUSTOM = "Custom"; // view for loose plots, always there
const MAX_LINES = 8;     // number of distinct colours
const DASHES = [[], [7, 4], [2, 3], [9, 3, 2, 3]];
const POLL_MS = 2000;
const MAX_APPROACHES = 12; // rows in the closest approach table, plus the nearest of each pair
const SAME_RUN_S = 60;     // files written further apart than this may be from different runs

const $ = id => document.getElementById(id);
const state = {
  config: {}, files: [], selected: [], follow: true, data: new Map(), pairs: new Map(),
  view: null, cards: [], active: null, zoom: new Map(), events: true, colors: new Map(),
};

/** Builds an element: h("button", {onclick, className}, ...children) */
function h(tag, props = {}, ...children) {
  const el = Object.assign(document.createElement(tag), props);
  el.append(...children);
  return el;
}

const errors = new Map();
function report(source, text) {
  if (text) errors.set(source, text); else errors.delete(source);
  $("message").textContent = [...errors.values()].join("   ·   ");
  $("message").hidden = errors.size === 0;
}

async function api(path, body) {
  const options = body && { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) };
  const res = await fetch(path, options);
  const json = await res.json();
  if (!res.ok) throw new Error(json.error);
  return json;
}

// ---- config ----

const views = () => state.config.views ?? {};
const channels = () => state.config.channels ?? {};

/** Finds the plots.json entry for a CSV column: {group, unit, help}. */
function columnInfo(name) {
  for (const [group, entries] of Object.entries(state.config.columns ?? {})) {
    for (const [names, text] of Object.entries(entries)) {
      const hit = names.split(/\s+/).some(n => n.endsWith("*") ? name.startsWith(n.slice(0, -1)) : n === name);
      if (hit) { const item = parseItem(text); return { group, unit: item.unit ?? "", help: item.expr }; }
    }
  }
  return { group: "Other", unit: "", help: "" };
}
const unitOf = name => columnInfo(name).unit;

async function loadConfig() {
  try {
    state.config = await api("/api/config");
    report("config");
  } catch (e) {
    report("config", e.message);
  }
  for (const d of [...state.data.values(), ...state.pairs.values()]) d.setChannels(channels());
}

async function save(section, name, value) {
  try {
    await api("/api/save", { section, name, value });
    report("save");
  } catch (e) {
    report("save", e.message);
    return false;
  }
  await loadConfig();
  return true;
}

// ---- views and unsaved edits ----

const drafts = JSON.parse(localStorage.getItem("drafts") ?? "{}");
const savedSpecs = view => views()[view] ?? [];
const same = (a, b) => a.length === b.length && a.every((s, i) => s === b[i]);

function keepDraft() {
  const specs = state.cards.map(c => c.spec);
  if (same(specs, savedSpecs(state.view))) delete drafts[state.view]; else drafts[state.view] = specs;
  localStorage.setItem("drafts", JSON.stringify(drafts));
  renderViews();
}

function openView(name) {
  state.view = name === CUSTOM || views()[name] ? name : Object.keys(views())[0] ?? CUSTOM;
  sessionStorage.setItem("view", state.view);
  state.zoom.clear();
  state.cards.forEach(c => c.chart.destroy());
  state.cards = (drafts[state.view] ?? savedSpecs(state.view)).map(makeCard);
  state.active = state.cards[0] ?? null;
  $("charts").replaceChildren(...state.cards.map(c => c.el));
  renderViews();
  refresh();
}

function renderViews() {
  $("views").replaceChildren(...[...Object.keys(views()), CUSTOM].map(name => {
    const b = h("button", { onclick: () => openView(name) }, name + (drafts[name] && name !== CUSTOM ? " •" : ""));
    if (drafts[name] && name !== CUSTOM) b.title = "has unsaved changes";
    b.setAttribute("aria-current", name === state.view);
    return b;
  }));
  $("revert").hidden = !drafts[state.view];
  $("revert").textContent = state.view === CUSTOM ? "Clear" : "Revert";
  $("delete").hidden = state.view === CUSTOM;
  $("save").disabled = state.cards.length === 0;
}

$("revert").onclick = () => { delete drafts[state.view]; localStorage.setItem("drafts", JSON.stringify(drafts)); openView(state.view); };

$("save").onclick = async () => {
  const name = prompt("Save these plots as a view called:", state.view === CUSTOM ? "" : state.view)?.trim();
  if (!name) return;
  if (name === CUSTOM) return report("save", `"${CUSTOM}" is taken, pick another name`);
  if (name !== state.view && views()[name] && !confirm(`Replace the view "${name}"?`)) return;
  if (!await save("views", name, state.cards.map(c => c.spec))) return;
  delete drafts[state.view];
  delete drafts[name];
  localStorage.setItem("drafts", JSON.stringify(drafts));
  openView(name);
};

$("delete").onclick = async () => {
  if (!confirm(`Delete the view "${state.view}" from plots.json?`)) return;
  if (!await save("views", state.view, null)) return;
  delete drafts[state.view];
  localStorage.setItem("drafts", JSON.stringify(drafts));
  openView(null);
};

// ---- pairs of files ----

const openFiles = () => state.selected.map(n => state.data.get(n)).filter(Boolean);

/** Every two open files as one dataset. Kept until one of the files changes. */
function openPairs() {
  const files = openFiles(), pairs = new Map(), problems = [];
  if (files.length < 2) problems.push("Needs two or more files from the same run.");
  for (const [i, a] of files.entries()) {
    for (const b of files.slice(i + 1)) {
      const key = JSON.stringify([a.name, b.name]), old = state.pairs.get(key);
      try {
        pairs.set(key, old?.a === a && old.b === b ? old : new Pair(a, b, state.config, unitOf));
      } catch (e) { problems.push(e.message); }
    }
  }
  state.pairs = pairs;
  return { sources: [...pairs.values()], problems };
}

/** True if any of the expressions needs two rockets, directly or through a derived channel. */
function usesPairs(texts, seen = new Set()) {
  return texts.some(text => namesIn(text).some(n => {
    if (SEPARATION.includes(n)) return true;
    if (seen.has(n) || !Object.hasOwn(channels(), n)) return false;
    seen.add(n);
    return usesPairs([channels()[n]], seen);
  }));
}

/** What to evaluate the expressions on: the open files, or pairs of them. */
const sourcesFor = texts => usesPairs(texts) ? openPairs() : { sources: openFiles(), problems: [] };

const keepOut = () => Number(localStorage.getItem("keepOut") ?? state.config.keep_out ?? 1000);
const distance = m => `${format(m, 0.01, true)} m`;

/** The table above the plots, shown while a plot uses two rockets. */
function renderApproaches() {
  $("approaches").hidden = !state.cards.some(c => c.paired);
  if ($("approaches").hidden) return;
  const limit = keepOut(), { sources, problems } = openPairs(), out = [];
  if (document.activeElement !== $("keepout")) $("keepout").value = limit;

  if (state.selected.length < 2) {
    const run = state.files.filter(f => state.files[0].mtime - f.mtime < SAME_RUN_S).map(f => f.name).sort();
    out.push(h("p", {}, "Pick two or more rockets from the same run in the file menu."));
    if (run.length > 1) out.push(h("button", { onclick: () => { state.follow = false; selectFiles(run); } }, `Compare the last run (${run.join(", ")})`));
    return $("approachlist").replaceChildren(...out);
  }
  if (problems.length) out.push(h("p", { className: "bad" }, problems.join("  ·  ")));
  const mtimes = openFiles().map(d => d.mtime);
  if (Math.max(...mtimes) - Math.min(...mtimes) > SAME_RUN_S) {
    out.push(h("p", { className: "bad" }, "These files were written at different times. If they are from different runs, the distances mean nothing."));
  }

  const all = sources.flatMap(p => p.approaches).sort((p, q) => p.sep - q.sep), best = all[0];
  // the nearest of every pair is always listed, so one close formation can't hide the others
  const shown = all.filter((p, i) => i < MAX_APPROACHES || p === p.pair.approaches[0]);
  if (best) {
    const inside = all.filter(p => p.sep < limit).length;
    out.push(h("p", {}, h("b", {}, `${best.pair.a.name} and ${best.pair.b.name} came within ${distance(best.sep)}`), ` at t ${format(best.t, 0.01)} s. `,
      h("span", { className: inside ? "bad" : "" }, inside ? `Inside the keep-out distance: ${inside} of ${all.length} approaches.` : "Nothing came inside the keep-out distance.")));
    const head = [["Rockets"], ["Time", "Click a time to zoom in on it"], ["Distance", "Between the centers of mass"], ["Relative speed"],
      ["Altitude", "Of the first rocket"], ["Time inside", "How long they stayed inside the keep-out distance"], [""]];
    const rows = shown.map(p => h("tr", {},
      h("td", {}, p.pair.name),
      h("td", {}, h("button", { title: "Zoom in on this approach", onclick: () => zoomTo(p) }, `${format(p.t, 0.01)} s`)),
      h("td", { className: p.sep < limit ? "bad" : "" }, distance(p.sep)),
      h("td", {}, `${format(p.v_rel, 0.001)} m/s`),
      h("td", {}, `${format(p.altitude / 1e3, 0.01)} km`),
      h("td", {}, p.sep < limit ? `${format(p.pair.timeInside(p.k, limit), 0.001)} s` : "–"),
      h("td", { className: "small" }, p.note)));
    out.push(h("div", { className: "scroll" }, h("table", {},
      h("thead", {}, h("tr", {}, ...head.map(([text, title = ""]) => h("th", { title }, text)))), h("tbody", {}, ...rows))));
  } else if (sources.length) {
    out.push(h("p", {}, "Both rockets were on the ground the whole time."));
  }
  const more = all.length - shown.length;
  out.push(h("p", { className: "small" }, (more > 0 ? `${more} more not listed, none of them a pair's closest. ` : "")
    + "Distances are between centers of mass, so keep the limit well above the rockets' length. The sim doesn't model collisions."));
  $("approachlist").replaceChildren(...out);
}

/** Zooms the time plots to a few keep-out distances around an approach. */
function zoomTo({ pair, t, sep, v_rel }) {
  const start = pair.t[0], end = pair.t.at(-1);
  const half = Math.max(5 * Math.max(sep, keepOut()) / v_rel, 3 * (end - start) / pair.rows);
  const range = [Math.max(start, t - half), Math.min(end, t + half)];
  for (const c of state.cards) {
    if (!c.isTime) continue;
    state.zoom.set(c.xKey, range);
    c.chart.yZoom.clear();
    c.chart.setZoom(range);
  }
}

$("keepout").onchange = () => {
  const value = $("keepout").valueAsNumber;
  if (value >= 0) localStorage.setItem("keepOut", value); else localStorage.removeItem("keepOut");
  refresh();
};

// ---- cards ----

function makeCard(spec) {
  const card = { spec, hidden: new Set() };
  card.title = h("h3");
  card.input = h("input", { className: "spec", spellcheck: false, autocomplete: "off", ariaLabel: "What this plot shows" });
  card.note = h("p", { className: "note", hidden: true });
  card.legend = h("div", { className: "legend" });
  card.plot = h("div", { className: "plot" });
  const tool = (text, title, onclick) => h("button", { title, ariaLabel: title, onclick }, text);
  card.el = h("article", { className: "card" },
    h("div", { className: "top" }, card.title,
      tool("PNG", "Save as an image", () => card.chart.save(card.title.textContent, `${state.selected.join("_")}_${card.title.textContent.replace(/[^\w-]+/g, "_")}.png`)),
      tool("↔", "Full width", () => card.el.classList.toggle("wide")),
      tool("✕", "Remove this plot", () => removeCard(card))),
    h("div", { className: "field" }, card.input), card.note, card.legend, card.plot);
  card.el.addEventListener("pointerdown", () => setActive(card));
  card.el.addEventListener("focusin", () => setActive(card));
  completeNames(card.input, () => setSpec(card, card.input.value));
  card.input.addEventListener("change", () => setSpec(card, card.input.value));
  card.chart = new Chart(card.plot, {
    onHover: hover,
    onZoom: range => {
      if (range) state.zoom.set(card.xKey, range); else state.zoom.delete(card.xKey);
      for (const c of state.cards) if (c.xKey === card.xKey) c.chart.setZoom(range);
    },
  });
  return card;
}

function setSpec(card, spec) {
  spec = spec.trim();
  if (spec === card.spec) return;
  card.spec = spec;
  card.hidden.clear();
  card.chart.yZoom.clear();
  updateCard(card);
  renderApproaches();
  renderChannels();
  keepDraft();
}

function addCard(spec) {
  const card = makeCard(spec);
  state.cards.unshift(card);
  $("charts").querySelector(".empty")?.remove();
  $("charts").prepend(card.el);
  updateCard(card);
  renderApproaches();
  setActive(card);
  keepDraft();
  $("content").scrollTop = 0;
}

function removeCard(card) {
  card.chart.destroy();
  card.el.remove();
  state.cards = state.cards.filter(c => c !== card);
  if (state.active === card) state.active = null;
  keepDraft();
  refresh();
}

function setActive(card) {
  if (state.active === card && card.el.classList.contains("active")) return;
  state.active = card;
  for (const c of state.cards) c.el.classList.toggle("active", c === card);
  renderChannels();
}

/** Colour slot of a file, kept for as long as the page is open. */
function fileColor(name) {
  if (!state.colors.has(name)) state.colors.set(name, state.colors.size % MAX_LINES);
  return state.colors.get(name);
}

/** Evaluates a card's spec for every open file and redraws it. */
function updateCard(card) {
  const problems = new Set(), series = [];
  let spec = { title: "", ys: [], x: parseItem("t") };
  try { spec = parseSpec(card.spec); } catch (e) { problems.add(e.message); }
  if (!spec.ys.length && !problems.size) problems.add("Nothing to plot yet. Click a channel on the left, or type one above.");
  if (spec.ys.length > MAX_LINES) problems.add(`Only the first ${MAX_LINES} lines are shown.`);
  const ys = spec.ys.slice(0, MAX_LINES);
  card.paired = usesPairs([...ys, spec.x].map(i => i.expr));
  const { sources: files, problems: missing } = sourcesFor([...ys, spec.x].map(i => i.expr));
  missing.forEach(m => problems.add(m));

  let xUnit = "";
  for (const [f, d] of files.entries()) {
    let x;
    try { x = d.eval(spec.x.unit === undefined ? spec.x.expr : `${spec.x.expr} [${spec.x.unit}]`); } catch (e) { problems.add(e.message); continue; }
    xUnit = x.unit;
    for (const [i, y] of ys.entries()) {
      try {
        const { v, unit } = d.eval(y.unit === undefined ? y.expr : `${y.expr} [${y.unit}]`);
        // one line per file: colour tells the files apart. otherwise colour is the channel and dashes are the file
        const byFile = ys.length === 1 && files.length > 1;
        const label = byFile ? d.name : files.length > 1 ? `${y.label} · ${d.name}` : y.label;
        series.push({
          label, unit, plain: usesPairs([y.expr]), x: x.v, y: v, t: d.t, key: `${i}/${d.name}`, hidden: card.hidden.has(`${i}/${d.name}`),
          color: `s${(byFile ? fileColor(d.name) : i) + 1}`, dash: DASHES[(byFile ? Math.floor(f / MAX_LINES) : f) % DASHES.length],
        });
      } catch (e) { problems.add(e.message); }
    }
  }

  const over = spec.x.expr === "t" ? "" : ` vs ${spec.x.label}`;
  card.title.textContent = card.title.title = spec.title || spec.ys.map(y => y.label).join(", ") + over || "New plot";
  if (document.activeElement !== card.input) card.input.value = card.spec;
  card.note.textContent = [...problems].join("  ·  ");
  card.note.hidden = problems.size === 0;
  card.xKey = `${spec.x.expr} [${xUnit}]`;
  card.isTime = spec.x.expr === "t";
  card.xLabel = card.isTime ? "time" : spec.x.label;
  card.series = series;
  card.plot.hidden = series.length === 0;
  card.chart.xZoom = state.zoom.get(card.xKey) ?? null;
  card.chart.setData({
    x: { label: card.xLabel, unit: xUnit, isTime: card.isTime, plain: usesPairs([spec.x.expr]) }, series,
    events: !state.events ? [] : card.paired ? pairEvents(files, card.isTime) : findEvents(),
    limit: ys.some(y => y.expr === "sep") ? { unit: unitOf("sep"), y: keepOut(), label: "keep-out" } : null,
    displayUnits: state.config.display_units ?? {},
  });
  renderLegend(card);
}

function renderLegend(card) {
  card.at = h("span", { className: "at" });
  card.values = card.series.map(() => h("span"));
  card.legend.replaceChildren(...card.series.map((s, i) => {
    const key = `<svg width="20" height="8" aria-hidden="true"><path d="M0 4H20" stroke="var(--${s.color})" stroke-width="2.5" stroke-dasharray="${s.dash.join(" ")}"/></svg>`;
    const b = h("button", { title: "Hide or show", className: s.hidden ? "off" : "" });
    b.setAttribute("aria-pressed", !s.hidden);
    b.innerHTML = key;
    b.append(s.label, card.values[i]);
    b.style.boxShadow = "none";
    b.onclick = () => {
      if (!card.hidden.delete(s.key)) card.hidden.add(s.key);
      s.hidden = !s.hidden;
      b.classList.toggle("off", s.hidden);
      b.setAttribute("aria-pressed", !s.hidden);
      card.chart.draw();
    };
    return b;
  }), card.at);
}

/** Markers from the first open file: each time an event's expression goes up. */
function findEvents() {
  const d = state.data.get(state.selected[0]), found = [];
  if (!d) return found;
  if (d.events?.config === state.config) return d.events.list;
  for (const [label, expr] of Object.entries(state.config.events ?? {})) {
    let v;
    try { v = d.eval(expr).v; } catch { continue; } // the file doesn't have that column
    const times = [];
    for (let i = 1; i < v.length; i++) if (v[i] > v[i - 1]) times.push(d.t[i]);
    if (times.length <= 10) found.push(...times.map(t => ({ t, label })));
  }
  // events too close to tell apart share a marker
  const merged = [], gap = 0.004 * (d.t.at(-1) - d.t[0]);
  for (const e of found.sort((a, b) => a.t - b.t)) {
    const last = merged.at(-1);
    if (last && e.t - last.t < gap) last.label += `, ${e.label}`; else merged.push(e);
  }
  d.events = { config: state.config, list: merged };
  return merged;
}

/** The usual markers, plus the closest approach of each pair (only the first one if x isn't time). */
function pairEvents(pairs, isTime) {
  const closest = pairs.slice(0, isTime ? pairs.length : 1).filter(p => p.approaches.length)
    .map(p => ({ t: p.approaches[0].t, label: pairs.length > 1 ? `closest ${p.name}` : "closest" }));
  return [...findEvents(), ...closest].sort((a, b) => a.t - b.t);
}

let hoverFrame = 0;
function hover(t) {
  cancelAnimationFrame(hoverFrame);
  hoverFrame = requestAnimationFrame(() => {
    for (const card of state.cards) {
      if (!card.series?.length) continue;
      const values = card.chart.drawOver(t), first = values.find(Boolean);
      values.forEach((v, i) => { card.values[i].textContent = v ? `${format(v.y, undefined, v.plain)} ${v.unit}` : ""; });
      card.at.textContent = !first ? "" : (card.isTime ? "" : `${card.xLabel} ${format(first.x, undefined, first.xPlain)} ${first.xUnit}, `) + `t ${format(t, 0.01)} s`;
    }
  });
}

function refresh() {
  for (const card of state.cards) updateCard(card);
  renderApproaches();
  if (state.active) { const a = state.active; state.active = null; setActive(a); } else renderChannels();
  const waiting = state.files.length === 0;
  $("charts").querySelector(".empty")?.remove();
  if (waiting || !state.cards.length) {
    $("charts").append(h("p", { className: "empty" }, waiting
      ? "No flight data yet. Run the sim with track_data: true, it shows up here by itself."
      : "No plots here. Type one in the box at the top, or click a channel on the left."));
  }
}

// ---- channel list ----

const closedGroups = new Set(["Mass", "Air", "Engine", "Moments", "Fins", "IMU"]);

function channelNames() {
  const names = new Set(Object.keys(channels()));
  for (const n of state.selected) for (const c of Object.keys(state.data.get(n)?.columns ?? {})) names.add(c);
  if (state.selected.length > 1) SEPARATION.forEach(n => names.add(n));
  return names;
}

function describe(name) {
  if (channels()[name] !== undefined) {
    let unit = "";
    for (const d of sourcesFor([name]).sources) { try { unit = d.eval(name).unit; break; } catch { /* not in this file */ } }
    return { group: "Derived", unit, help: `= ${channels()[name]}` };
  }
  return columnInfo(name);
}

/** "0" when a column never changes, so it's clear there is nothing to see. */
function flatValue(name) {
  const columns = state.selected.map(n => state.data.get(n)?.columns[name]).filter(c => c?.length);
  if (!columns.length || columns.some(c => c.some(v => v !== columns[0][0]))) return null;
  return format(columns[0][0]);
}

function renderChannels() {
  const words = $("search").value.toLowerCase().split(/\s+/).filter(Boolean), groups = new Map();
  let used = { ys: [], x: {} };
  try { used = parseSpec(state.active?.spec ?? ""); } catch { /* being edited */ }

  for (const name of channelNames()) {
    const info = describe(name), text = `${name} ${info.help} ${info.group}`.toLowerCase();
    if (!words.every(w => text.includes(w))) continue;
    if (!groups.has(info.group)) groups.set(info.group, []);
    const flat = flatValue(name);
    const y = h("button", { className: "y", title: `${info.help}${flat !== null ? `\nconstant: ${flat}` : ""}`, onclick: () => toggleY(name) },
      h("span", { className: "name" }, name), h("small", {}, info.unit));
    const x = h("button", { title: `Use ${name} as the x axis`, onclick: () => setX(name) }, "x");
    y.classList.toggle("used", used.ys.some(i => i.expr === name));
    x.classList.toggle("used", used.x.expr === name);
    const row = h("div", { className: `channel${flat !== null ? " flat" : ""}` }, y, x);
    if (info.group === "Derived") row.append(h("button", { className: "del", title: `Delete the channel ${name}`, onclick: () => deleteChannel(name) }, "✕"));
    groups.get(info.group).push(row);
  }

  const order = ["Derived", ...Object.keys(state.config.columns ?? {}), "Other"].filter(g => groups.has(g));
  $("channels").replaceChildren(...order.map(group => {
    const el = h("details", { open: words.length > 0 || !closedGroups.has(group) }, h("summary", {}, group), ...groups.get(group));
    el.firstChild.addEventListener("click", () => { if (el.open) closedGroups.add(group); else closedGroups.delete(group); });
    return el;
  }));
}

/** Changes the outlined plot, or starts a new one. The old title would no longer fit, so it goes. */
function editActive(change) {
  let spec;
  try { spec = parseSpec(state.active?.spec ?? ""); } catch { return; }
  change(spec);
  spec.title = "";
  if (state.active) setSpec(state.active, formatSpec(spec)); else addCard(formatSpec(spec));
}
const toggleY = name => editActive(spec => {
  const rest = spec.ys.filter(y => y.expr !== name);
  spec.ys = rest.length < spec.ys.length ? rest : [...spec.ys, parseItem(name)];
});
const setX = name => editActive(spec => { spec.x = parseItem(spec.x.expr === name ? "t" : name); });

async function deleteChannel(name) {
  if (confirm(`Delete the channel "${name}" from plots.json?`) && await save("channels", name, null)) refresh();
}

$("search").oninput = renderChannels;

// ---- text inputs ----

/** Suggests channel and function names while typing. Enter submits, Tab or a click completes. */
function completeNames(input, submit) {
  const menu = h("div", { className: "menu complete", hidden: true });
  let options = [], picked = -1;
  const wordAt = () => input.value.slice(0, input.selectionStart).match(/[a-z_]\w*$/i)?.[0] ?? "";
  const close = () => { menu.hidden = true; options = []; picked = -1; };
  const accept = name => {
    const end = input.selectionStart, start = end - wordAt().length, text = name + (Object.hasOwn(FUNCTIONS, name) ? "(" : "");
    input.setRangeText(text, start, end, "end");
    close();
    input.focus();
  };
  const show = () => {
    const word = wordAt().toLowerCase();
    if (!menu.isConnected) input.after(menu);
    const names = [...channelNames(), ...Object.keys(FUNCTIONS)].filter(n => n.toLowerCase().includes(word) && n.toLowerCase() !== word);
    names.sort((a, b) => b.toLowerCase().startsWith(word) - a.toLowerCase().startsWith(word) || a.length - b.length);
    options = word ? names.slice(0, 9) : [];
    picked = -1;
    menu.replaceChildren(...options.map(n => h("div", { onpointerdown: e => { e.preventDefault(); accept(n); } },
      n, h("small", {}, FUNCTIONS[n]?.[3] ?? describe(n).help.slice(0, 60)))));
    menu.hidden = options.length === 0;
  };
  input.addEventListener("input", show);
  input.addEventListener("blur", close);
  input.addEventListener("keydown", e => {
    if (e.key === "Escape") close();
    else if (e.key === "Tab" && options.length && !e.shiftKey) { e.preventDefault(); accept(options[Math.max(picked, 0)]); }
    else if (e.key === "Enter" && picked >= 0) { e.preventDefault(); accept(options[picked]); }
    else if (e.key === "Enter") { close(); submit(); }
    else if ((e.key === "ArrowDown" || e.key === "ArrowUp") && options.length) {
      e.preventDefault();
      picked = (picked + (e.key === "ArrowDown" ? 1 : options.length)) % options.length;
      [...menu.children].forEach((c, i) => c.classList.toggle("on", i === picked));
    }
  });
}

completeNames($("command"), async () => {
  const text = $("command").value.trim();
  if (!text) return;
  const channel = text.match(/^([a-z_]\w*)\s*=(?!=)\s*(.+)$/i);
  if (!channel) {
    addCard(text);
  } else {
    const [, name, expr] = channel;
    const taken = Object.hasOwn(FUNCTIONS, name) || name === "pi" || SEPARATION.includes(name) || state.selected.some(n => state.data.get(n)?.columns[name]);
    if (taken) return report("command", `"${name}" is already a column or function, pick another name`);
    if (channels()[name] && !confirm(`Replace the channel "${name}"?`)) return;
    try { sourcesFor([expr]).sources[0]?.eval(expr); } catch (e) { return report("command", e.message); }
    if (!await save("channels", name, expr)) return;
    refresh();
    addCard(name);
  }
  report("command");
  $("command").value = "";
});

// ---- files ----

const age = mtime => {
  const s = Math.max(0, Date.now() / 1000 - mtime);
  return s < 60 ? "just now" : s < 3600 ? `${Math.floor(s / 60)} min ago` : s < 86400 ? `${Math.floor(s / 3600)} h ago` : `${Math.floor(s / 86400)} d ago`;
};

function renderFiles() {
  const label = state.selected.join(", ") || "no data", thin = state.selected.map(n => state.data.get(n)?.stride).find(s => s > 1);
  document.title = `${label} · ACE plots`;
  $("files").firstElementChild.textContent = (state.follow ? "Newest: " : "") + label + (thin ? ` (1 in ${thin} rows)` : "");
  $("files").firstElementChild.title = thin ? "Long file, so rows were skipped. Raise --max-rows to see more." : "Pick files to plot";
  const box = (checked, onchange, ...text) => h("label", {}, h("input", { type: "checkbox", checked, onchange }), ...text);
  $("files").querySelector(".menu").replaceChildren(
    box(state.follow, e => { state.follow = e.target.checked; selectFiles(state.selected); }, "Always show the newest file"), h("hr"),
    ...state.files.map(f => box(state.selected.includes(f.name), e => {
      state.follow = false;
      selectFiles(e.target.checked ? [...state.selected, f.name] : state.selected.filter(n => n !== f.name));
    }, f.name, h("small", {}, age(f.mtime)))));
}

/** Loads whatever is new or changed among the chosen files, then redraws. */
async function selectFiles(names) {
  state.selected = state.follow ? state.files.slice(0, 1).map(f => f.name) : names.filter(n => state.files.some(f => f.name === n));
  sessionStorage.setItem("files", JSON.stringify(state.follow ? null : state.selected));
  await Promise.all(state.selected.map(async name => {
    const { mtime } = state.files.find(f => f.name === name);
    if (state.data.get(name)?.mtime === mtime) return;
    try {
      const res = await fetch(`/data/${encodeURIComponent(name)}`);
      if (!res.ok) throw new Error((await res.json()).error);
      const d = new Dataset(name, parseCsv(await res.text()), state.config, unitOf);
      d.mtime = mtime;
      d.stride = Number(res.headers.get("X-Stride"));
      state.data.set(name, d);
      report(`file ${name}`);
    } catch (e) { report(`file ${name}`, `${name}.csv: ${e.message}`); }
  }));
  state.selected.forEach(fileColor);
  renderFiles();
  refresh();
}

let seen = "", loaded = "", configTime = 0;
async function poll() {
  try {
    const status = await api("/api/status"), now = JSON.stringify(status.files);
    report("server");
    if (status.config !== configTime) {
      configTime = status.config;
      await loadConfig();
      const typing = document.activeElement?.matches(".spec, #command");
      if (state.view !== null && !typing && !drafts[state.view] && !same(savedSpecs(state.view), state.cards.map(c => c.spec))) openView(state.view);
      else if (state.view !== null) { renderViews(); refresh(); }
    }
    // only load once the files stop changing, so a run in progress doesn't flicker
    if (now === seen && now !== loaded) {
      loaded = now;
      state.files = status.files;
      await selectFiles(state.selected);
    }
    seen = now;
  } catch {
    report("server", "Lost the connection to plot.py. Start it again to keep going.");
  }
  setTimeout(poll, POLL_MS);
}

// ---- start ----

$("events").onclick = () => { state.events = !state.events; $("events").setAttribute("aria-pressed", state.events); refresh(); };
$("events").setAttribute("aria-pressed", true);
$("reset").onclick = () => { state.zoom.clear(); for (const c of state.cards) { c.chart.yZoom.clear(); c.chart.setZoom(null); } };
$("help").onclick = () => { $("helpbox").showModal(); $("helpbox").scrollTop = 0; };
$("functions").append(...Object.entries(FUNCTIONS).map(([n, f]) => h("tr", {}, h("td", {}, h("code", {}, n)), h("td", {}, f[3]))));
addEventListener("pointerdown", e => { if (!$("files").contains(e.target)) $("files").open = false; });
matchMedia("(prefers-color-scheme: dark)").addEventListener("change", () => state.cards.forEach(c => c.chart.draw()));

const query = new URLSearchParams(location.search), plots = query.getAll("plot"), wanted = query.getAll("file");
history.replaceState(null, "", "/");
const status = await api("/api/status");
state.files = status.files;
configTime = status.config;
seen = loaded = JSON.stringify(status.files);
await loadConfig();
if (plots.length) drafts[CUSTOM] = plots;
const names = wanted.length ? wanted : JSON.parse(sessionStorage.getItem("files") ?? "null");
state.follow = !names;
const view = query.get("view");
if (view && !views()[view] && view !== CUSTOM) report("view", `No view called "${view}".`);
openView(plots.length ? CUSTOM : view ?? sessionStorage.getItem("view"));
await selectFiles(names ?? []);
setTimeout(poll, POLL_MS);
