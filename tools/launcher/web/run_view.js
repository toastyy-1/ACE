// one run or batch: state, log, live values and plots

import { h, api, attempt, report, debounce, number } from "./ui.js";
import { store, save } from "./store.js";
import { Chart } from "./chart.js";

const LOG_LINES = 5000;  // most lines kept in the page
const LIVE_CHANNELS = ["t", "altitude", "airspeed", "mach", "dyn_pressure", "aoa", "stage", "m_fuel"];
const DASHES = [[], [6, 3], [2, 3], [9, 3, 2, 3]];
const RAD = { rad: 180 / Math.PI, "rad/s": 180 / Math.PI };

/* ---------- shared with the other parts of the section ---------- */

export const isActive = run => ["queued", "building", "running"].includes(run.state);
export const runUrl = id => `/api/runs/${id.split("/").map(encodeURIComponent).join("/")}`;
export const analysisLink = run => run.kind === "batch" ? `#analysis/batch/${run.id}` : `#analysis/flight/${run.id}`;
/** False if there is nothing to analyze: no rocket recorded, or no sample is done. */
export const hasData = run => run.kind === "batch" ? run.progress?.done > 0 : run.kind === "sample" ? !onlyResults(run) : run.tracked?.length > 0;
export const runName = run => run.label || `${run.setup}, ${run.id.split("/").at(-1)}`;
const onlyResults = run => !!run.request?.definition?.results_only; // its flights are deleted
export const stateClass = state => ({ done: "good", failed: "bad", stopped: "warn" })[state] ?? "";

export function duration(seconds) {
  if (!Number.isFinite(seconds)) return "–";
  const s = Math.max(0, seconds);
  if (s < 10) return `${s.toFixed(1)} s`;
  const whole = Math.round(s), min = Math.floor(whole / 60);
  if (whole < 60) return `${whole} s`;
  return min < 60 ? `${min} min ${whole % 60} s` : `${Math.floor(min / 60)} h ${min % 60} min`;
}
export const sizeText = bytes => !Number.isFinite(bytes) ? "–" : bytes < 1e6 ? `${Math.ceil(bytes / 1e3)} kB` : bytes < 1e9 ? `${(bytes / 1e6).toFixed(1)} MB` : `${(bytes / 1e9).toFixed(2)} GB`;
export const elapsed = run => run.started ? (run.ended ?? Date.now() / 1000) - run.started : NaN;

/** Calls fn, waits ms after its answer, and repeats until it returns false. Returns a function that stops it. */
export function poll(source, fn, ms) {
  let timer, stopped = false;
  const tick = async () => {
    let again = true, wait = ms;
    try {
      again = await fn() !== false;
      report("connection");
      if (!stopped) report(source);
    } catch (e) {
      if (stopped) return;
      report(e.status ? source : "connection", e.message);
      again = e.status !== 404;
      wait = 3 * ms;
    }
    if (again && !stopped) timer = setTimeout(tick, wait);
  };
  tick();
  return () => { stopped = true; clearTimeout(timer); report(source); };
}

/** Starts a run or batch with the setup as it is on disk, saving unsaved edits first, and opens its view. */
export const start = (path, body) => attempt("start", async () => {
  const { setup, dirty } = store;
  if (setup?.name === body.setup && dirty && !setup.readonly && !await save()) return;
  const run = await api(path, body);
  location.hash = `#sim/runs/${run.id}`;
  return run;
});

/** A parameter's name without its group, which the label starts with. */
export const shortLabel = p => p.label.startsWith(`${p.group}: `) ? p.label.slice(p.group.length + 2) : p.label;
/** A sampled value, with enough digits to tell samples apart. */
export const sampleValue = v => Number.isInteger(v) ? String(v) : number(v, 7);

const remember = (name, value) => localStorage.setItem(name, JSON.stringify(value));
function recall(name, fallback) {
  try { return JSON.parse(localStorage.getItem(name)) ?? fallback; } catch { return fallback; }
}
const setText = (el, text) => { if (el.textContent !== text) el.textContent = text; };

/* ---------- log ---------- */

