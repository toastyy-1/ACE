// which columns of the flight data are exported: the button in the forms, and the dialog behind it

import { h, api, attempt } from "./ui.js";

const FIN = /^delta(?:_cmd)?(\d)$/;
const TIME = "t";                    // always exported, plots need it
export const CSV_BYTES = 22;         // per value of a single run, which keeps the CSV and a .npy copy
export const BATCH_BYTES = 8;        // per value of a batch, which only keeps the .npy

let known = { columns: [], uses: [], results: [] }; // GET /api/columns
export async function loadColumns() { known = await api("/api/columns"); }

/** What a batch can keep of its flights: [{name, help}]. alone leaves out what needs two rockets. */
export const resultChoices = alone => known.results.filter(r => !(alone && r.paired));

/** The entries these rockets can export, with only as many fin columns as there are fins. */
function available(rockets) {
  const fins = Math.max(0, ...rockets.flatMap(r => (r.stage ?? []).map(s => s.fins?.count || 0)));
  return known.columns.map(e => ({ ...e, columns: e.columns.filter(c => !FIN.test(c) || Number(c.match(FIN)[1]) < fins) })).filter(e => e.columns.length);
}

/** CSV columns of a list of names. No names means every column. */
function expand(names, entries) {
  const wanted = new Set(names ?? entries.map(e => e.name));
  return new Set(entries.flatMap(e => wanted.has(e.name) ? e.columns : e.columns.filter(c => wanted.has(c) || c === TIME)));
}

/** The shortest list of names for these columns, r instead of rx, ry, rz. */
const shorten = (chosen, entries) => entries.flatMap(e => e.columns.every(c => chosen.has(c)) ? [e.name] : e.columns.filter(c => chosen.has(c)));

/** Bytes that a minute of flight writes. interval and names replace what the rockets say themselves. */
export function bytesPerMinute(rockets, { interval, names, step, bytes }) {
  const rows = r => 60 / Math.max(interval ?? r.export_interval ?? 0, step || 0.01);
  return rockets.reduce((sum, r) => sum + rows(r) * expand(names ?? r.export_columns, available([r])).size * bytes, 0);
}

/**
 * A button that shows how many columns are chosen and opens the dialog. Its `names` are the value, undefined for the
 * default: every column, or with `inherit` what the setup says. Fires "change" after every edit.
 *   rockets(): the rockets the choice is for
 */
export function columnsButton(names, { rockets, inherit = false }) {
  const el = h("button", { type: "button", className: "columns", names });
  el.show = () => {
    const n = expand(el.names, available(rockets())).size;
    el.textContent = !el.names ? inherit ? "as in setup" : "all" : n === 1 ? "1 column" : `${n} columns`;
  };
  el.onclick = () => attempt("columns", async () => {
    await loadColumns(); // own views and results may be new
    openDialog(el, rockets(), inherit);
  });
  el.show();
  return el;
}

function openDialog(el, rockets, inherit) {
  const entries = available(rockets), all = entries.flatMap(e => e.columns), can = new Set(all);
  const uses = known.uses.map(u => ({ name: u.name, columns: u.columns.filter(c => can.has(c)) }));
  // without a choice of its own it starts from what the rockets export now
  const start = () => el.names || !inherit ? expand(el.names, entries) : new Set(rockets.flatMap(r => [...expand(r.export_columns, available([r]))]));
  let chosen = start();

  const boxes = [];
  const box = (name, title, columns, toggle) => {
    const input = h("input", { type: "checkbox", disabled: columns.every(c => c === TIME), onchange: () => { toggle(input.checked); apply(shorten(chosen, entries)); } });
    boxes.push({ input, columns });
    return h("label", { title }, input, name);
  };
  const isOn = columns => columns.every(c => chosen.has(c));

  const useBox = use => box(use.name, use.columns.join(", "), use.columns, on => {
    if (on) return use.columns.forEach(c => chosen.add(c));
    // what another chosen one needs stays
    const kept = new Set([TIME, ...uses.filter(u => u !== use && isOn(u.columns)).flatMap(u => u.columns)]);
    use.columns.filter(c => !kept.has(c)).forEach(c => chosen.delete(c));
  });
  const entryBox = e => box(e.name, e.help, e.columns, on => e.columns.forEach(c => on ? chosen.add(c) : chosen.delete(c)));

  const count = h("span", { className: "dim" });
  function show() {
    for (const { input, columns } of boxes) {
      input.checked = isOn(columns);
      input.indeterminate = !input.checked && columns.some(c => c !== TIME && chosen.has(c));
    }
    count.textContent = `${chosen.size} of ${all.length} columns`;
  }
  function apply(names) {
    // every column is the default, unless the setup has a say
    el.names = !inherit && chosen.size === all.length ? undefined : names;
    el.show();
    el.dispatchEvent(new Event("change"));
    show();
  }
  const reset = (text, names) => h("button", { type: "button", onclick: () => { el.names = names; chosen = start(); apply(names); } }, text);

  const dialog = h("dialog", { className: "columnsdialog" },
    h("div", { className: "row" }, h("h2", {}, "Columns to export"), count),
    h("fieldset", { className: "uses" }, h("legend", {}, "Needed for"), uses.map(useBox)),
    h("div", { className: "checks" }, [...Map.groupBy(entries, e => e.group)].map(([group, items]) => h("fieldset", {}, h("legend", {}, group), items.map(entryBox)))),
    h("div", { className: "row" }, h("button", { type: "button", className: "primary", onclick: () => dialog.close() }, "Done"),
      reset("All", inherit ? entries.map(e => e.name) : undefined), reset("None", [TIME]), inherit ? reset("As in setup", undefined) : null));
  dialog.onclose = () => { dialog.remove(); el.focus(); };
  document.body.append(dialog);
  show();
  dialog.showModal();
}
