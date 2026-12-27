// thrust curves: a small plot, its numbers, and the dialog that edits one as text

import { h, api, number } from "./ui.js";
import { Chart } from "./chart.js";

export const curveName = file => file.split("/").pop().replace(/\.csv$/, "");

/** Reads `time, thrust` lines by the sim's rules. problem is "" when the sim would take it. */
export function parseCurve(text) {
  const points = [];
  let first = true;
  for (const [i, line] of text.split("\n").entries()) {
    if (!line.trim()) continue;
    const parts = line.split(",").map(s => s.trim()), [t, thrust] = parts.map(Number);
    const isHeader = first && parts.some(s => s === "" || Number.isNaN(Number(s)));
    first = false;
    if (isHeader) continue;
    const wrong = parts.length !== 2 || parts.includes("") || !Number.isFinite(t) || !Number.isFinite(thrust) ? "has to be time, thrust"
      : t < 0 || thrust < 0 ? "can't have negative numbers"
      : points.length && t <= points.at(-1)[0] ? "needs a later time than the line above" : "";
    if (wrong) return { points, problem: `Line ${i + 1} ${wrong}.` };
    points.push([t, thrust]);
  }
  return { points, problem: points.length > 1 ? "" : "Needs at least two lines of time, thrust." };
}

function describe(points) {
  let impulse = 0;
  for (let i = 1; i < points.length; i++) impulse += (points[i][0] - points[i - 1][0]) * (points[i][1] + points[i - 1][1]) / 2;
  const peak = Math.max(...points.map(p => p[1]));
  return `Total impulse ${number(impulse / 1000)} kN s, peak ${number(peak / 1000)} kN, ends at ${number(points.at(-1)[0])} s`;
}

/** Plot with a line of numbers under it. Returns {el, show(points), destroy}. */
export function curvePlot() {
  const box = h("div", { className: "plot" }), text = h("p", { className: "small dim" });
  let summary = "";
  const chart = new Chart(box, {
    onHover: t => { const [v] = chart.drawOver(t); text.textContent = v ? `${number(v.y)} ${v.unit} at ${number(v.x)} s` : summary; },
    onZoom: range => chart.setZoom(range),
  });
  return {
    el: h("div", { className: "curveplot" }, box, text),
    show(points) {
      box.hidden = points.length < 2;
      text.textContent = summary = box.hidden ? "" : describe(points);
      if (box.hidden) return;
      chart.setData({ x: { label: "Time", unit: "s", isTime: true }, series: [{ label: "Thrust", unit: "N", color: "s1", x: points.map(p => p[0]), y: points.map(p => p[1]) }] });
    },
    destroy: () => chart.destroy(),
  };
}

const NEW_CURVE = "time_s,thrust_N\n0,0\n0.5,20000\n40,20000\n41,0\n";

/**
 * Opens the dialog. curve is the one to edit, or null for a new one. usedBy is a list of names.
 * Calls onSaved(curve) with the saved entry.
 */
export function editCurve({ setup, curve, usedBy, onSaved }) {
  const start = curve ? `time_s,thrust_N\n${curve.points.map(p => p.join(",")).join("\n")}\n` : NEW_CURVE;
  const name = h("input", { value: curve ? curveName(curve.file) : "", autocomplete: "off", spellcheck: false, required: true });
  const text = h("textarea", { value: start, rows: 16, spellcheck: false, className: "mono", ariaLabel: "Time and thrust lines" });
  const problem = h("p", { className: "bad small", role: "alert" }), plot = curvePlot();
  const saveButton = h("button", { type: "submit", className: "primary" }, "Save curve");

  const check = () => {
    const { points, problem: wrong } = parseCurve(text.value), typed = name.value.trim();
    const file = `thrust_curves/${typed}.csv`, taken = file !== curve?.file && setup.curves.some(c => c.file === file);
    plot.show(points);
    problem.textContent = wrong || (!typed ? "Give the curve a name." : taken ? `There already is a curve called ${typed}.` : "");
    saveButton.disabled = problem.textContent !== "";
  };
  const mayClose = () => text.value === start || confirm("Throw away the changes to this curve?");

  const form = h("form", { method: "dialog" },
    h("h2", {}, curve ? `Edit ${curveName(curve.file)}` : "New thrust curve"),
    h("p", { className: "small dim" }, curve && usedBy.length ? `Used by ${usedBy.join(", ")}. Give it another name to keep the old one.` : "One line per point: time in s, thrust in N."),
    h("p", {}, h("label", {}, "Name ", name)),
    h("div", { className: "curveedit" }, text, plot.el),
    problem,
    h("p", { className: "small dim" }, "This saves the curve's file right away. The setup itself keeps its unsaved changes."),
    h("div", { className: "row" }, saveButton, h("button", { type: "button", onclick: () => { if (mayClose()) dialog.close(); } }, "Cancel")));
  const dialog = h("dialog", { className: "curvedialog" }, form);

  form.oninput = check;
  form.onsubmit = async e => {
    e.preventDefault();
    saveButton.disabled = true;
    try {
      const saved = await api(`/api/setups/${encodeURIComponent(setup.name)}/curve`, { file: name.value.trim(), text: text.value });
      dialog.close();
      onSaved(saved);
    } catch (error) {
      problem.textContent = error.message;
      saveButton.disabled = false;
    }
  };
  dialog.oncancel = e => { if (!mayClose()) e.preventDefault(); };
  dialog.onclose = () => { plot.destroy(); dialog.remove(); };
  document.body.append(dialog);
  dialog.showModal();
  check();
}