function logPanel(id) {
  let lines = [], next = 0, following = true;
  const source = h("select", { ariaLabel: "Log source" }, [["", "all sources"], ["launcher", "launcher"], ["build", "build"], ["sim", "sim"]].map(([value, label]) => h("option", { value }, label)));
  const words = h("input", { type: "search", placeholder: "filter", ariaLabel: "Filter the log", size: 14 });
  const errors = h("input", { type: "checkbox" });
  const count = h("span", { className: "dim small" });
  const box = h("div", { className: "log", tabIndex: 0 });
  const end = h("button", { hidden: true, onclick: () => { following = true; toEnd(); } }, "Go to the end");
  const copy = h("button", { onclick: async () => {
    await attempt("copy", () => navigator.clipboard.writeText(lines.filter(shown).map(l => l.text).join("\n")));
    copy.textContent = "Copied";
    setTimeout(() => { copy.textContent = "Copy"; }, 1500);
  } }, "Copy");

  const shown = l => (!source.value || l.source === source.value) && (!errors.checked || l.level === "error")
    && l.text.toLowerCase().includes(words.value.trim().toLowerCase());
  const row = l => h("div", { className: `${l.source} ${l.level}`, title: `${l.source}, ${new Date(l.time * 1000).toLocaleTimeString()}` }, l.text || " ");
  const toEnd = () => { box.scrollTop = box.scrollHeight; end.hidden = true; };

  function append(fresh) {
    box.append(...fresh.filter(shown).slice(-LOG_LINES).map(row));
    if (following) while (box.childElementCount > LOG_LINES) box.firstChild.remove();
    setText(count, `${lines.length} lines${box.childElementCount < lines.length ? `, ${box.childElementCount} shown` : ""}`);
    if (following) toEnd();
  }
  const redraw = () => { box.replaceChildren(); append(lines); };
  box.addEventListener("scroll", () => {
    following = box.scrollHeight - box.scrollTop - box.clientHeight < 24;
    end.hidden = following;
  });
  source.onchange = errors.onchange = redraw;
  words.oninput = debounce(redraw, 200);

  const el = h("div", { className: "panel logpanel" },
    h("div", { className: "row" }, h("strong", {}, "Log"), source, words, h("label", {}, errors, "errors only"), copy, end, count), box);

  /** Fetches the lines that are new since the last call. */
  async function update() {
    for (let i = 0; i < 50; i++) {
      const answer = await api(`${runUrl(id)}/log?from=${next}`);
      if (!answer.lines.length) return;
      next = answer.next;
      lines = lines.concat(answer.lines).slice(-20 * LOG_LINES);
      append(answer.lines);
    }
  }
  return { el, update, toEnd: () => { if (following) toEnd(); } };
}

/* ---------- live values and plots ---------- */

/** A table of the last row of every source, with a chooser for its columns. */
function valuesPanel() {
  let channels = recall("live-channels", LIVE_CHANNELS), listed = null, built = "";
  const table = h("table", { className: "values" });
  const filter = h("input", { type: "search", placeholder: "filter", ariaLabel: "Filter the values" });
  const list = h("div", { className: "checks" });
  const chooser = h("details", {}, h("summary", {}, "Values"),
    h("div", { className: "row" }, filter, h("button", { onclick: () => choose(LIVE_CHANNELS) }, "Defaults")), list);
  let onChoose = () => {};

  function choose(names) {
    channels = names;
    remember("live-channels", names);
    for (const box of list.querySelectorAll("input")) box.checked = names.includes(box.value);
    onChoose();
  }
  filter.oninput = () => {
    const words = filter.value.trim().toLowerCase();
    for (const label of list.querySelectorAll("label")) label.hidden = !`${label.textContent} ${label.title}`.toLowerCase().includes(words);
    for (const group of list.children) group.hidden = ![...group.querySelectorAll("label")].some(l => !l.hidden);
  };

  async function fillChooser(source) {
    if (listed === source || !chooser.open) return;
    const all = await api("/api/channels", { source });
    listed = source;
    list.replaceChildren(...[...Map.groupBy(all, c => c.group)].map(([group, items]) => h("fieldset", {}, h("legend", {}, group),
      items.map(c => h("label", { title: c.help ?? "" },
        h("input", { type: "checkbox", value: c.name, checked: channels.includes(c.name), onchange: e => choose(e.target.checked ? [...channels, c.name] : channels.filter(n => n !== c.name)) }),
        c.name)))));
    filter.oninput();
  }

  function build(sources, units) {
    table.replaceChildren(
      h("thead", {}, h("tr", {}, h("th", {}, "Rocket"), channels.map((c, i) => h("th", { className: "num" }, c === "t" ? "time" : c, units[i] ? h("span", { className: "small" }, ` ${units[i]}`) : null)))),
      h("tbody", {}, sources.map(s => h("tr", {}, h("td", {}, s.split(":").at(-1)), channels.map(() => h("td", { className: "num" }, "–"))))));
  }

  /** Returns a text that changes when there is new data, or "" without any. */
  async function update(sources) {
    const latest = await api("/api/latest", { sources, channels });
    const values = latest.map(l => new Map(l.values.map(v => [v.name, v])));
    const units = channels.map(c => values.find(m => m.has(c))?.get(c).unit ?? "");
    const key = JSON.stringify([sources, channels, units]);
    if (key !== built) build(sources, units.map(u => RAD[u] ? u.replace("rad", "deg") : u));
    built = key;
    for (const [i, entry] of latest.entries()) {
      const cells = table.tBodies[0].rows[sources.indexOf(entry.source)]?.cells;
      if (cells) channels.forEach((c, j) => setText(cells[j + 1], number((values[i].get(c)?.value ?? NaN) * (RAD[units[j]] ?? 1))));
    }
    const rows = latest.reduce((n, l) => n + (l.rows ?? 0), 0);
    if (rows) await fillChooser(sources[0]);
    return rows ? `${rows} ${latest.map(l => l.t)}` : "";
  }
  return { el: h("div", {}, h("div", { className: "scroll" }, table), chooser), chooser, update, set onChoose(fn) { onChoose = fn; } };
}

