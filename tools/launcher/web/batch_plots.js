// Analysis > Batch: statistics over the samples of a Monte Carlo, a sweep or a sensitivity study

import { h, api, report, number } from "./ui.js";
import { Chart, barTable, displayUnit, format, legend, quantity, rowAt, saveButtons } from "./chart.js";
import { parseSpec, specInput } from "./spec_input.js";

const ACTIVE = ["queued", "building", "running"];
const STATS = [["mean", "Mean", "Average"], ["std", "Std", "Standard deviation"], ["min", "Min", "Lowest"], ["p05", "p5", "5% of the samples are below this"],
  ["p50", "Median", "Half of the samples are below this"], ["p95", "p95", "95% of the samples are below this"], ["max", "Max", "Highest"]];
const SEED = "imu.seed"; // only a label, so it stays out of the statistics
const TABLE_ROWS = 200; // more only on request, so the page stays quick
const RESULT = /^([^=]+?)\s*=(?!=)\s*(.+)$/; // "name = expression", the name may have spaces
const CLASS_NAMES = ["low", "middle", "high"];

export function batchView(shared) {
  const state = {
    batch: null, rocket: null, wanted: null, metric: null, run: null, table: null, channels: [],
    sort: { name: null, down: false }, allRows: false, seen: "", ticket: 0,
  };
  const units = () => shared.plots.display_units ?? {};
  const batches = () => shared.sources.runs.filter(r => r.kind === "batch");
  const info = () => batches().find(b => b.id === state.batch);
  const ask = (what, body) => api(`/api/batch/${what}`, { batch: state.batch, rocket: state.rocket, ...body });

  // ---- columns of the table ----

  const column = name => {
    const i = state.table.columns.findIndex(c => c.name === name);
    return i < 0 ? null : { ...state.table.columns[i], values: state.table.rows.map(r => r.values[i] ?? NaN) };
  };
  /** Unit and factor for a whole column, so its numbers can be compared. */
  const scaleOf = c => {
    const s = state.table.stats[c.name] ?? {};
    return displayUnit(c.unit, Math.max(Math.abs(s.min ?? 0), Math.abs(s.max ?? 0)), units(), c.plain);
  };
  const withUnit = (label, unit) => unit ? `${label} (${unit})` : label;
  const say = (v, c) => { const { k, unit } = scaleOf(c); return Number.isFinite(v) ? `${number(v * k)} ${unit}`.trim() : "–"; };
  const shortLabel = label => {
    const text = [", ", ": "].reduce((l, end) => l.startsWith(state.rocket + end) ? l.slice(state.rocket.length + end.length) : l, label);
    return text[0].toUpperCase() + text.slice(1);
  };
  const varied = c => { const s = state.table.stats[c.name]; return s && s.max > s.min; };
  const parameters = () => state.table.columns.filter(c => c.kind === "parameter" && c.name !== SEED);
  const metrics = () => state.table.columns.filter(c => c.kind === "metric");
  const sampleId = row => row.id.includes("/") ? row.id : `${state.batch}/${row.id}`;
  const openSample = row => state.table.flights && shared.open("flight", `${sampleId(row)}:${state.rocket}`);

  /** Fills a select with the columns. Keeps the choice if it is still there. */
  function columnOptions(select, first = []) {
    const old = select.value, group = (label, columns) => h("optgroup", { label }, columns.map(c => h("option", { value: c.name }, c.label)));
    select.replaceChildren(...first.map(([value, text]) => h("option", { value }, text)), group("Results", metrics()), group("Varied parameters", parameters()));
    if ([...select.options].some(o => o.value === old)) select.value = old;
  }

  // ---- panels ----

  /** A headed panel with its own error text. draw() runs again whenever its input changes, and only the newest answer counts. */
  function panel(title, { controls = [], body, wide = false, draw }) {
    const heading = h("h3", {}, title), note = h("p", { className: "bad small", hidden: true }), about = h("p", { className: "small" });
    const p = { heading, about, ticket: 0, el: h("section", { className: `panel card${wide ? " wide" : ""}` }, h("div", { className: "row top" }, heading, controls), about, note, body) };
    p.draw = async () => {
      const ticket = ++p.ticket;
      let problem = "";
      try { problem = await draw(() => ticket === p.ticket) ?? ""; } catch (e) { problem = e.message; }
      if (ticket !== p.ticket) return;
      note.textContent = problem;
      note.hidden = !problem;
      body.hidden = !!problem && !body.dataset.keep;
    };
    return p;
  }

  /** A chart with a legend and a line of text for what is under the mouse. */
  function plotBox(hooks = {}) {
    const keys = h("span"), at = h("div", { className: "at dim" }), box = h("div", { className: "plot" });
    const chart = new Chart(box, { onZoom: range => chart.setZoom(range), ...hooks, onHover: (t, hit) => { chart.drawOver(chart.data.x.isTime ? t : null, hit); at.textContent = hooks.describe?.(t, hit) ?? ""; } });
    const set = (data, toggled) => {
      chart.setData({ displayUnits: units(), ...data });
      if (chart.data.series.filter(s => s.alpha === undefined).length > 1) legend(keys, chart, toggled); else keys.replaceChildren();
      at.textContent = "";
    };
    const save = h("span", { className: "row" }, saveButtons(chart, () => ({ title: chart.data.title, start: info()?.label || state.batch })));
    const reset = () => { chart.yZoom.clear(); chart.xZoom = null; };
    return { el: h("div", {}, h("div", { className: "legend" }, keys, at), box), chart, set, save, reset };
  }

  // summary
  const summaryTable = h("div", { className: "scroll" });
  const newMetric = specInput({ names: () => shared.suggestions(state.channels), label: "New result", placeholder: "Add result: Max q = peak(dyn_pressure)",
    submit: async text => {
      if (!text) return;
      const definition = text.match(RESULT)?.slice(1);
      if (!definition) return report("plots", 'Write it as name = expression');
      const [name, expr] = definition;
      if (shared.plots.metrics?.[name] && !confirm(`Replace the result "${name}"?`)) return;
      if (!await shared.save("metrics", name, expr)) return;
      newMetric.input.value = "";
      state.metric = name;
      await load();
    } });
  const summary = panel("Summary", { body: h("div", {}, summaryTable, newMetric.el), draw: renderSummary });

  summary.el.classList.add("tall-card");

  function renderSummary() {
    const row = c => {
      const s = state.table.stats[c.name] ?? {}, { k, unit } = scaleOf(c);
      const pick = h("button", { className: "link", title: c.help ?? "", onclick: () => pickMetric(c.name) }, c.label);
      pick.setAttribute("aria-pressed", c.name === state.metric);
      const drop = state.table.flights && Object.hasOwn(shared.plots.metrics ?? {}, c.name) && h("button", { className: "quiet drop", title: "Remove", ariaLabel: `Remove ${c.label}`, onclick: () => dropMetric(c.name) }, "✕");
      return h("tr", { className: c.name === state.metric ? "on" : "" }, h("td", {}, pick), h("td", { className: "dim" }, s.share === undefined ? unit : "%"),
        c.missing?.length && !s.n ? h("td", { colSpan: STATS.length, className: "dim" }, `${c.missing.length > 3 ? `${c.missing.length} columns` : c.missing.join(", ")} not exported`)
          : s.share === undefined ? STATS.map(([key]) => h("td", { className: "num" }, number((s[key] ?? NaN) * k, 4)))
          : [h("td", { className: "num" }, number(s.share, 3)), h("td", { colSpan: STATS.length - 1, className: "dim", title: "95% confidence" }, `${s.hits} of ${s.n}, likely ${number(s.share_low, 2)} to ${number(s.share_high, 2)}%`)], h("td", { className: "num dim" }, s.n ?? 0), h("td", {}, drop || null));
    };
    const heading = text => h("tr", {}, h("th", { colSpan: STATS.length + 4 }, text));
    summaryTable.replaceChildren(h("table", {}, h("thead", {}, h("tr", {}, h("th", {}, "Result"), h("th", {}, "Unit"),
      STATS.map(([, text, title]) => h("th", { className: "num", title }, text)), h("th", { className: "num", title: "Samples with a value" }, "n"), h("th"))),
    h("tbody", {}, metrics().map(row), ...parameters().length ? [heading("Varied parameters"), ...parameters().map(row)] : [])));
  }

  async function dropMetric(name) {
    if (confirm(`Remove the result "${name}"?`) && await shared.save("metrics", name, null)) await load();
  }

  // histogram
  const bins = h("input", { type: "number", min: 1, max: 200, placeholder: "auto", ariaLabel: "Bins", onchange: () => histogram.draw() });
  const markers = h("select", { ariaLabel: "Markers", onchange: () => histogram.draw() }, h("option", { value: "percentiles" }, "Percentiles"), h("option", { value: "mean" }, "Mean and std"));
  const histPlot = plotBox({ describe: (t, hit) => {
    if (!hit) return "";
    const { x, y } = hit.series, i = hit.index, c = column(state.metric), all = y.reduce((a, b) => a + b, 0);
    return `${y[i]} of ${all} samples from ${say(x[i], c)} to ${say(x[i + 1], c)}`;
  } });
  const histogram = panel("Histogram", { controls: [h("label", {}, "Mark ", markers), h("label", {}, "Bins ", bins), histPlot.save], body: histPlot.el,
    draw: async current => {
      const c = column(state.metric), { edges, counts, stats: s, unit } = await ask("histogram", { column: c.name, bins: bins.valueAsNumber || null });
      if (!current()) return;
      if (!counts.length) return "No values";
      const upright = markers.value === "mean" ? [[s.mean - s.std, "−1 std"], [s.mean, "mean"], [s.mean + s.std, "+1 std"]] : [[s.p05, "p5"], [s.p50, "median"], [s.p95, "p95"]];
      histogram.heading.textContent = `Histogram of ${c.label}`;
      histPlot.set({ title: histogram.heading.textContent, x: { label: c.label, unit }, yLabel: "samples", lines: upright.map(([x, label]) => ({ x, label })),
        series: [{ label: c.label, unit: "", color: "s1", mark: "bars", x: edges, y: counts }] });
    } });

  // every sample over time
  const showLines = h("input", { type: "checkbox", checked: true, onchange: () => overTime.draw() });
  const linesText = h("span");
  const showBand = h("input", { type: "checkbox", checked: true, onchange: () => overTime.draw() });
  const timePlot = plotBox({
    onPick: s => { if (s.source) shared.open("flight", s.source); },
    describe: (t, hit) => {
      const { bands, x } = timePlot.chart.data, parts = [];
      if (hit?.series.source) {
        const s = hit.series, sample = s.source.slice(0, s.source.lastIndexOf(":")).split("/").at(-1);
        parts.push(`sample ${sample}: ${s.name} ${quantity(s.y[hit.index], s.unit, units(), s.plain)}`);
      }
      if (x.isTime) for (const b of t === null ? [] : bands) {
        const i = rowAt(b.x, t);
        if (i >= 0) parts.push(`${bands.length > 1 ? `${b.name} ` : ""}median ${quantity(b.middle[i], b.unit, units(), b.plain)}, 5 to 95% ${quantity(b.low[i], b.unit, units(), b.plain)} to ${quantity(b.high[i], b.unit, units(), b.plain)}`);
      } else if (hit) parts.push(`${x.label} ${quantity(hit.series.x[hit.index], x.unit, units())}`);
      if (hit || t !== null) parts.push(`t ${format(hit && !x.isTime ? hit.series.t[hit.index] : t, 0.01)} s`);
      return parts.join(", ");
    } });
  let timeSpec = "altitude";
  const timeInput = specInput({ names: () => shared.suggestions(state.channels), value: timeSpec, label: "What to plot for every sample", onLeave: true,
    submit: text => { if (text === timeSpec || !text) return; timeSpec = text; timePlot.reset(); overTime.draw(); } });
  const timeBody = h("div", {}, timeInput.el, timePlot.el);
  timeBody.dataset.keep = true;
  const overTime = panel("All samples", { controls: [h("label", {}, showLines, linesText), h("label", {}, showBand, "Median, 5 to 95%"), timePlot.save],
    body: timeBody, draw: async current => {
      const plot = await ask("plot", { spec: timeSpec });
      if (!current()) return;
      const { ys, title } = parseSpec(timeSpec), color = i => `s${i % 8 + 1}`, nameOf = i => ys[i]?.label ?? "";
      const bands = showBand.checked ? plot.bands ?? [] : [];
      const lines = showLines.checked || !plot.bands?.length ? plot.series : [];
      overTime.heading.textContent = `All samples: ${title || ys.map(y => y.label).join(", ")}`;
      const drawn = new Set(plot.series.map(s => s.source)).size, all = state.table.rows.length;
      linesText.textContent = drawn < all ? `Lines (${drawn} of ${all})` : "Lines";
      timePlot.set({ title: overTime.heading.textContent, height: 300, x: { label: plot.x.is_time ? "time" : plot.x.label, unit: plot.x.unit, isTime: plot.x.is_time },
        series: [
          ...lines.map(s => ({ ...s, name: nameOf(s.y_index), group: ys.length > 1 ? nameOf(s.y_index) : "samples", label: s.source, color: ys.length > 1 ? color(s.y_index) : "text-2", alpha: 0.25, width: 1 })),
          ...bands.map((b, i) => ({ label: bands.length > 1 ? `${b.label}, median` : "median", unit: b.unit, plain: b.plain, x: b.x, y: b.p50, color: color(i), width: 2.25 }))],
        bands: bands.map((b, i) => ({ unit: b.unit, x: b.x, low: b.p05, high: b.p95, middle: b.p50, name: b.label, label: bands.length > 1 ? `${b.label}, 5 to 95%` : "5 to 95%", plain: b.plain, color: color(i) })) });
      return (plot.problems ?? []).join("  ·  ");
    } });

  // scatter
  const scatterX = h("select", { onchange: () => { scatterPlot.reset(); scatter.draw(); } });
  const scatterY = h("select", { onchange: () => { scatterPlot.reset(); scatter.draw(); } });
  const scatterColor = h("select", { onchange: () => scatter.draw() });
  const fitLine = h("input", { type: "checkbox", checked: true, onchange: () => scatter.draw() });
  const fitText = h("p", { className: "dim small" });
  const scatterPlot = plotBox({
    onPick: (s, i) => { if (s.rows) openSample(s.rows[i]); },
    describe: (t, hit) => {
      if (!hit?.series.rows) return "";
      const s = hit.series, x = column(scatterX.value), y = column(scatterY.value || state.metric);
      return `sample ${s.rows[hit.index].sample}: ${x.label} ${say(s.x[hit.index], x)}, ${y.label} ${say(s.y[hit.index], y)}`;
    } });
  const scatter = panel("Scatter", { controls: [scatterPlot.save],
    body: h("div", {}, h("div", { className: "row" }, h("label", {}, "X ", scatterX), h("label", {}, "Y ", scatterY), h("label", {}, "Colour by ", scatterColor), h("label", {}, fitLine, "Fit")), scatterPlot.el, fitText),
    draw: () => {
      const x = column(scatterX.value), y = column(scatterY.value || state.metric);
      const classes = classify(scatterColor.value), rows = state.table.rows;
      const series = classes.map(({ label, has }, k) => {
        const picked = rows.map((row, i) => i).filter(i => has(i) && Number.isFinite(x.values[i]) && Number.isFinite(y.values[i]));
        return { label, unit: y.unit, color: `s${k + 1}`, mark: "dots", rows: picked.map(i => rows[i]), x: picked.map(i => x.values[i]), y: picked.map(i => y.values[i]) };
      }).filter(s => s.x.length);
      fitText.textContent = "";
      if (!series.length) { scatterPlot.set({ title: "", x: { label: x.label, unit: x.unit }, series: [] }); return "No values"; }
      const fit = leastSquares(series.flatMap(s => s.x), series.flatMap(s => s.y));
      if (fit && fitLine.checked) {
        const ends = [state.table.stats[x.name].min, state.table.stats[x.name].max];
        series.push({ label: "least squares", unit: y.unit, color: "text-2", dash: [6, 4], width: 1.5, x: ends, y: ends.map(v => fit.a + fit.b * v) });
        const sx = scaleOf(x), sy = scaleOf(y);
        fitText.textContent = `r = ${fit.r.toFixed(2)}, slope ${number(fit.b * sy.k / sx.k)} ${sy.unit || "1"} per ${sx.unit || "1"}`;
      }
      scatterPlot.set({ title: `${y.label} over ${x.label}`, x: { label: x.label, unit: x.unit }, yLabel: y.label, height: 300, series });
    } });

  /** Splits the samples into a few classes by a column: its values if there are few, else low, middle and high thirds. */
  function classify(name) {
    if (!name) return [{ label: "samples", has: () => true }];
    const c = column(name), all = c.values, sorted = all.filter(Number.isFinite).sort((a, b) => a - b), different = [...new Set(sorted)];
    const rest = { label: `${c.label}: no value`, has: i => !Number.isFinite(all[i]) };
    if (different.length <= 4) return [...different.map(v => ({ label: `${c.label}: ${say(v, c)}`, has: i => all[i] === v })), rest];
    const cuts = [sorted[Math.floor(sorted.length / 3)], sorted[Math.floor(2 * sorted.length / 3)]];
    const level = v => (v >= cuts[0]) + (v >= cuts[1]);
    const range = [`below ${say(cuts[0], c)}`, `${say(cuts[0], c)} to ${say(cuts[1], c)}`, `above ${say(cuts[1], c)}`];
    return [...CLASS_NAMES.map((n, k) => ({ label: `${n}, ${range[k]}`, has: i => Number.isFinite(all[i]) && level(all[i]) === k })), rest];
  }

  // sensitivity
  const barKind = h("select", { ariaLabel: "What to show", onchange: () => sensitivity.draw() }, h("option", { value: "tornado" }, "Low and high"), h("option", { value: "correlation" }, "Correlation"));
  const barBox = h("div", { className: "scroll" });
  const sensitivity = panel("Sensitivity", { controls: [barKind], wide: true, body: barBox, draw: async current => {
    const c = column(state.metric), found = await ask("sensitivity", { column: c.name });
    if (!current()) return;
    const isStudy = found.some(f => f.low !== null || f.high !== null);
    barKind.hidden = !isStudy;
    sensitivity.heading.textContent = `What changes ${c.label}`;
    if (!found.length) return "Nothing varies";
    const isTornado = isStudy && barKind.value === "tornado";
    if (isTornado) {
      const nominal = c.values[0], ends = found.flatMap(f => [f.low, f.high]).filter(Number.isFinite), middle = Number.isFinite(nominal) ? nominal : (Math.min(...ends) + Math.max(...ends)) / 2;
      const swing = f => Math.abs((f.high ?? middle) - (f.low ?? middle)), reach = Math.max(...ends.map(v => Math.abs(v - middle))) || 1;
      barBox.replaceChildren(barTable(["Parameter", `nominal ${say(middle, c)}`, ["− spread", "low"], ["+ spread", "high"], "Change"], found.toSorted((a, b) => swing(b) - swing(a)).map(f => ({
        label: column(f.path)?.label ?? f.label, low: f.low, high: f.high, texts: [say(f.low, c), say(f.high, c), say((f.high ?? NaN) - (f.low ?? NaN), c)] })), middle, [middle - reach, middle + reach]));
    } else {
      barBox.replaceChildren(barTable(["Parameter", "", "Spearman", "Slope"], found.map(f => {
        const p = column(f.path) ?? f, sp = state.table.stats[f.path] ? scaleOf(p) : { k: 1, unit: f.unit }, sc = scaleOf(c);
        const slope = f.slope === null ? "–" : `${number(f.slope * sc.k / sp.k)} ${sc.unit || "1"} per ${sp.unit || "1"}`;
        return { label: p.label, low: f.correlation, texts: [f.correlation?.toFixed(2) ?? "–", slope] };
      }), 0, [-1, 1]));
    }
  } });

  // landing dispersion
  const about = h("select", { onchange: () => { landingPlot.reset(); landing.draw(); } }, h("option", { value: "target" }, "the target"), h("option", { value: "mean" }, "the mean"));
  const landingPlot = plotBox({
    onPick: (s, i) => openSample(s.rows[i]),
    describe: (t, hit) => hit ? `sample ${hit.series.rows[hit.index].sample}: ${quantity(hit.series.x[hit.index], "m", {})} cross-range, ${quantity(hit.series.y[hit.index], "m", {})} downrange` : "" });
  const airborne = h("p", { className: "warn small" });
  const landing = panel("Landing dispersion", { controls: [h("label", {}, "Around ", about), landingPlot.save], body: h("div", {}, airborne, landingPlot.el), draw: async current => {
    const d = await ask("dispersion", { about: about.value });
    if (!current()) return;
    if (!d.points.length) return "No positions";
    const rows = new Map(state.table.rows.flatMap(r => [[r.sample, r], [r.id, r]]));
    landing.about.textContent = `CEP ${quantity(d.cep, "m", {})}`;
    airborne.textContent = d.airborne ? `${d.airborne} still in the air` : "";
    landingPlot.set({ title: "Landing dispersion", equal: true, height: 420, x: { label: "cross-range", unit: "m" }, yLabel: "downrange",
      series: [{ label: "samples", unit: "m", color: "s1", mark: "dots", x: d.points.map(p => p.x), y: d.points.map(p => p.y), rows: d.points.map(p => rows.get(p.sample) ?? { sample: p.sample, id: String(p.sample).padStart(4, "0") }) }],
      shapes: [...d.ellipses.map(e => ({ ...e, label: `${e.sigma}σ` })), { x: d.mean[0], y: d.mean[1], label: "mean" }, ...about.value === "target" ? [{ x: 0, y: 0, label: "target", color: "bad" }] : []] });
  } });

  // sweep
  const sweepBody = h("div", { className: "scroll" }), sweepPlot = plotBox({
    onPick: (s, i) => openSample(s.rows[i]),
    describe: (t, hit) => { const p = parameters()[0], c = column(state.metric); return hit?.series.rows ? `sample ${hit.series.rows[hit.index].sample}: ${p.label} ${say(hit.series.x[hit.index], p)}, ${c.label} ${say(hit.series.y[hit.index], c)}` : ""; } });
  const sweep = panel("Sweep", { controls: [sweepPlot.save], wide: true, body: h("div", {}, sweepPlot.el, sweepBody), draw: () => {
    const c = column(state.metric), axes = sweepAxes();
    sweep.el.hidden = !axes;
    if (!axes) return;
    sweepPlot.el.hidden = sweepPlot.save.hidden = axes.length !== 1;
    sweepBody.hidden = axes.length !== 2;
    sweep.heading.textContent = `Sweep: ${c.label} over ${axes.map(a => a.label).join(" and ")}`;
    if (axes.length === 1) {
      const [x] = axes, order = state.table.rows.map((r, i) => i).filter(i => Number.isFinite(x.values[i])).sort((a, b) => x.values[a] - x.values[b]);
      const points = { label: c.label, unit: c.unit, color: "s1", x: order.map(i => x.values[i]), y: order.map(i => c.values[i]), rows: order.map(i => state.table.rows[i]) };
      return void sweepPlot.set({ title: sweep.heading.textContent, x: { label: x.label, unit: x.unit }, yLabel: c.label, series: [{ ...points, alpha: 1 }, { ...points, mark: "dots" }] });
    }
    sweepBody.replaceChildren(heatMap(c, axes));
  } });

  /** The parameters of a sweep with one or two of them, else null. */
  function sweepAxes() {
    const axes = parameters().map(p => column(p.name)), rows = state.table.rows.length;
    if (state.run?.request) return state.run.request.definition.kind === "sweep" && axes.length < 3 ? axes : null;
    if (axes.length === 1) return rows > 1 && axes[0].values.every((v, i, all) => !i || v > all[i - 1]) ? axes : null;
    if (axes.length !== 2) return null;
    const sizes = axes.map(a => new Set(a.values).size);
    return sizes[0] * sizes[1] === rows && Math.max(...sizes) < rows ? axes : null;
  }

  function heatMap(c, [down, across]) {
    const sorted = a => [...new Set(a.values)].filter(Number.isFinite).sort((p, q) => p - q), { k, unit } = scaleOf(c), s = state.table.stats[c.name] ?? {};
    const cell = (v, w) => {
      const i = state.table.rows.findIndex((r, n) => down.values[n] === v && across.values[n] === w), value = c.values[i];
      const td = h("td", { className: "num" }, i < 0 ? "–" : h("button", { className: "quiet", title: `sample ${state.table.rows[i].sample}: ${down.label} ${say(v, down)}, ${across.label} ${say(w, across)}, ${c.label} ${say(value, c)}`,
        onclick: () => openSample(state.table.rows[i]) }, number(value * k)));
      if (Number.isFinite(value) && s.max > s.min) td.style.background = `color-mix(in srgb, var(--s1) ${Math.round(5 + 50 * (value - s.min) / (s.max - s.min))}%, var(--surface))`;
      return td;
    };
    const xs = sorted(across), x = scaleOf(across), y = scaleOf(down);
    sweep.heading.textContent = withUnit(c.label, unit);
    return h("table", { className: "heat" },
      h("thead", {}, h("tr", {}, h("th", { rowSpan: 2 }, withUnit(down.label, y.unit)), h("th", { colSpan: xs.length, className: "over-columns" }, withUnit(across.label, x.unit))),
        h("tr", {}, xs.map(w => h("th", { className: "num" }, number(w * x.k))))),
      h("tbody", {}, sorted(down).map(v => h("tr", {}, h("th", { className: "num" }, number(v * y.k)), xs.map(w => cell(v, w))))));
  }

  // every sample as a table
  const samplesTable = h("div", { className: "scroll tall" }), moreRows = h("button", { onclick: () => { state.allRows = true; samples.draw(); } }), csv = h("a", { download: "" }, "CSV");
  const samples = panel("Samples", { controls: [csv], wide: true, body: h("div", {}, samplesTable, moreRows), draw: () => {
    const { columns, rows } = state.table, { name, down } = state.sort;
    const scales = columns.map(scaleOf), at = columns.findIndex(c => c.name === name);
    const key = name === "state" ? r => r.state : at < 0 ? r => r.sample : r => r.values[at] ?? NaN;
    // samples without a value stay at the end either way
    const sorted = !name ? rows : rows.toSorted((a, b) => {
      const p = key(a), q = key(b);
      return Number.isNaN(p) || Number.isNaN(q) ? Number.isNaN(p) - Number.isNaN(q) : (p < q ? -1 : p > q ? 1 : 0) * (down ? -1 : 1);
    });
    const head = (id, text, title, number = true) => {
      const th = h("th", { className: number ? "num" : "", title: title ?? "" }, h("button", { className: "quiet", onclick: () => { state.sort = { name: id, down: name === id && !down }; samples.draw(); } }, text + (name === id ? (down ? " ▼" : " ▲") : "")));
      if (name === id) th.ariaSort = down ? "descending" : "ascending";
      return th;
    };
    const shown = state.allRows ? sorted : sorted.slice(0, TABLE_ROWS);
    samplesTable.replaceChildren(h("table", {},
      h("thead", {}, h("tr", {}, head("sample", "Sample", "", false), head("state", "State", "", false), columns.map((c, i) => head(c.name, withUnit(c.label, scales[i].unit), c.help)))),
      h("tbody", {}, shown.map(r => h("tr", {}, h("td", {}, state.table.flights ? h("button", { className: "link", onclick: () => openSample(r) }, r.sample) : r.sample),
        h("td", { className: r.state === "failed" ? "bad" : "dim", title: r.message ?? "" }, r.state),
        columns.map((c, i) => h("td", { className: "num" }, c.name === SEED ? r.values[i] : number((r.values[i] ?? NaN) * scales[i].k))))))));
    moreRows.hidden = shown.length === rows.length;
    moreRows.textContent = `Show all ${rows.length}`;
    csv.href = `/api/batch/table.csv?${new URLSearchParams({ batch: state.batch, rocket: state.rocket })}`;
  } });

  const PANELS = [summary, histogram, overTime, sweep, scatter, landing, sensitivity, samples];
  const plots = [histPlot, timePlot, scatterPlot, landingPlot, sweepPlot];
  const BY_METRIC = [summary, histogram, sweep, scatter, sensitivity]; // what the chosen result changes

  // ---- top row ----

  const batchSelect = h("select", { onchange: () => choose(batchSelect.value) });
  const rocketSelect = h("select", { onchange: () => { state.rocket = rocketSelect.value; load(); } });
  const metricSelect = h("select", { onchange: () => pickMetric(metricSelect.value) });
  const status = h("span", { className: "dim" });
  const empty = h("div", { className: "empty", hidden: true }), panels = h("div", { className: "charts" }, PANELS.map(p => p.el));
  const el = h("div", { className: "content batch", hidden: true },
    h("div", { className: "row toolbar" }, h("label", {}, "Batch ", batchSelect), h("label", {}, "Rocket ", rocketSelect), h("label", {}, "Result ", metricSelect),
      status),
    empty, panels);

  function pickMetric(name) {
    state.metric = metricSelect.value = scatterY.value = name;
    histPlot.reset();
    scatterPlot.reset();
    sweepPlot.reset();
    BY_METRIC.forEach(p => p.draw());
  }

  function choose(id) {
    state.wanted = null;
    state.batch = id;
    shared.setAddress("batch", id);
    plots.forEach(p => p.reset());
    state.allRows = false;
    state.table = null;
    return load();
  }

  function showEmpty(...content) {
    empty.replaceChildren(...content);
    empty.hidden = !content.length;
    panels.hidden = content.length > 0;
  }

  function renderTop() {
    const list = batches(), run = info();
    const text = b => `${b.label || b.setup} · ${b.id.slice(0, 15)}`;
    batchSelect.replaceChildren(...list.map(b => h("option", { value: b.id }, text(b))));
    batchSelect.value = state.batch ?? "";
    rocketSelect.replaceChildren(...(run?.rockets ?? []).map(r => h("option", {}, r)));
    if (run && !run.rockets.includes(state.rocket)) state.rocket = run.rockets[0];
    rocketSelect.value = state.rocket ?? "";
    for (const s of [batchSelect, rocketSelect, metricSelect]) s.parentElement.hidden = !run;
  }

  function renderStatus() {
    const run = state.run, failed = state.table.rows.filter(r => r.state === "failed").length;
    const { done, total } = run?.progress ?? { done: state.table.rows.length, total: state.table.rows.length };
    status.textContent = `${ACTIVE.includes(run?.state) ? `Running, ${done} of ${total} samples done` : `${run?.state === "stopped" ? "Stopped, " : ""}${done} of ${total} samples`}${failed ? `, ${failed} failed` : ""}`;
  }

  /** Reads the batch again and draws every panel. */
  async function load() {
    const ticket = ++state.ticket, id = state.batch;
    if (!id) return;
    if (!state.table) showEmpty(h("p", { className: "dim" }, "Loading"));
    try {
      const [table, run] = await Promise.all([ask("table", {}), api(`/api/runs/${id}`).catch(() => null)]);
      if (ticket !== state.ticket) return;
      // with one rocket its name on every parameter says nothing
      if (info()?.rockets.length === 1) for (const c of table.columns) c.label = shortLabel(c.label);
      state.run = run;
      state.table = table;
    } catch (e) {
      if (ticket === state.ticket) showEmpty(h("p", { className: "bad" }, e.message));
      return;
    }
    renderStatus();
    if (!state.table.rows.length) return showEmpty(h("p", {}, "No samples yet"));
    showEmpty();
    columnOptions(metricSelect);
    columnOptions(scatterX);
    columnOptions(scatterY);
    columnOptions(scatterColor, [["", "nothing"]]);
    if (!column(state.metric)) {
      state.metric = (metrics().find(varied) ?? metrics()[0] ?? state.table.columns[0])?.name;
      scatterY.value = state.metric;
    }
    metricSelect.value = state.metric;
    if (state.xFor !== id) { state.xFor = id; scatterX.value = (parameters().find(varied) ?? state.table.columns[0]).name; scatterY.value = state.metric; }
    // without the flights there is nothing to plot over time or to compute a new result from
    newMetric.el.hidden = overTime.el.hidden = !state.table.flights;
    landing.el.hidden = !state.table.landing;
    PANELS.filter(p => p === sweep || !p.el.hidden).forEach(p => p.draw());
    if (state.table.flights && state.channelsOf !== id) {
      const first = state.table.rows.find(r => r.state === "done") ?? state.table.rows[0];
      state.channels = await api("/api/channels", { source: `${sampleId(first)}:${state.rocket}` }).catch(() => []);
      if (state.channels.length) state.channelsOf = id;
    }
  }

  async function open(id) {
    const known = batches().some(b => b.id === id);
    if (known) {
      if (state.batch !== id) { state.table = null; plots.forEach(p => p.reset()); }
      state.batch = id;
    }
    else if (id) {
      state.batch = null;
      renderTop();
      status.textContent = "";
      state.wanted = id;
      return showEmpty(h("p", {}, `No data for ${id}`), batches().length ? h("button", { onclick: () => choose(batches()[0].id) }, "Open newest") : "");
    }
    state.wanted = null;
    renderTop();
    if (!state.batch) {
      status.textContent = "";
      return showEmpty(h("a", { className: "button", href: "#sim/batch" }, "New batch"));
    }
    shared.setAddress("batch", state.batch);
    state.seen = signature();
    await load();
  }
  const signature = () => JSON.stringify([shared.sources.runs.filter(r => r.kind === "batch").map(r => [r.id, r.label, r.state])]);

  return {
    el,
    /** id is a batch, "" for the newest, null to keep what is open. */
    show: id => open(id || (batches().some(b => b.id === state.batch) ? state.batch : batches()[0]?.id)),
    update() {
      const live = ACTIVE.includes(info()?.state), changed = state.seen !== signature();
      state.seen = signature();
      if (state.wanted || !state.batch) return changed ? open(state.wanted || batches()[0]?.id) : undefined;
      if (changed) renderTop();
      if (live || changed) return load();
    },
  };
}

/** Fits y = a + b x. r is the correlation. null if x doesn't vary. */
function leastSquares(x, y) {
  const mean = v => v.reduce((a, b) => a + b, 0) / v.length, mx = mean(x), my = mean(y);
  let xx = 0, xy = 0, yy = 0;
  x.forEach((v, i) => { xx += (v - mx) ** 2; xy += (v - mx) * (y[i] - my); yy += (y[i] - my) ** 2; });
  return xx > 0 ? { a: my - xy / xx * mx, b: xy / xx, r: yy > 0 ? xy / Math.sqrt(xx * yy) : 0 } : null;
}
