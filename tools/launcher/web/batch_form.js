// defines a Monte Carlo, a sweep or a sensitivity study, and starts it

import { h, api, attempt, debounce, getPath, number } from "./ui.js";
import { store, subscribe } from "./store.js";
import { form, problemWith } from "./forms.js";
import { start, shortLabel, sampleValue } from "./run_view.js";

const KINDS = {
  monte_carlo: ["Monte Carlo", "Varies everything at random at the same time, to see how far results scatter."],
  sweep: ["Sweep", "Runs every combination of the values you list, to see how a parameter changes the flight."],
  sensitivity: ["Sensitivity", "Moves one parameter at a time up and down, to see which ones matter most."],
};
const SAMPLING = { random: "random", latin_hypercube: "Latin hypercube" };

/** Settings per kind. Shown with the same inputs as the config. */
const settings = () => {
  const { max_time } = store.config.sim ?? {};
  const monteCarlo = [
    { key: "samples", label: "Samples", type: "integer", min: 1, required: true },
    { key: "seed", label: "Seed", type: "integer", min: 0, required: true, help: "The same seed draws the same samples again" },
    { key: "sampling", label: "Sampling", type: "choice", options: Object.entries(SAMPLING).map(([value, label]) => ({ value, label })), help: "Latin hypercube spreads the samples evenly, so fewer are needed" },
    { key: "vary_imu_seed", label: "Vary the IMU seed", type: "bool", help: "Other sensor noise in every sample" },
  ];
  return [
    ...definition.kind === "monte_carlo" ? monteCarlo : [],
    { key: "max_time", label: "Stop at", type: "number", unit: "s", above: 0, required: !(max_time > 0), help: "Sim time to stop at. Empty uses the setup's", ...max_time > 0 ? { default: max_time } : {} },
    { key: "export_interval", label: "Export every", type: "number", unit: "s", min: 0, required: true, help: "Sim time between rows. Larger keeps the files small" },
    { key: "workers", label: "Runs at once", type: "integer", min: 1, required: true, help: `This computer has ${cpus} processor cores` },
  ];
};

let definition, cpus = 1, parameters = [], saved = [], selected = "";
let ui, loaded = "", preview = null, previewNumber = 0, visible = false;

const blank = () => ({ name: "", kind: "monte_carlo", samples: 100, seed: 1, sampling: "latin_hypercube", vary_imu_seed: true, export_interval: 1, workers: Math.max(1, cpus - 1), variations: [] });
const setupUrl = what => `/api/setups/${encodeURIComponent(store.setup.name)}/${what}`;
const parameter = path => parameters.find(p => p.path === path);
/** The value in the open config, with its unsaved edits. */
const nominal = p => { const v = getPath(store.config, p.path); return typeof v === "number" ? v : p.value; };

/* ---------- variations ---------- */

// a row keeps the fields of every kind, so switching between kinds loses nothing
const variation = (path, given = {}) => {
  const p = parameter(path), v = p ? nominal(p) : 0;
  const ends = v ? [v * 0.9, v * 1.1].map(x => Number(x.toPrecision(6))) : [0, 1];
  return { path, distribution: "normal", spread: 1, relative: v !== 0, list: !!given.values, values: [v], from: ends[0], to: ends[1], count: 5, ...given };
};

function cleanVariation(v, kind) {
  if (kind === "sweep") return v.list ? { path: v.path, values: v.values } : { path: v.path, from: v.from, to: v.to, count: v.count };
  const spread = { path: v.path, spread: v.spread, relative: v.relative };
  return kind === "monte_carlo" ? { ...spread, distribution: v.distribution } : spread;
}

/** The definition as the server wants it, without fields of other kinds. */
function cleaned() {
  const { samples, seed, sampling, vary_imu_seed, variations, ...rest } = definition;
  return { ...rest, max_time: rest.max_time ?? store.config.sim?.max_time, ...rest.kind === "monte_carlo" ? { samples, seed, sampling, vary_imu_seed } : {}, variations: variations.map(v => cleanVariation(v, rest.kind)) };
}