/** Plots of a view from plots.json, and of lines typed by the user. */
function plotsPanel(onChange) {
  let plots = null, cards = [], range = null;
  const view = h("select", { ariaLabel: "Plots" });
  const own = h("textarea", { rows: 3, spellcheck: false, value: recall("live-specs", ""), placeholder: "Speed: airspeed, climb_rate\naltitude vs downrange", ariaLabel: "Your own plots" });
  const grid = h("div", { className: "plots" });
  const ownBox = h("details", { open: !!own.value }, h("summary", {}, "Custom plots"), own);

  const specs = () => [...(plots.views[view.value] ?? []), ...own.value.split("\n").map(s => s.trim()).filter(Boolean)];
  view.onchange = () => { remember("live-view", view.value); onChange(); };
  own.oninput = debounce(() => { remember("live-specs", own.value); onChange(); }, 600);

  function hover(t) {
    for (const card of cards) {
      const values = card.chart.drawOver(t);
      card.values.forEach((el, i) => setText(el, values[i] ? `${number(values[i].y)} ${values[i].unit ?? ""}` : ""));
    }
  }
  function zoom(card, wanted) {
    if (!card.isTime) return card.chart.setZoom(wanted);
    range = wanted;
    for (const c of cards) if (c.isTime) c.chart.setZoom(range);
    onChange();
  }

  function makeCard(spec) {
    const card = { spec, values: [], legendKey: "", isTime: true };
    card.title = h("strong", {}, spec);
    card.legend = h("div", { className: "legend small" });
    card.problem = h("p", { className: "small warn" });
    card.box = h("div", { className: "plot" });
    card.el = h("div", { className: "card" }, card.title, card.legend, card.problem, card.box);
    card.chart = new Chart(card.box, { onHover: hover, onZoom: r => zoom(card, r) });
    return card;
  }

  function draw(card, plot, several) {
    const series = plot.series.map(s => {
      const rocket = s.source?.split(":").at(-1) ?? "", n = several ? sourceIndex(plot, s) : s.y_index ?? 0;
      return { label: several ? `${rocket} ${s.label}` : s.label, unit: s.unit ?? "", color: `s${n % 8 + 1}`, dash: several ? DASHES[(s.y_index ?? 0) % DASHES.length] : [], x: s.x, y: s.y, t: s.t };
    });
    setText(card.title, plot.title);
    setText(card.problem, plot.problems?.join(", ") ?? "");
    card.box.hidden = !series.length;
    const key = JSON.stringify(series.map(s => [s.label, s.color]));
    if (key !== card.legendKey) {
      card.legendKey = key;
      card.values = series.map(() => h("span", { className: "dim" }));
      card.legend.replaceChildren(...series.map((s, i) => {
        const line = h("i", {});
        line.style.borderTop = `2px ${s.dash.length ? "dashed" : "solid"} var(--${s.color})`;
        return h("span", {}, line, s.label, " ", card.values[i]);
      }));
    }
    card.isTime = !!plot.x.is_time;
    const events = plot.events?.filter((e, i, all) => all.findIndex(o => o.t === e.t && o.label === e.label) === i) ?? [];
    card.chart.setData({ x: { label: plot.x.label, unit: plot.x.unit ?? "", isTime: card.isTime }, series, events, displayUnits: plots.display_units ?? {} });
  }
  const sourceIndex = (plot, s) => [...new Set(plot.series.map(o => o.source))].indexOf(s.source);

  async function update(sources) {
    if (!plots) {
      plots = await api("/api/plots");
      const names = Object.keys(plots.views), wanted = recall("live-view");
      view.replaceChildren(...names.map(n => h("option", { value: n }, n)));
      view.value = [wanted, "Live", "Overview"].find(n => names.includes(n)) ?? names[0];
    }
    const wanted = specs();
    if (JSON.stringify(wanted) !== JSON.stringify(cards.map(c => c.spec))) {
      cards.forEach(c => c.chart.destroy());
      cards = wanted.map(makeCard);
      grid.replaceChildren(...cards.map(c => c.el));
    }
    await Promise.all(cards.map(async card => {
      try {
        const plot = await api("/api/plot", { sources, spec: card.spec, range: card.isTime ? range : null, points: 800, events: true });
        if (card.el.isConnected) draw(card, plot, sources.length > 1);
      } catch (e) {
        if (!e.status) throw e;
        setText(card.problem, e.message);
      }
    }));
  }
  return { el: h("div", {}, ownBox, grid), view, update, destroy: () => cards.forEach(c => c.chart.destroy()) };
}

