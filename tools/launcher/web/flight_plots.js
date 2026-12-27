// Analysis > Flight: plots of one or several flights

import { h, api, attempt, report, debounce, ago } from "./ui.js";
import { Chart, format, legend, quantity } from "./chart.js";
import { parseItem, parseSpec, formatSpec, parseDefinition, usesAny, specInput } from "./spec_input.js";

const CUSTOM = "Custom"; // view for loose plots, always there
const MAX_LINES = 8;     // number of distinct colours
const DASHES = [[], [7, 4], [2, 3], [9, 3, 2, 3]];
const PAIRED = ["sep", "sep_rate", "v_rel"];
const MAX_APPROACHES = 12;
const ACTIVE = ["queued", "building", "running"];
const OPEN_GROUPS = ["Flight", "Motion", "Derived", "Separation"];

const remembered = (key, fallback) => JSON.parse(localStorage.getItem(`analysis.${key}`)) ?? fallback;
const remember = (key, value) => localStorage.setItem(`analysis.${key}`, JSON.stringify(value));
const runOf = source => source.slice(0, source.lastIndexOf(":"));
const rocketOf = source => source.slice(source.lastIndexOf(":") + 1);

export function flightView(shared) {
  const state = {
    wanted: null,                  // run ids and sources to show, null is the newest flight
    selected: [], missing: [],     // the sources that are there, and what isn't
    channels: [], cards: [], active: null, view: null,
    zoom: new Map(),               // x axis -> range, so plots with the same x zoom together
    events: true, colors: new Map(), seen: "",
  };
  const drafts = remembered("drafts", {}), dotted = new Set(remembered("dots", []));
  const views = () => shared.plots.views ?? {};
  const derived = () => shared.plots.channels ?? {};
  const units = () => shared.plots.display_units ?? {};
  const isPaired = expr => usesAny(expr, PAIRED, derived());
  const names = () => shared.suggestions(state.channels);

  // ---- which flights ----

  const allRuns = () => shared.sources.runs;
  const findRun = id => allRuns().find(r => r.id === id.split("/")[0]);
  const flights = () => allRuns().filter(r => r.kind !== "batch");
  const sourcesOf = run => run.rockets.map(r => `${run.id}:${r}`);
  const runName = run => run.label || run.setup || run.id;

  function newest() {
    const run = flights().toSorted((a, b) => b.started - a.started)[0];
    const file = shared.sources.files.toSorted((a, b) => b.modified - a.modified)[0];
    if (file && !(run?.started > file.modified)) return [`files:${file.name}`];
    return run ? sourcesOf(run).slice(0, MAX_LINES) : [];
  }

  /** The sources of a run id, a sample id or a source. [] if there is no data. */
  function expand(id) {
    const [run, rocket] = id.includes(":") ? [runOf(id), rocketOf(id)] : [id, null];
    if (run === "files") return shared.sources.files.some(f => f.name === rocket) ? [id] : [];
    const found = findRun(run);
    if (!found || (found.kind === "batch") !== run.includes("/")) return [];
    return found.rockets.filter(r => !rocket || r === rocket).map(r => `${run}:${r}`);
  }

  function resolve() {
    const found = (state.wanted ?? []).map(id => [id, expand(id)]);
    state.missing = found.filter(([, s]) => !s.length).map(([id]) => id);
    state.selected = state.wanted ? [...new Set(found.flatMap(([, s]) => s))] : newest();
    state.selected.forEach(colorOf);
  }

  /** Colour of a flight, kept for as long as the page is open. */
  function colorOf(source) {
    if (!state.colors.has(source)) state.colors.set(source, state.colors.size % MAX_LINES);
    return state.colors.get(source);
  }

  function nameOf(source) {
    const run = runOf(source), rocket = rocketOf(source);
    if (new Set(state.selected.map(runOf)).size < 2) return rocket;
    if (run === "files") return `${rocket}.csv`;
    const info = findRun(run), sample = run.split("/")[1];
    const twin = flights().filter(r => runName(r) === runName(info ?? {})).length > 1;
    const text = sample ? `${runName(info ?? { id: run })} ${sample}` : `${runName(info ?? { id: run })}${twin ? ` ${run.slice(4, 15)}` : ""}`;
    return (info?.rockets.length ?? 1) > 1 ? `${text} ${rocket}` : text;
  }
  // a pair's source holds both of its flights
  const labelOf = source => state.colors.has(source) ? nameOf(source)
    : state.selected.filter(s => source.includes(s)).map(nameOf).join(" – ") || source;

  function choose(sources) {
    state.wanted = sources;
    shared.setAddress("flight", (sources ?? []).join(","));
    refresh();
  }
  const toggle = (source, on) => choose(on ? [...state.selected, source] : state.selected.filter(s => s !== source));

  const search = h("input", { type: "search", placeholder: "Search flights", ariaLabel: "Search flights" });
  const follow = h("input", { type: "checkbox", onchange: () => choose(follow.checked ? null : state.selected) });
  const flightList = h("div", { className: "list" });

  const box = (source, ...text) => h("label", { className: "pick", title: source },
    h("input", { type: "checkbox", checked: state.selected.includes(source), onchange: e => toggle(source, e.target.checked) }), ...text);
  const when = (run, extra = "") => h("small", {}, ACTIVE.includes(run.state) ? run.state : run.state === "failed" ? "failed" : ago(run.started), extra);

  function batchPicker(run) {
    const sample = h("input", { type: "number", min: 1, value: 1, ariaLabel: "Sample number" });
    const rocket = h("select", { ariaLabel: "Rocket", hidden: run.rockets.length < 2 }, run.rockets.map(r => h("option", {}, r)));
    const add = () => toggle(`${run.id}/${String(sample.valueAsNumber || 1).padStart(4, "0")}:${rocket.value}`, true);
    sample.onkeydown = e => { if (e.key === "Enter") add(); };
    return h("details", { open: state.selected.some(s => findRun(runOf(s)) === run) },
      h("summary", {}, runName(run), when(run)),
      state.selected.filter(s => findRun(runOf(s)) === run).map(s => box(s, `sample ${runOf(s).split("/")[1]}`, h("small", {}, rocketOf(s)))),
      h("div", { className: "row" }, "Sample", sample, rocket, h("button", { onclick: add }, "Add")));
  }

  function renderFlights() {
    const words = search.value.toLowerCase().split(/\s+/).filter(Boolean);
    const fits = (...text) => words.every(w => text.join(" ").toLowerCase().includes(w));
    follow.checked = state.wanted === null;
    const runs = allRuns().filter(r => fits(r.id, r.label, r.setup, ...r.rockets));
    const files = shared.sources.files.filter(f => fits(f.name, "data/"));
    const rows = [
      ...runs.map(r => r.kind === "batch" ? batchPicker(r)
        : r.rockets.length === 1 ? box(sourcesOf(r)[0], h("span", {}, runName(r)), when(r))
          : h("div", {}, h("div", { className: "pick" }, h("span", {}, runName(r)), when(r)), h("div", { className: "sub" }, sourcesOf(r).map(s => box(s, rocketOf(s)))))),
      ...files.map(f => box(`files:${f.name}`, h("span", {}, `data/${f.name}.csv`), h("small", {}, ago(f.modified)))),
    ];
    flightList.replaceChildren(...rows.length ? rows : [h("p", { className: "dim small" }, words.length ? "Nothing matches." : "No flights yet.")]);
  }
  search.oninput = renderFlights;

  // ---- views and unsaved edits ----

  const viewSelect = h("select", { onchange: () => openView(viewSelect.value) });
  const revert = h("button", { title: "Go back to the saved version of this view", onclick: () => { forget(state.view); openView(state.view); } });
  const saveButton = h("button", { onclick: saveView }, "Save as view…");
  const deleteButton = h("button", { onclick: deleteView }, "Delete view");
  const savedSpecs = view => views()[view] ?? [];
  const forget = view => { delete drafts[view]; remember("drafts", drafts); };

  function keepDraft() {
    const specs = state.cards.map(c => c.spec);
    if (JSON.stringify(specs) === JSON.stringify(savedSpecs(state.view))) delete drafts[state.view]; else drafts[state.view] = specs;
    remember("drafts", drafts);
    renderViews();
  }

  function openView(name) {
    state.view = name === CUSTOM || views()[name] ? name : Object.keys(views())[0] ?? CUSTOM;
    remember("view", state.view);
    state.cards.forEach(c => c.chart.destroy());
    state.cards = (drafts[state.view] ?? savedSpecs(state.view)).map(makeCard);
    state.active = state.cards[0] ?? null;
    charts.replaceChildren(...state.cards.map(c => c.el));
    renderViews();
    refresh();
  }

  function renderViews() {
    const edited = name => drafts[name] && name !== CUSTOM;
    viewSelect.replaceChildren(...[...Object.keys(views()), CUSTOM].map(name => h("option", { value: name }, name + (edited(name) ? " (edited)" : ""))));
    viewSelect.value = state.view;
    revert.hidden = !drafts[state.view];
    revert.textContent = state.view === CUSTOM ? "Clear" : "Revert";
    deleteButton.hidden = state.view === CUSTOM;
    saveButton.disabled = !state.cards.length;
  }

  async function saveView() {
    const name = prompt("Save these plots as a view called:", state.view === CUSTOM ? "" : state.view)?.trim();
    if (!name) return;
    if (name === CUSTOM) return report("plots", `"${CUSTOM}" is taken, pick another name.`);
    if (name !== state.view && views()[name] && !confirm(`Replace the view "${name}"?`)) return;
    if (!await shared.save("views", name, state.cards.map(c => c.spec))) return;
    forget(state.view);
    forget(name);
    openView(name);
  }

  async function deleteView() {
    if (!confirm(`Delete the view "${state.view}" from plots.json?`) || !await shared.save("views", state.view, null)) return;
    forget(state.view);
    openView(null);
  }

  // ---- plots ----

  const charts = h("div", { className: "charts" });

  function makeCard(spec) {
    const card = { spec, hidden: new Set(), ticket: 0, full: null };
    const text = specInput({ names, value: spec, label: "What this plot shows", onLeave: true, submit: value => setSpec(card, value) });
    card.input = text.input;
    card.title = h("h3");
    card.note = h("p", { className: "bad small", hidden: true });
    card.legend = h("span");
    card.at = h("div", { className: "at dim" });
    card.plot = h("div", { className: "plot" });
    card.dots = h("button", { title: "Draw dots instead of lines", onclick: () => switchDots(card) }, "Dots");
    card.wide = h("button", { title: "Use the full width", onclick: () => card.wide.setAttribute("aria-pressed", card.el.classList.toggle("wide")) }, "Wide");
    card.el = h("article", { className: "panel card" },
      h("div", { className: "row top" }, card.title, card.dots, card.wide,
        h("button", { title: "Save as an image", onclick: () => card.chart.save(card.title.textContent, `${state.selected.map(nameOf).join("_")}_${card.title.textContent}.png`) }, "PNG"),
        h("button", { title: "Remove this plot", onclick: () => removeCard(card) }, "Remove")),
      text.el, card.note, h("div", { className: "legend" }, card.legend, card.at), card.plot);
    card.el.addEventListener("pointerdown", () => setActive(card));
    card.el.addEventListener("focusin", () => setActive(card));
    card.chart = new Chart(card.plot, { onHover: hover, onZoom: range => zoomAll(card.xKey, range) });
    readSpec(card);
    return card;
  }

  /** Works out from the text what the page has to know before the server answers. */
  function readSpec(card) {
    const { title, ys, x } = card.parsed = parseSpec(card.spec);
    card.isTime = x.expr === "t";
    card.paired = [...ys, x].some(i => isPaired(i.expr));
    card.xKey = x.text;
    card.title.textContent = card.title.title = title || ys.map(y => y.label).join(", ") + (card.isTime ? "" : ` vs ${x.label}`) || "New plot";
    card.dots.setAttribute("aria-pressed", dotted.has(plainSpec(card)));
  }
  const plainSpec = card => formatSpec({ ...card.parsed, title: "" });

  function setSpec(card, spec) {
    if (spec === card.spec) return;
    card.spec = card.input.value = spec;
    card.hidden.clear();
    card.chart.yZoom.clear();
    readSpec(card);
    loadCard(card);
    loadApproaches();
    renderChannels();
    keepDraft();
  }

  function addCard(spec) {
    const card = makeCard(spec);
    state.cards.unshift(card);
    charts.prepend(card.el);
    loadCard(card);
    loadApproaches();
    setActive(card);
    keepDraft();
    renderEmpty();
    charts.parentElement.scrollTop = 0;
    return card;
  }

  function removeCard(card) {
    card.chart.destroy();
    card.el.remove();
    card.ticket++;
    state.cards = state.cards.filter(c => c !== card);
    if (state.active === card) setActive(null);
    keepDraft();
    loadApproaches();
    renderEmpty();
  }

  function setActive(card) {
    if (state.active === card && card?.el.classList.contains("active")) return;
    state.active = card;
    for (const c of state.cards) c.el.classList.toggle("active", c === card);
    renderChannels();
  }

  function switchDots(card) {
    const key = plainSpec(card);
    if (!dotted.delete(key)) dotted.add(key);
    remember("dots", [...dotted]);
    readSpec(card);
    if (card.shown) draw(card, card.shown);
  }

  /** Asks for the whole flight, and for finer data if the plot is zoomed in. */
  async function loadCard(card) {
    const ticket = ++card.ticket;
    if (!state.selected.length || !card.parsed.ys.length) return draw(card, { series: [], problems: state.selected.length ? ["Nothing to plot yet. Click a channel on the left, or type one here."] : [] });
    try {
      const plot = await askPlot(card, null);
      if (ticket !== card.ticket) return;
      card.full = plot;
      draw(card, plot);
      if (state.zoom.has(card.xKey)) await refine(card);
    } catch (e) {
      if (ticket === card.ticket) draw(card, { series: [], problems: [e.message] });
    }
  }
  const askPlot = (card, range) => api("/api/plot", { sources: state.selected, spec: card.spec, range, events: state.events });

  async function refine(card) {
    const range = state.zoom.get(card.xKey);
    if (!range || !card.full) return;
    const ticket = ++card.ticket, spare = 0.02 * (range[1] - range[0]); // so lines reach the edges
    try {
      const plot = await askPlot(card, [range[0] - spare, range[1] + spare]);
      if (ticket === card.ticket) draw(card, plot);
    } catch { /* the coarse data stays */ }
  }
  const refineSoon = debounce(() => state.cards.forEach(refine), 200);

  function zoomAll(xKey, range) {
    if (range) state.zoom.set(xKey, range); else state.zoom.delete(xKey);
    for (const card of state.cards.filter(c => c.xKey === xKey)) {
      card.chart.setZoom(range);
      if (!range && card.full) { card.ticket++; draw(card, card.full); }
    }
    if (range) refineSoon();
  }

  function draw(card, plot) {
    card.shown = plot;
    const { ys } = card.parsed, sources = [...new Set(plot.series.map(s => s.source))];
    const byFlight = ys.length === 1 && sources.length > 1; // colour tells the flights apart, otherwise the lines
    const mark = dotted.has(plainSpec(card)) ? "dots" : "line";
    const series = plot.series.filter(s => s.y_index < MAX_LINES).map(s => {
      const flight = sources.indexOf(s.source), key = `${s.y_index}/${s.source}`, name = ys[s.y_index]?.label ?? s.label;
      return {
        ...s, key, mark, size: 2, hidden: card.hidden.has(key),
        label: byFlight ? labelOf(s.source) : sources.length > 1 ? `${name} · ${labelOf(s.source)}` : name,
        color: `s${(byFlight ? state.colors.get(s.source) ?? flight % MAX_LINES : s.y_index) + 1}`,
        dash: DASHES[(byFlight ? Math.floor(flight / MAX_LINES) : flight) % DASHES.length],
      };
    });
    const problems = [...plot.problems ?? []];
    if (ys.length > MAX_LINES) problems.push(`Only the first ${MAX_LINES} lines are shown.`);
    card.note.textContent = problems.join("  ·  ");
    card.note.hidden = !problems.length;
    card.plot.hidden = !series.length;
    const sep = plot.series.find(s => ys[s.y_index]?.expr === "sep");
    card.chart.xZoom = state.zoom.get(card.xKey) ?? null;
    card.chart.setData({
      x: { label: card.isTime ? "time" : plot.x?.label ?? "", unit: plot.x?.unit ?? "", isTime: card.isTime, plain: plot.x?.plain },
      series, events: state.events ? plot.events ?? [] : [], displayUnits: units(),
      limit: sep ? { unit: sep.unit, y: keepOut(), label: "keep-out" } : null,
    });
    card.values = legend(card.legend, card.chart, s => { if (s.hidden) card.hidden.add(s.key); else card.hidden.delete(s.key); });
    card.at.textContent = "";
    if (hoverTime !== null) hover(hoverTime); // a live flight redraws under the mouse
  }

  let hoverFrame = 0, hoverTime = null;
  function hover(t) {
    hoverTime = t;
    cancelAnimationFrame(hoverFrame);
    hoverFrame = requestAnimationFrame(() => {
      for (const card of state.cards) {
        if (!card.values?.length) continue;
        const values = card.chart.drawOver(t), first = values.find(Boolean);
        values.forEach((v, i) => { card.values[i].textContent = v ? `${format(v.y, undefined, v.plain)} ${v.unit}` : ""; });
        card.at.textContent = !first ? "" : `${card.isTime ? "" : `${card.chart.data.x.label} ${format(first.x, undefined, first.xPlain)} ${first.xUnit}, `}t ${format(t, 0.01)} s`;
      }
    });
  }

  const empty = h("div", { className: "empty", hidden: true });
  function renderEmpty() {
    const show = (...content) => { empty.replaceChildren(...content); empty.hidden = false; };
    empty.hidden = true;
    charts.hidden = !state.selected.length;
    if (state.missing.length) {
      show(h("p", {}, `There is no data for ${state.missing.join(", ")}. It was deleted, or nothing has been written yet.`),
        h("button", { onclick: () => choose(null) }, "Show the newest flight"));
    } else if (!state.selected.length) {
      show(state.wanted || allRuns().length ? h("p", {}, "Tick a flight on the left to plot it.")
        : h("p", {}, "No flight data yet. Start a run under ", h("a", { href: "#sim" }, "Simulation"), " and it shows up here by itself."));
    } else if (!state.cards.length) show(h("p", {}, "No plots here. Type one above, or click a channel on the left."));
  }

  // ---- closest approaches ----

  const keepOut = () => remembered("keepOut", shared.plots.keep_out ?? 1000);
  const distance = m => quantity(m, "m", {}, true);
  const keepOutInput = h("input", { type: "number", min: 0, step: "any", id: "keep-out" });
  const approachList = h("div");
  const approaches = h("section", { className: "panel", hidden: true },
    h("div", { className: "row top" }, h("h3", {}, "Closest approaches"),
      h("label", { title: "Approaches closer than this are marked" }, "Keep-out distance ", keepOutInput, " m")), approachList);
  let approachTicket = 0;
  keepOutInput.onchange = () => {
    remember("keepOut", keepOutInput.valueAsNumber >= 0 ? keepOutInput.valueAsNumber : null);
    for (const c of state.cards) if (c.paired && c.shown) draw(c, c.shown);
    loadApproaches();
  };

  /** Zooms the time plots to a few keep-out distances around an approach. */
  function zoomTo({ t, sep, v_rel }) {
    const card = state.cards.find(c => c.isTime && c.full?.series.length);
    if (!card) return;
    const ends = card.full.series.map(s => [s.x[0], s.x.at(-1)]), start = Math.min(...ends.map(e => e[0])), end = Math.max(...ends.map(e => e[1]));
    const half = Math.min(Math.max(5 * Math.max(sep, keepOut()) / v_rel || 0, 0.001 * (end - start)), 0.05 * (end - start));
    for (const c of state.cards) c.chart.yZoom.clear();
    zoomAll(card.xKey, [Math.max(start, t - half), Math.min(end, t + half)]);
  }

  /** The table above the plots, shown while a plot compares two rockets. */
  async function loadApproaches() {
    const ticket = ++approachTicket;
    approaches.hidden = !state.selected.length || !state.cards.some(c => c.paired);
    if (approaches.hidden) return;
    if (document.activeElement !== keepOutInput) keepOutInput.value = keepOut();
    if (state.selected.length < 2) {
      const run = findRun(runOf(state.selected[0]));
      return approachList.replaceChildren(h("p", {}, "Tick two or more rockets of the same run on the left."),
        ...run?.rockets.length > 1 ? [h("button", { onclick: () => choose(run.rockets.map(r => `${runOf(state.selected[0])}:${r}`)) }, `Compare ${run.rockets.join(", ")}`)] : []);
    }
    try {
      const answer = await api("/api/separation", { sources: state.selected, keep_out: keepOut() });
      if (ticket === approachTicket) renderApproaches(answer);
    } catch (e) {
      if (ticket === approachTicket) approachList.replaceChildren(h("p", { className: "bad" }, e.message));
    }
  }

  function renderApproaches({ approaches: all, problems }) {
    const out = problems.length ? [h("p", { className: "bad" }, problems.join("  ·  "))] : [], best = all[0], limit = keepOut();
    // the nearest of every pair is always listed, so one close formation can't hide the others
    const shown = all.filter((a, i) => i < MAX_APPROACHES || all.findIndex(b => b.pair === a.pair) === i);
    if (best) {
      const inside = all.filter(a => a.sep < limit).length;
      out.push(h("p", {}, h("b", {}, `${best.pair}: ${distance(best.sep)}`), ` at t ${format(best.t, 0.01)} s. `,
        h("span", { className: inside ? "bad" : "" }, inside ? `Inside the keep-out distance: ${inside} of ${all.length} approaches.` : "Nothing came inside the keep-out distance.")));
      const head = [["Rockets"], ["Time", "Click a time to zoom in on it"], ["Distance", "Between the centers of mass"], ["Relative speed"],
        ["Altitude", "Of the first rocket"], ["Time inside", "How long they stayed inside the keep-out distance"], [""]];
      const cell = (text, className = "num") => h("td", { className }, text);
      const rows = shown.map(a => h("tr", {}, cell(a.pair, ""),
        cell(h("button", { className: "link", title: "Zoom in on this approach", onclick: () => zoomTo(a) }, `${format(a.t, 0.01)} s`)),
        cell(distance(a.sep), a.sep < limit ? "num bad" : "num"), cell(quantity(a.v_rel, "m/s")), cell(quantity(a.altitude, "m")),
        cell(a.sep < limit && a.inside ? quantity(a.inside, "s") : "–"), cell(a.note, "dim small")));
      out.push(h("div", { className: "scroll" }, h("table", {}, h("thead", {}, h("tr", {}, head.map(([text, title = ""], i) => h("th", { title, className: i ? "num" : "" }, text)))), h("tbody", {}, rows))));
    } else if (!problems.length) out.push(h("p", {}, "The rockets were never in the air together."));
    const more = all.length - shown.length;
    out.push(h("p", { className: "dim small" }, `${more > 0 ? `${more} more not listed. ` : ""}Between centers of mass, so keep the limit well above the rockets' length. The sim has no collisions.`));
    approachList.replaceChildren(...out);
  }

  // ---- channel list ----

  const channelSearch = h("input", { type: "search", placeholder: "Search channels", ariaLabel: "Search channels" });
  const channelList = h("div", { className: "list" });
  const groupOpen = new Map();
  channelSearch.oninput = () => renderChannels();

  async function loadChannels() {
    const source = state.selected[0];
    if (!source) { state.channels = []; return renderChannels(); }
    const channels = await attempt("channels", () => api("/api/channels", { source })) ?? [];
    if (source !== state.selected[0]) return;
    if (state.selected.length > 1) {
      for (const [name, text] of Object.entries(shared.plots.columns?.Separation ?? {})) {
        if (channels.some(c => c.name === name)) continue;
        const { expr, unit = "" } = parseItem(text);
        channels.push({ name, group: "Separation", unit, help: expr, derived: false, constant: null });
      }
    }
    state.channels = channels;
    renderChannels();
  }

  function renderChannels() {
    const words = channelSearch.value.toLowerCase().split(/\s+/).filter(Boolean), groups = new Map();
    const used = state.active?.parsed ?? { ys: [], x: {} };
    for (const c of state.channels) {
      if (!words.every(w => `${c.name} ${c.help} ${c.group}`.toLowerCase().includes(w))) continue;
      const flat = c.constant !== null && c.constant !== undefined;
      const y = h("button", { className: "y", title: c.help + (flat ? `\nconstant: ${format(c.constant)}` : ""), onclick: () => toggleY(c.name) },
        h("span", {}, c.name), h("small", {}, c.unit));
      const x = h("button", { title: `Use ${c.name} as the x axis`, onclick: () => setX(c.name) }, "x");
      y.setAttribute("aria-pressed", used.ys.some(i => i.expr === c.name));
      x.setAttribute("aria-pressed", used.x.expr === c.name);
      const drop = c.derived && h("button", { title: `Delete the channel ${c.name}`, onclick: () => deleteChannel(c.name) }, "✕");
      const row = h("div", { className: `channel${flat ? " flat" : ""}` }, y, x, drop || null);
      if (!groups.has(c.group)) groups.set(c.group, []);
      groups.get(c.group).push(row);
    }
    channelList.replaceChildren(...[...groups].map(([group, rows]) => {
      const el = h("details", { open: words.length > 0 || (groupOpen.get(group) ?? OPEN_GROUPS.includes(group)) }, h("summary", {}, group), rows);
      el.firstChild.onclick = () => groupOpen.set(group, !el.open);
      return el;
    }));
  }

  /** Changes the outlined plot, or starts a new one. The old title would no longer fit, so it goes. */
  function editActive(change) {
    const spec = parseSpec(state.active?.spec ?? "");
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
    if (confirm(`Delete the channel "${name}" from plots.json?`) && await shared.save("channels", name, null)) refresh();
  }

  // ---- toolbar ----

  const command = specInput({ names, submit: runCommand, label: "New plot or channel",
    placeholder: "Add a plot: mach vs altitude     or a channel: q_kpa = dyn_pressure/1000 [kPa]" });

  async function runCommand(text) {
    if (!text) return;
    const definition = parseDefinition(text);
    if (definition) {
      const [name, expr] = definition;
      if (derived()[name] && !confirm(`Replace the channel "${name}"?`)) return;
      if (!await shared.save("channels", name, expr)) return;
      loadChannels();
      addCard(name);
    } else addCard(text);
    command.input.value = "";
  }

  const eventBox = h("input", { type: "checkbox", checked: true, onchange: () => { state.events = eventBox.checked; state.cards.forEach(loadCard); } });

  function resetZoom() {
    state.zoom.clear();
    for (const c of state.cards) {
      c.chart.yZoom.clear();
      zoomAll(c.xKey, null);
    }
  }

  const help = h("dialog", { className: "help" });
  function showHelp() {
    const table = rows => h("table", {}, rows.map(([a, b]) => h("tr", {}, h("td", {}, h("code", {}, a)), h("td", {}, b))));
    help.replaceChildren(h("h3", {}, "Plots"), table([
      ["altitude", "a channel over time"], ["mach vs altitude", "any channel as the x axis"],
      ["thrust/(m*9.81) as T/W", "math, with a name"], ["Climb: ddt(altitude) [m/s]", "with a title and a unit"],
      ["sep", "distance between two rockets of the same run"], ["q_kpa = dyn_pressure/1000 [kPa]", "a new channel, only in the top box"],
    ]), h("h3", {}, "Mouse"), table([
      ["drag", "zooms, together with the plots that have the same x axis"], ["double click", "undoes the zoom"], ["click a line's name", "hides it"],
    ]), h("h3", {}, "Functions"), table(Object.entries(shared.plots.functions ?? {})),
    h("form", { method: "dialog" }, h("button", {}, "Close")));
    help.showModal();
    help.scrollTop = 0;
  }

  const el = h("div", { className: "flight", hidden: true },
    h("aside", {},
      h("h3", {}, "Flights"), h("label", { className: "pick" }, follow, "Always the newest"), search, flightList,
      h("h3", {}, "Channels"), h("p", { className: "dim small" }, "Click one to add it to the outlined plot, or x to use it as the x axis."), channelSearch, channelList),
    h("div", { className: "content" },
      h("div", { className: "row toolbar" },
        h("label", {}, "View ", viewSelect), revert, saveButton, deleteButton, command.el,
        h("label", {}, eventBox, "Event markers"), h("button", { onclick: resetZoom }, "Reset zoom"), h("button", { onclick: showHelp }, "Help")),
      empty, approaches, charts), help);

  /** Loads everything that depends on the chosen flights. */
  function refresh() {
    resolve();
    state.seen = signature();
    state.cards.forEach(readSpec);
    renderFlights();
    renderEmpty();
    state.cards.forEach(loadCard);
    loadApproaches();
    const active = state.active;
    state.active = null;
    setActive(active);
    return loadChannels();
  }

  /** Changes when there is something new to load for the chosen flights. */
  function signature() {
    return JSON.stringify(state.selected.map(s => [s, findRun(runOf(s))?.state, shared.sources.files.find(f => `files:${f.name}` === s)?.modified]));
  }

  return {
    el,
    /** ids is a comma separated list of run ids and sources, "" for the newest flight, null to keep what is open. */
    show(ids) {
      if (ids !== null) state.wanted = ids ? ids.split(",") : null;
      else shared.setAddress("flight", (state.wanted ?? []).join(","));
      if (state.view === null) openView(remembered("view", null)); else refresh();
    },
    update() {
      const live = state.selected.some(s => findRun(runOf(s))?.kind === "run" && ACTIVE.includes(findRun(runOf(s)).state));
      resolve();
      if (state.seen !== signature()) return refresh();
      renderFlightsIfNew();
      renderEmpty();
      if (live) { state.cards.forEach(loadCard); loadApproaches(); }
    },
    redraw: () => state.cards.forEach(c => c.chart.draw()),
  };

  function renderFlightsIfNew() {
    const now = JSON.stringify(shared.sources);
    if (now === state.sourcesSeen || flightList.contains(document.activeElement)) return;
    state.sourcesSeen = now;
    renderFlights();
  }
}