const finite = Number.isFinite;
function variationProblem(v) {
  if (!parameter(v.path)) return "not in this setup";
  if (definition.kind !== "sweep") return !finite(v.spread) ? "needs a spread" : v.spread <= 0 ? "spread has to be above 0" : v.relative && !nominal(parameter(v.path)) ? "is 0, so use an absolute spread" : "";
  if (v.list) return v.values.length && v.values.every(finite) ? "" : "needs a list of numbers";
  return !finite(v.from) || !finite(v.to) ? "needs a from and a to" : Number.isInteger(v.count) && v.count > 0 ? "" : "needs a count";
}

function rangeText(v) {
  const problem = variationProblem(v), p = parameter(v.path);
  if (problem) return problem;
  const unit = p.unit ? ` ${p.unit}` : "", x = nominal(p);
  if (definition.kind === "sweep") {
    const all = v.list ? v.values : Array.from({ length: v.count }, (_, i) => v.count === 1 ? v.from : v.from + (v.to - v.from) * i / (v.count - 1));
    return `${all.length > 6 ? [...all.slice(0, 3).map(a => number(a)), "…", number(all.at(-1))].join(", ") : all.map(a => number(a)).join(", ")}${unit}`;
  }
  const d = v.relative ? Math.abs(x) * v.spread / 100 : v.spread;
  // enough digits to tell the ends apart
  const digits = Math.min(12, Math.max(5, Math.ceil(Math.log10(Math.abs(x) / d || 1)) + 3)), ends = [x - d, x + d].map(a => number(a, digits));
  if (definition.kind === "sensitivity") return `${ends.join(" and ")}${unit}`;
  return `${ends.join(" to ")}${unit}${v.distribution === "normal" ? " (1 sigma)" : ""}`;
}

function numberBox(v, key, label, read = s => s.trim() ? Number(s) : NaN) {
  const value = v[key];
  return h("input", { value: Array.isArray(value) ? value.join(", ") : finite(value) ? value : "", ariaLabel: label, title: label, inputMode: "decimal", autocomplete: "off",
    className: Array.isArray(value) ? "" : "short", oninput: e => { v[key] = read(e.target.value); edited(); } });
}
const choice = (v, key, label, options, after = edited) => {
  const el = h("select", { ariaLabel: label, onchange: () => { v[key] = JSON.parse(el.value); after(); } }, options.map(([value, text]) => h("option", { value: JSON.stringify(value) }, text)));
  el.value = JSON.stringify(v[key]);
  return el;
};
const readList = s => s.split(/[,;\s]+/).filter(Boolean).map(Number);

function cells(v) {
  const p = parameter(v.path);
  if (definition.kind === "sweep") return [h("td", {}, h("span", { className: "row" },
    choice(v, "list", "How to give the values", [[false, "from, to"], [true, "list"]], () => { drawVariations(); edited(); }),
    ...v.list ? [numberBox(v, "values", "Values, with commas", readList)]
      : [numberBox(v, "from", "From"), "to", numberBox(v, "to", "To"), "in", numberBox(v, "count", "Number of values"), "values"]))];
  const spread = h("td", {}, h("span", { className: "row" }, "±", numberBox(v, "spread", "Spread"), choice(v, "relative", "Unit of the spread", [[true, "%"], [false, p?.unit || "absolute"]])));
  return definition.kind === "sensitivity" ? [spread] : [h("td", {}, choice(v, "distribution", "Distribution", [["normal", "normal"], ["uniform", "uniform"]])), spread];
}

function drawVariations() {
  const { kind, variations } = definition;
  const heads = ["Parameter", "Nominal", ...{ monte_carlo: ["Distribution", "Spread"], sweep: ["Values"], sensitivity: ["Spread"] }[kind], "Result", ""];
  ui.variations.replaceChildren(h("thead", {}, h("tr", {}, heads.map(t => h("th", {}, t)))), h("tbody", {}, variations.map(v => {
    const p = parameter(v.path);
    return h("tr", {}, h("td", { title: v.path }, p ? shortLabel(p) : v.path, h("div", { className: "small dim" }, p?.group ?? "")),
      h("td", { className: "num" }), ...cells(v), h("td"),
      h("td", {}, h("button", { onclick: () => { variations.splice(variations.indexOf(v), 1); drawVariations(); drawPicker(); edited(); } }, "Remove")));
  })));
  ui.variations.hidden = !variations.length;
  ui.noVariations.hidden = !!variations.length;
  drawRanges();
}