/** Live data of one run. */
function dataPanel(id, onChange) {
  let last = "";
  const rocket = h("select", { ariaLabel: "Rocket", onchange: () => onChange() });
  const note = h("p", { className: "dim" }, "Waiting for data");
  const values = valuesPanel(), plots = plotsPanel(() => onChange());
  values.onChoose = () => onChange();
  values.chooser.addEventListener("toggle", () => { if (values.chooser.open) onChange(); });
  const plotsLabel = h("label", {}, "Plots ", plots.view), csv = h("a", { className: "button", download: "" }, "CSV");
  const el = h("div", { className: "panel" },
    h("div", { className: "row" }, h("strong", {}, "Data"), h("label", {}, "Rocket ", rocket), plotsLabel, csv), note, values.el, plots.el);
  const show = hasData => { note.hidden = hasData; for (const part of [plotsLabel, csv, values.el, plots.el]) part.hidden = !hasData; };
  show(false);

  function sources(run) {
    const tracked = run.tracked ?? [];
    if (rocket.options.length !== tracked.length + (tracked.length > 1)) {
      rocket.replaceChildren(...tracked.map(n => h("option", { value: n }, n)), ...tracked.length > 1 ? [h("option", { value: "" }, "all rockets")] : []);
    }
    return (rocket.value ? [rocket.value] : tracked).map(n => `${id}:${n}`);
  }

  async function update(run, force) {
    const wanted = sources(run);
    if (!wanted.length) {
      setText(note, "No rocket records data");
      return show(false);
    }
    let now = "";
    try { now = await values.update(wanted); } catch (e) { if (!e.status) throw e; }
    show(now !== "");
    csv.hidden ||= wanted.length > 1;
    csv.href = `/api/csv?source=${encodeURIComponent(wanted[0])}`;
    setText(note, isActive(run) ? "Waiting for data" : onlyResults(run) ? "Only the results were kept" : "No data");
    if (now && (force || now !== last)) await plots.update(wanted);
    last = now;
  }
  return { el, update, destroy: plots.destroy };
}

/* ---------- batches ---------- */

