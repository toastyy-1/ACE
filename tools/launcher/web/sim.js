// the Simulation section: sub-tabs, the single run form and the list of runs

import { h, api, attempt, debounce, ago } from "./ui.js";
import { store, subscribe, changed } from "./store.js";
import { form } from "./forms.js";
import { openRun, poll, start, isActive, runUrl, analysisLink, hasData, runName, stateClass, duration, elapsed, sizeText } from "./run_view.js";
import { bytesPerMinute, columnsButton, CSV_BYTES } from "./columns.js";
import * as batch from "./batch_form.js";
import { startsPanel } from "./starts_panel.js";

const PROGRAMS = { raylib: "raylib window", headless: "headless, no window", bgfx: "bgfx window (experimental)" };
const SLOW = 120;  // seconds after which a headless run with a delay per step gets a warning

const pages = {};   // name -> its element
let tabs, active, last = ["run"], shown = false, view = null, stopRuns = () => {}, runs = [];

export function init(root) {
  tabs = h("nav", { className: "row subtabs", ariaLabel: "Simulation" }, [["run", "Single run"], ["batch", "Batch"], ["runs", "Runs"]].map(([id, label]) => h("a", { href: `#sim/${id}` }, label)));
  active = h("span", { className: "row active" });
  for (const name of ["run", "batch", "runs", "view"]) pages[name] = h("div", { hidden: true });
  root.append(h("div", { className: "row simhead" }, tabs, active), ...Object.values(pages));
  initSingle(pages.run);
  batch.init(pages.batch);
  initList(pages.runs);
}

export function show(args) {
  // "#sim" alone goes back to where the user was
  if (!args.length) history.replaceState(null, "", `#sim/${last.map(encodeURIComponent).join("/")}`);
  last = args = args.length ? args : last;
  const id = args[0] === "runs" ? args.slice(1).join("/") : "", page = id ? "view" : pages[args[0]] ? args[0] : "run";
  for (const [name, el] of Object.entries(pages)) el.hidden = name !== page;
  for (const a of tabs.children) if (a.hash === `#sim/${id ? "runs" : page}`) a.setAttribute("aria-current", "page"); else a.removeAttribute("aria-current");

  if (view && view.id !== id && id) { view.destroy(); view = null; }
  if (id) (view ??= openRun(pages.view, id)).show(); else view?.hide();
  if (page === "batch") batch.show(); else batch.hide();
  if (page === "run") single.starts.show();
  shown = true;
  watchRuns();
}

export function hide() {
  shown = false;
  view?.hide();
  batch.hide();
  stopRuns();
}

/** Keeps the list and the active runs in the header current, often only while something runs. */
function watchRuns() {
  stopRuns();
  if (!shown) return;
  stopRuns = poll("runs", async () => {
    runs = await api("/api/runs");
    drawActive();
    if (!pages.runs.hidden) drawList();
    return runs.some(isActive);
  }, 1500);
}

function drawActive() {
  const links = runs.filter(isActive).map(r => ({ href: `#sim/runs/${r.id}`, text: `${runName(r)} (${r.progress && r.kind === "batch" ? `${r.progress.done} of ${r.progress.total}` : r.state})` }));
  if (links.length !== active.children.length - 1) active.replaceChildren(h("span", { className: "dim" }, links.length ? "Running:" : ""), ...links.map(() => h("a")));
  links.forEach((l, i) => { const a = active.children[i + 1]; a.href = l.href; if (a.textContent !== l.text) a.textContent = l.text; });
}

/* ---------- single run ---------- */

// the forms outlive a save, which replaces store.config, so they always look up the current one
const config = new Proxy({}, {
  get: (_, part) => store.config[part],
  set: (_, part, value) => { store.config[part] = value; return true; },
  deleteProperty: (_, part) => { if (store.setup.config[part]) store.config[part] = {}; else delete store.config[part]; return true; },
});

let single, problems = [], checkNumber = 0;

function groups(part) {
  return store.schema[part].map(g => h("details", { className: "group", open: !g.closed }, h("summary", {}, g.group),
    form(g.keys.map(k => ({ ...k, key: `${part}.${k.key}` })), config, { onChange: changed, readonly: store.setup.readonly })));
}