/** Updates the text cells without touching the inputs. */
function drawRanges() {
  definition.variations.forEach((v, i) => {
    const row = ui.variations.tBodies[0].rows[i], p = parameter(v.path), result = row.cells[row.cells.length - 2];
    row.cells[1].textContent = p ? `${number(nominal(p))} ${p.unit ?? ""}` : "–";
    result.textContent = rangeText(v);
    result.className = variationProblem(v) ? "bad" : "";
  });
}

function add(items) {
  const have = new Set(definition.variations.map(v => v.path));
  for (const [path, given] of items) if (parameter(path) && !have.has(path)) definition.variations.push(variation(path, given));
  drawVariations();
  drawPicker();
  edited();
}

/** The dispersions nearly every ascent study starts with. */
function addTypical() {
  const percent = { spread: 1, relative: true, distribution: "normal" }, place = { spread: 0.001, relative: false, distribution: "normal" };
  const items = parameters.flatMap(({ path }) => {
    if (/\.stage\.\d+\.(dry_mass|thrust_scale|burn_time_scale)$/.test(path)) return [[path, percent]];
    const site = path.match(/^rocket\.rockets\.(\d+)\.origin_(lat|lon)$/);
    const rocket = site && store.config.rocket.rockets[site[1]];
    return rocket && !rocket.start_in_orbit && !rocket.start_in_eci ? [[path, place]] : [];
  }).filter(([path, given]) => !given.relative || nominal(parameter(path)));
  definition.vary_imu_seed = true;
  drawSettings();
  add(items);
}

/** True if every typed word starts a word of the parameter's name, so "1" finds stage 1 but not rocket_1. */
function matches(p, typed) {
  const words = `${p.group} ${p.label} ${p.path.split(".").at(-1)}`.toLowerCase().split(/[^\w²]+/);
  return typed.every(t => words.some(w => w.startsWith(t)));
}

function drawPicker(selectFirst = false) {
  const typed = ui.search.value.toLowerCase().split(/[\s,:]+/).filter(Boolean), have = new Set(definition.variations.map(v => v.path));
  const hits = parameters.filter(p => !have.has(p.path) && matches(p, typed));
  const keep = new Set([...ui.picker.selectedOptions].map(o => o.value));
  ui.picker.replaceChildren(...[...Map.groupBy(hits, p => p.group)].map(([label, items]) => h("optgroup", { label },
    items.map(p => h("option", { value: p.path, title: p.path, selected: keep.has(p.path) }, `${shortLabel(p)}: ${number(nominal(p))} ${p.unit ?? ""}`)))));
  if (selectFirst && typed.length && hits.length && !ui.picker.selectedOptions.length) ui.picker.options[0].selected = true;
  ui.found.textContent = `${hits.length} of ${parameters.length} parameters`;
}

/* ---------- settings, saved definitions, preview ---------- */

function drawSettings() {
  ui.settings.replaceChildren(form(settings(), definition, { onChange: edited }));
}

function drawKind() {
  for (const radio of ui.kinds.querySelectorAll("input")) radio.checked = radio.value === definition.kind;
  ui.typical.disabled = definition.kind === "sweep";
  ui.typical.title = definition.kind === "sweep" ? "Too many combinations for a sweep" : "Dry mass, thrust and burn time of every stage 1%, launch position 0.001 deg (about 110 m), and the IMU seed";
  drawSettings();
  drawVariations();
}

function drawSaved() {
  const readonly = store.setup.readonly, original = saved.find(d => d.name === selected);
  ui.saved.replaceChildren(h("option", { value: "" }, saved.length ? "choose…" : "none saved"), ...saved.map(d => h("option", { value: d.name }, d.name)));
  ui.saved.value = original ? selected : "";
  ui.save.disabled = readonly;
  ui.saveAs.disabled = readonly;
  ui.remove.disabled = readonly || !original;
  ui.savedNote.textContent = readonly ? `${store.setup.name} is read only, so a definition can't be saved with it. You can still start it.`
    : original && !sameAs(original) ? "changed since it was saved" : "";
}
const sorted = d => JSON.stringify(d, (_, v) => v && typeof v === "object" && !Array.isArray(v) ? Object.fromEntries(Object.entries(v).sort()) : v);
const sameAs = other => sorted(cleaned()) === sorted(other);