function samplesPanel(run) {
  const rows = new Map();
  let paths = null, labels = new Map(), first = null, samples = [];
  const bar = h("progress", { max: 1, value: 0, ariaLabel: "Progress" }), text = h("span");
  const state = h("select", { ariaLabel: "Samples to show", onchange: () => fill() }, ["all", "queued", "running", "done", "failed", "stopped"].map(s => h("option", { value: s === "all" ? "" : s }, s)));
  const head = h("tr"), body = h("tbody"), exported = h("code", { className: "dim" });
  const exporter = h("button", { hidden: true, onclick: () => attempt("export", async () => {
    exporter.disabled = true;
    setText(exporter, "Exporting…");
    setText(exported, (await api(`/api/batches/${encodeURIComponent(run.id)}/csv`, {})).folder);
  }).finally(() => { exporter.disabled = false; setText(exporter, "Export CSVs"); }) }, "Export CSVs");
  const el = h("div", { className: "panel" },
    h("div", { className: "row" }, bar, text),
    h("div", { className: "row" }, h("strong", {}, "Samples"), h("label", {}, "Show ", state), exporter, exported),
    h("div", { className: "scroll samples" }, h("table", {}, h("thead", {}, head), body)));

  function progress(now) {
    const { done = 0, total = 0 } = now.progress ?? {}, seconds = Date.now() / 1000;
    bar.max = total || 1;
    bar.value = done;
    // the first runs of a batch may have waited for a build, so measure the speed from here on
    if (now.state === "running") first ??= { done, seconds };
    const rate = first && done > first.done ? (done - first.done) / (seconds - first.seconds) : done / elapsed(now);
    const left = isActive(now) && done && done < total ? `, about ${duration((total - done) / rate)} left` : "";
    setText(text, `${done} of ${total} done${left}`);
  }

  function fill() {
    for (const s of samples) {
      let row = rows.get(s.id);
      if (!row) {
        const id = s.id.split("/").at(-1);
        row = h("tr", {}, h("td", {}, h("a", { href: `#sim/runs/${run.id}/${id}` }, id)), h("td"), h("td"), paths.map(p => h("td", { className: "num" }, sampleValue(s.values?.[p]))));
        rows.set(s.id, row);
        body.append(row);
      }
      setText(row.cells[1], s.state);
      row.cells[1].className = stateClass(s.state);
      setText(row.cells[2], s.message ?? "");
      row.hidden = !!state.value && s.state !== state.value;
    }
  }

  async function update(now) {
    progress(now);
    exporter.hidden = onlyResults(run) || isActive(now) || !now.progress?.done;
    samples = await api(`/api/batches/${encodeURIComponent(run.id)}/samples`);
    if (!paths && samples.length) {
      try { labels = new Map((await api(`/api/setups/${encodeURIComponent(run.setup)}/parameters`)).map(p => [p.path, p])); } catch (e) { if (!e.status) throw e; }
      paths = [...new Set(samples.flatMap(s => Object.keys(s.values ?? {})))];
      head.replaceChildren(h("th", {}, "Sample"), h("th", {}, "State"), h("th", {}, "Message"), ...paths.map(p => {
        const known = labels.get(p);
        return h("th", { className: "num", title: p }, known ? shortLabel(known) : p.split(".").at(-1), h("div", { className: "small" }, known ? `${known.group}${known.unit ? `, ${known.unit}` : ""}` : p));
      }));
    }
    fill();
  }
  return { el, update, destroy() {} };
}

/* ---------- the view ---------- */

/** Builds the view of a run in root. show() and hide() start and stop its timers. */
export function openRun(root, id) {
  let run = null, stops = [], shown = false, log, data, force = false, pass = 0;
  const title = h("h2"), state = h("span"), time = h("span"), message = h("p"), about = h("span", { className: "dim" });
  const parent = h("a", { href: `#sim/runs/${id.split("/")[0]}`, hidden: !id.includes("/") }, "Back to the batch");
  const stop = h("button", { onclick: () => attempt("stop", async () => { stop.disabled = true; await api(`${runUrl(id)}/stop`, {}); }).finally(() => { stop.disabled = false; }) }, "Stop");
  const analyze = h("a", { className: "button" }, "Open in analysis");
  const again = h("button", { onclick: runAgain }, "Run again");
  const place = h("div", { className: "runview" });
  root.replaceChildren(h("div", { className: "panel" }, h("div", { className: "row" }, title, state, time, stop, again, analyze, parent, about), message), place);

  function runAgain() { start(run.request.definition ? "/api/batches" : "/api/runs", { ...run.request, label: run.label ?? "" }); }

  function header() {
    setText(title, runName(run));
    setText(state, run.state);
    state.className = stateClass(run.state);
    setText(time, duration(elapsed(run)));
    setText(about, `${run.setup}, ${run.program}, ${run.id}`);
    setText(message, run.message ?? "");
    message.className = run.state === "failed" ? "bad" : "dim";
    message.hidden = !run.message;
    stop.hidden = !isActive(run) || run.kind === "sample";
    again.hidden = isActive(run) || run.kind === "sample" || !run.request;
    analyze.href = analysisLink(run);
    analyze.hidden = !hasData(run);
  }

  function build() {
    log = logPanel(id);
    data = run.kind === "batch" ? samplesPanel(run) : dataPanel(id, () => { force = true; watchData(); });
    place.replaceChildren(data.el, log.el);
  }

  async function watchRun() {
    run = await api(runUrl(id));
    if (!log) { build(); if (shown) watchData(); }
    header();
    const active = isActive(run);
    await log.update();
    return active;
  }

  let stopData = () => {};
  function watchData() {
    stopData();
    const mine = ++pass;
    stopData = poll("data", async () => {
      const now = run, redraw = force;
      force = false;
      await data.update(now, redraw);
      return mine === pass && isActive(now);
    }, 1000);
  }

  return {
    id,
    show() {
      if (shown) return;
      shown = true;
      stops = [poll("run", watchRun, 700)];
      if (log) { log.toEnd(); watchData(); }
    },
    hide() { shown = false; stops.forEach(fn => fn()); stopData(); },
    destroy() { this.hide(); data?.destroy(); },
  };
}