function initSingle(root) {
  const redraw = () => drawWarnings();
  const program = h("select", { value: "", onchange: () => { localStorage.setItem("program", program.value); redraw(); } }, Object.entries(PROGRAMS).map(([value, label]) => h("option", { value }, label)));
  program.value = PROGRAMS[localStorage.getItem("program")] ? localStorage.getItem("program") : "raylib";
  single = {
    program,
    label: h("input", { autocomplete: "off" }),
    interval: h("input", { placeholder: "as in setup", inputMode: "decimal", autocomplete: "off", oninput: redraw }),
    columns: columnsButton(undefined, { rockets: () => store.config?.rocket?.rockets ?? [], inherit: true }),
    record: h("input", { type: "checkbox", onchange: redraw }),
    fast: h("input", { type: "checkbox", onchange: redraw }),
    button: h("button", { className: "primary", onclick: startSingle }, "Run"),
    notes: h("ul", { className: "plain" }),
    sim: h("div"), imu: h("div"),
    starts: startsPanel(),
  };
  single.columns.addEventListener("change", redraw);
  const line = (label, input, unit) => h("label", { className: "line" }, h("span", {}, label), input, unit ? h("span", { className: "unit" }, unit) : null);
  root.append(h("div", { className: "single settings" },
    h("div", {}, single.starts.el,
      h("div", { className: "columns" },
        h("div", { className: "panel" }, h("h2", {}, "Sim settings"), single.sim),
        h("div", { className: "panel" }, h("h2", {}, "IMU error model"), single.imu))),
    h("div", { className: "panel runbox" }, h("h2", {}, "Run"),
      line("Program", program), line("Label", single.label), line("Export every", single.interval, "s"), line("Columns", single.columns),
      h("label", {}, single.record, "Record all rockets"),
      h("label", { title: "No delay per step" }, single.fast, "Full speed"),
      h("div", { className: "row" }, single.button), single.notes)));
  subscribe(what => {
    if (what === "setup") {
      single.sim.replaceChildren(...groups("sim"));
      single.imu.replaceChildren(...groups("imu"));
      problems = store.setup.problems ?? [];
    }
    if (what !== "saved") check();
    drawWarnings();
  });
}

const check = debounce(async () => {
  const mine = ++checkNumber;
  try {
    const answer = await api("/api/check", { setup: store.setup.name, config: store.config });
    if (mine === checkNumber) { problems = answer.problems; drawWarnings(); }
  } catch { /* the check is only a help, saving and running report real errors */ }
}, 500);

const intervalValue = () => single.interval.value.trim() === "" ? undefined : Number(single.interval.value);

function warnings() {
  const { sim = {}, rocket } = store.config, rockets = rocket?.rockets ?? [], out = [];
  const headless = single.program.value === "headless", interval = intervalValue();
  const { max_time = 0, step_delay = 0.001, time_step = 0.01 } = sim, delay = single.fast.checked ? 0 : step_delay;
  single.interval.setAttribute("aria-invalid", interval !== undefined && !(interval >= 0));
  if (!(max_time > 0)) { if (headless) out.push(["warn", "No stop time"]); }
  else if (delay > 0) {
    const real = max_time / time_step * delay;
    out.push([headless && real > SLOW ? "warn" : "dim", `Takes at least ${duration(real)}`]);
  }
  if (!rockets.length) out.push(["bad", "No rockets"]);
  else if (!single.record.checked && !rockets.some(r => r.track_data)) out.push(["warn", "No rocket records data"]);
  else if (!(interval < 0)) {
    const recorded = rockets.filter(r => single.record.checked || r.track_data);
    out.push(["dim", `${sizeText(bytesPerMinute(recorded, { interval, names: single.columns.names, step: time_step, bytes: CSV_BYTES }))} per minute of flight`]);
  }
  const elsewhere = problems.filter(p => p.path.startsWith("rocket"));
  for (const p of problems) if (!elsewhere.includes(p)) out.push([p.level === "error" ? "bad" : "warn", p.text]);
  // the Rockets section shows these in full
  for (const [level, className] of [["error", "bad"], ["warn", "warn"]]) {
    const found = elsewhere.filter(p => p.level === level), at = found[0]?.path.match(/^rocket\.rockets\.(\d+)/)?.[1] ?? 0;
    if (found.length) out.push([className, h("a", { href: `#rockets/${at}`, className, title: found.map(p => p.text).join("\n") }, `${found.length} ${level === "error" ? "error" : "warning"}${found.length > 1 ? "s" : ""} in Rockets`)]);
  }
  return out;
}

function drawWarnings() {
  if (!store.config) return;
  single.notes.replaceChildren(...warnings().map(([className, content]) => h("li", { className }, content)));
}

async function startSingle() {
  const values = {}, interval = intervalValue();
  if (interval !== undefined && !(interval >= 0)) return single.interval.focus();
  (store.config.rocket?.rockets ?? []).forEach((_, i) => {
    if (single.record.checked) values[`rocket.rockets.${i}.track_data`] = true;
    if (interval !== undefined) values[`rocket.rockets.${i}.export_interval`] = interval;
    if (single.columns.names) values[`rocket.rockets.${i}.export_columns`] = single.columns.names;
  });
  if (single.fast.checked) values["sim.step_delay"] = 0;
  single.button.disabled = true;
  await start("/api/runs", { setup: store.setup.name, program: single.program.value, values, label: single.label.value.trim() });
  single.button.disabled = false;
}

/* ---------- list of runs ---------- */

let list;
const rows = new Map(), sizes = new Map();