function use(given) {
  definition = { ...blank(), ...given, variations: (given.variations ?? []).map(v => variation(v.path, v)) };
  drawKind();
  drawPicker();
  edited();
}

const storeList = list => attempt("batches", async () => {
  await api(setupUrl("batches"), { definitions: list });
  saved = list;
  return true;
});

async function saveAs(name) {
  if (!name) return;
  if (name !== selected && saved.some(d => d.name === name) && !confirm(`Replace the saved definition ${name}?`)) return;
  definition.name = name;
  const now = cleaned(), list = saved.some(d => d.name === name) ? saved.map(d => d.name === name ? now : d) : [...saved, now];
  if (await storeList(list)) selected = name;
  edited();
}
const askName = () => saveAs(prompt("Save this definition as:", selected || definition.name || KINDS[definition.kind][0])?.trim());

const localProblems = () => [
  ...definition.variations.length || (definition.kind === "monte_carlo" && definition.vary_imu_seed) ? [] : ["Add at least one parameter to vary."],
  ...settings().map(k => [k, problemWith(k, definition[k.key])]).filter(([, p]) => p).map(([k, p]) => `${k.label} ${p}.`),
  ...definition.variations.filter(variationProblem).map(v => `${parameter(v.path)?.label ?? v.path} ${variationProblem(v)}.`),
];

/** After every edit: texts, draft and preview. */
function edited() {
  drawRanges();
  drawSaved();
  localStorage.setItem(`batch-draft:${store.setup.name}`, JSON.stringify({ selected, definition: { ...cleaned(), max_time: definition.max_time } }));
  previewNumber++;
  preview = null;
  drawPreview();
  if (!localProblems().length) fetchPreview();
}

const fetchPreview = debounce(async () => {
  const mine = ++previewNumber;
  if (!visible || localProblems().length) return;
  let answer;
  try { answer = await api("/api/batches/preview", { setup: store.setup.name, definition: cleaned() }); } catch (e) { answer = { count: 0, columns: [], samples: [], problems: [e.message], warnings: [] }; }
  if (mine !== previewNumber) return;
  preview = answer;
  drawPreview();
}, 400);

function drawPreview() {
  const problems = [...localProblems(), ...preview?.problems ?? []];
  ui.start.disabled = !preview || problems.length > 0;
  ui.start.textContent = preview?.count ? `Start ${preview.count} runs` : "Start";
  ui.problems.replaceChildren(...problems.map(t => h("li", { className: "bad" }, t)), ...(preview?.warnings ?? []).map(t => h("li", { className: "warn" }, t)),
    ...store.dirty && !store.setup.readonly ? [h("li", { className: "dim" }, "The setup has unsaved changes. The preview uses the saved setup, and Start saves the changes first.")] : []);
  ui.count.textContent = problems.length ? "" : !preview ? "Working out the samples…" : `${preview.count} runs${preview.count > preview.samples.length ? `, the first ${preview.samples.length} are` : ""}:`;
  if (!preview) { ui.samples.classList.toggle("dim", true); return; }
  ui.samples.classList.toggle("dim", false);
  ui.samples.replaceChildren(
    h("thead", {}, h("tr", {}, h("th", {}, "#"), preview.columns.map(c => {
      const p = { ...c, ...parameter(c.path) };
      return h("th", { className: "num", title: c.path }, shortLabel(p), h("div", { className: "small" }, [p.group, p.unit].filter(Boolean).join(", ")));
    }))),
    h("tbody", {}, preview.samples.map((s, i) => h("tr", {}, h("td", {}, i + 1), preview.columns.map(c => h("td", { className: "num" }, sampleValue(s[c.path])))))));
}

/* ---------- loading ---------- */