function initList(root) {
  list = {
    all: h("input", { type: "checkbox", ariaLabel: "Select all", onchange: () => { for (const r of rows.values()) if (!r.el.hidden) r.box.checked = list.all.checked && !r.box.disabled; drawSelected(); } }),
    filter: h("input", { type: "search", placeholder: "Search runs", ariaLabel: "Search runs", oninput: () => drawList() }),
    remove: h("button", { hidden: true, onclick: () => remove([...rows.values()].filter(r => r.box.checked && !r.el.hidden).map(r => r.run)) }, "Delete selected…"),
    empty: h("div", { className: "row" }, h("a", { className: "button", href: "#sim/run" }, "New run"), h("a", { className: "button", href: "#sim/batch" }, "New batch")),
    body: h("tbody"),
  };
  list.table = h("table", {}, h("thead", {}, h("tr", {}, h("th", {}, list.all),
    ["Label", "Setup", "Kind", "Program", "State", "Started", "Duration", "Size", ""].map(t => h("th", {}, t)))), list.body);
  root.append(h("div", { className: "panel" }, list.bar = h("div", { className: "row" }, list.filter, list.remove), list.empty, h("div", { className: "scroll" }, list.table)));
}

function makeRow(run) {
  const box = h("input", { type: "checkbox", ariaLabel: `Select ${run.id}`, onchange: drawSelected });
  const label = h("input", { value: run.label ?? "", placeholder: run.id, ariaLabel: "Label", onchange: () => attempt("label", async () => {
    row.run.label = (await api(`${runUrl(run.id)}/label`, { label: label.value.trim() })).label;
  }) });
  const cells = Array.from({ length: 7 }, () => h("td"));
  const analyze = h("a", { href: analysisLink(run) }, "Analysis"), del = h("button", { className: "drop", onclick: () => remove([row.run]) }, "Delete…");
  const el = h("tr", {}, h("td", {}, box), h("td", {}, label), cells, h("td", {}, h("span", { className: "row" }, h("a", { href: `#sim/runs/${run.id}` }, "Open"), analyze, del)));
  const row = { run, el, box, label, cells, analyze, del };
  return row;
}

function drawList() {
  const ids = new Set(runs.map(r => r.id)), words = list.filter.value.trim().toLowerCase();
  for (const [id, row] of rows) if (!ids.has(id)) { row.el.remove(); rows.delete(id); }
  let before = list.body.firstChild;
  for (const run of runs) {
    let row = rows.get(run.id);
    if (!row) { row = makeRow(run); rows.set(run.id, row); list.body.insertBefore(row.el, before); }
    before = row.el.nextSibling;
    row.run = run;
    if (document.activeElement !== row.label) row.label.value = run.label ?? "";
    const progress = run.kind === "batch" && run.progress ? ` ${run.progress.done}/${run.progress.total}` : "";
    [run.setup, run.kind, run.program, `${run.state}${progress}`, run.started ? ago(run.started) : "–", duration(elapsed(run)), sizeText(sizes.get(run.id))]
      .forEach((text, i) => { if (row.cells[i].textContent !== text) row.cells[i].textContent = text; });
    row.cells[3].className = stateClass(run.state);
    row.cells[3].title = run.message ?? "";
    row.cells[4].title = run.started ? new Date(run.started * 1000).toLocaleString() : "";
    row.analyze.hidden = !hasData(run);
    row.box.disabled = row.del.disabled = isActive(run);
    row.el.hidden = !`${run.label ?? ""} ${run.setup} ${run.id}`.toLowerCase().includes(words);
  }
  list.empty.hidden = runs.length > 0;
  list.table.hidden = list.bar.hidden = !runs.length;
  drawSelected();
  fillSizes();
}

/** Asks for the sizes one by one, because measuring a large batch takes a while. */
let measuring = false;
async function fillSizes() {
  if (measuring) return;
  measuring = true;
  try {
    for (const run of runs.filter(r => !isActive(r) && !sizes.has(r.id))) {
      if (pages.runs.hidden || !shown) break;
      const { size } = await api(runUrl(run.id));
      // the server measures a folder every 30 s, so right after a run it isn't final
      if (Number.isFinite(size) && Date.now() / 1000 - run.ended > 40) sizes.set(run.id, size);
      const row = rows.get(run.id);
      if (row) row.cells[6].textContent = sizeText(size);
    }
  } catch { /* deleted meanwhile, or the next poll reports it */ }
  measuring = false;
}

function drawSelected() {
  const n = [...rows.values()].filter(r => r.box.checked && !r.el.hidden).length;
  if (!n) list.all.checked = false;
  list.remove.hidden = !n;
  list.remove.textContent = `Delete ${n}…`;
}

async function remove(chosen) {
  if (!confirm(chosen.length === 1 ? `Delete ${runName(chosen[0])} and its data?` : `Delete ${chosen.length} runs and their data?`)) return;
  await attempt("delete", async () => {
    for (const run of chosen) {
      await api(`${runUrl(run.id)}/delete`, {});
      if (view?.id === run.id) { view.destroy(); view = null; }
    }
  });
  watchRuns();
}