/** Reads the parameters and saved definitions of the open setup. */
async function load() {
  const name = store.setup.name;
  const [found, list, system] = await Promise.all([api(setupUrl("parameters")), api(setupUrl("batches")), api("/api/system")]);
  if (store.setup.name !== name) return;
  parameters = found;
  saved = list;
  cpus = system.cpus;
  if (loaded === name) { drawKind(); drawPicker(); edited(); return; }
  loaded = name;
  let draft = null;
  try { draft = JSON.parse(localStorage.getItem(`batch-draft:${name}`)); } catch { /* start blank */ }
  selected = draft?.selected ?? saved[0]?.name ?? "";
  use(draft?.definition ?? saved[0] ?? {});
}
const refresh = () => attempt("batch", async () => { await load(); ui.root.hidden = false; });

export function init(root) {
  const button = (text, onclick, more = {}) => h("button", { onclick, ...more }, text);
  const pick = () => { add([...ui.picker.selectedOptions].map(o => [o.value])); ui.search.select(); };
  ui = {
    root,
    kinds: h("fieldset", { className: "kinds" }, h("legend", {}, "Kind"), Object.entries(KINDS).map(([value, [label, help]]) => h("label", {},
      h("input", { type: "radio", name: "batch-kind", value, onchange: () => { definition.kind = value; drawKind(); edited(); } }), h("strong", {}, label), h("span", { className: "dim" }, ` ${help}`)))),
    settings: h("div"),
    search: h("input", { type: "search", placeholder: "Search, such as stage 1 mass", ariaLabel: "Search parameters", oninput: () => drawPicker(true), onkeydown: e => { if (e.key === "Enter") pick(); } }),
    picker: h("select", { multiple: true, size: 9, ariaLabel: "Parameters", ondblclick: pick, onkeydown: e => { if (e.key === "Enter") pick(); } }),
    found: h("span", { className: "dim small" }),
    typical: button("Add a typical set", addTypical),
    variations: h("table"),
    noVariations: h("p", { className: "dim" }, "Nothing is varied yet. Choose parameters above and press Add."),
    saved: h("select", { ariaLabel: "Saved definitions", onchange: () => { const d = saved.find(o => o.name === ui.saved.value); if (d) { selected = d.name; use(d); } } }),
    save: button("Save", () => selected ? saveAs(selected) : askName()),
    saveAs: button("Save as…", askName),
    remove: button("Delete…", async () => {
      if (!confirm(`Delete the saved definition ${selected}?`)) return;
      if (await storeList(saved.filter(d => d.name !== selected))) selected = "";
      edited();
    }),
    savedNote: h("span", { className: "dim" }),
    label: h("input", { placeholder: "optional", autocomplete: "off" }),
    start: button("Start", async () => {
      ui.start.disabled = true;
      await start("/api/batches", { setup: store.setup.name, definition: cleaned(), label: ui.label.value.trim() || definition.name });
      drawPreview();
    }, { className: "primary" }),
    count: h("p"),
    problems: h("ul", { className: "plain" }),
    samples: h("table"),
  };
  root.hidden = true;
  root.append(h("div", { className: "single" },
    h("div", {},
      h("div", { className: "panel row" }, h("label", {}, "Saved definitions ", ui.saved), ui.save, ui.saveAs, ui.remove,
        button("New", () => { selected = ""; use({}); }), ui.savedNote),
      h("div", { className: "panel" }, ui.kinds, ui.settings),
      h("div", { className: "panel" }, h("h2", {}, "What varies"),
        h("div", { className: "row picker" }, ui.search, button("Add", pick), ui.typical, ui.found), ui.picker,
        ui.noVariations, h("div", { className: "scroll" }, ui.variations)),
      h("div", { className: "panel" }, h("h2", {}, "Samples"), ui.count, h("div", { className: "scroll samples" }, ui.samples))),
    h("div", { className: "panel runbox" }, h("h2", {}, "Start"),
      h("label", { className: "line" }, h("span", {}, "Label"), ui.label), h("div", { className: "row" }, ui.start), ui.problems)));

  subscribe(what => {
    if (!visible) return;
    if (what !== "config") refresh(); else if (loaded) { drawRanges(); drawPreview(); }
  });
}

export function show() { visible = true; if (store.setup) refresh(); }
export function hide() { visible = false; }
