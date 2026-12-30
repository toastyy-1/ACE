// builds inputs from definitions/config_keys.json

import { h, getPath, setPath } from "./ui.js";
import { columnsButton } from "./columns.js";
import { resultsButton } from "./results.js";

let nextId = 0;
const text = v => v === undefined || v === null ? "" : String(v);

/** Reads a number box. undefined when empty, NaN when it isn't a number. */
function readNumber(input, integer) {
  const s = input.value.trim();
  if (!s) return undefined;
  const v = Number(s);
  return integer && !Number.isInteger(v) ? NaN : v;
}

/** What is wrong with a value for this key, or "". */
export function problemWith(key, v) {
  if (v === undefined || v === "") return key.required ? "needed" : "";
  if (key.type === "vector") return Array.isArray(v) && v.length === key.size && v.every(Number.isFinite) ? "" : `needs ${key.size} numbers`;
  if (key.type === "number" || key.type === "integer") {
    if (typeof v !== "number" || !Number.isFinite(v)) return key.type === "integer" ? "needs a whole number" : "needs a number";
    if (key.min !== undefined && v < key.min) return `can't be below ${key.min}`;
    if (key.max !== undefined && v > key.max) return `can't be above ${key.max}`;
    if (key.above !== undefined && v <= key.above) return `has to be above ${key.above}`;
    if (key.below !== undefined && v >= key.below) return `has to be below ${key.below}`;
  }
  if (key.pattern && !new RegExp(`^(?:${key.pattern})$`).test(v)) return key.type === "text" && key.key === "name" ? "letters, digits, - _ and . only" : "has the wrong format";
  return "";
}

export const select = (options, value) => {
  const el = h("select", {}, options.map(o => typeof o === "string" ? h("option", { value: o }, o) : h("option", { value: o.value, disabled: !!o.disabled }, o.label)));
  const known = [...el.options].some(o => o.value === value);
  if (!known) el.append(h("option", { value }, `${value} (not found)`));
  el.value = value;
  return el;
};

/**
 * One labelled input for a key.
 *   target: object the value lives in, key.key is the path inside it
 *   options: {onChange(key), choices: list for controller, curve and vehicle keys, options of columnsButton and resultsButton, readonly}
 * An empty box removes the key, so the sim uses its default, which shows as the placeholder.
 */
export function field(key, target, options = {}) {
  const id = `f${nextId++}`, value = getPath(target, key.key);
  const placeholder = key.placeholder ?? (key.default !== undefined && !Array.isArray(key.default) ? String(key.default) : "");
  let input, read;

  if (key.type === "bool") {
    input = h("input", { type: "checkbox", id, checked: value ?? key.default ?? false });
    read = () => input.checked;
  } else if (key.type === "choice") {
    input = select(key.options, value ?? key.default ?? key.options[0]);
    read = () => input.value;
  } else if (["controller", "curve", "vehicle"].includes(key.type)) {
    input = select([{ value: "", label: key.required ? "choose…" : "none" }, ...(options.choices ?? [])], text(value));
    read = () => input.value || undefined;
  } else if (key.type === "columns" || key.type === "results") {
    input = (key.type === "columns" ? columnsButton : resultsButton)(value, options.choices);
    read = () => input.names;
  } else if (key.type === "vector") {
    const parts = Array.from({ length: key.size }, (_, i) => h("input", {
      value: text(value?.[i]), placeholder: key.default ? String(key.default[i]) : key.parts?.[i] ?? "", inputMode: "decimal", autocomplete: "off",
      ariaLabel: `${key.label} ${key.parts?.[i] ?? i + 1}`, title: key.parts?.[i] ?? "" }));
    parts[0].id = id;
    input = h("span", { className: `vector of${key.size}` }, parts);
    read = () => { const v = parts.map(p => readNumber(p)); return v.every(x => x === undefined) ? undefined : v.map(x => x ?? NaN); };
  } else if (key.input === "datetime" && !problemWith(key, value)) {
    input = h("input", { type: "datetime-local", step: 1, value: value ?? key.default });
    read = () => input.value ? input.value.padEnd(19, ":00") : undefined; // the browser leaves out seconds that are 0
  } else {
    const isNumber = key.type !== "text";
    input = h("input", { value: text(value), placeholder, autocomplete: "off", spellcheck: false, inputMode: isNumber ? "decimal" : "text" });
    read = isNumber ? () => readNumber(input, key.type === "integer") : () => input.value.trim() || undefined;
  }
  if (!input.id && key.type !== "vector") input.id = id;

  const label = h("label", { htmlFor: id, title: key.help ?? "" }, key.label);
  const el = h("div", { className: `key${key.type === "vector" ? " stacked" : ""}`, title: key.help ?? "" }, label, input, key.unit ? h("span", { className: "unit" }, key.unit) : null);
  const boxes = input.matches("span") ? [...input.children] : [input];

  const show = () => {
    const now = getPath(target, key.key), problem = problemWith(key, now);
    el.classList.toggle("set", now !== undefined);
    for (const b of boxes) b.setAttribute("aria-invalid", problem !== "");
    el.title = problem ? `${key.label} ${problem}` : key.help ?? "";
  };
  input.addEventListener(["bool", "choice", "controller", "curve", "vehicle", "columns", "results"].includes(key.type) ? "change" : "input", () => {
    setPath(target, key.key, read());
    show();
    options.onChange?.(key);
  });
  for (const b of boxes) b.disabled = !!options.readonly;
  show();
  /** Sets the value from outside. The box the user is typing in keeps its text. */
  el.write = v => {
    setPath(target, key.key, v);
    boxes.forEach((b, i) => { if (b !== document.activeElement) { const x = Array.isArray(v) ? v[i] : v; b.value = Number.isNaN(x) ? "" : text(x); } });
    show();
  };
  return el;
}

/** True if a key or group applies. facts is what `when` compares with, like {start: "orbit", shape: "cone"}. */
export const applies = (item, facts = {}) => Object.entries(item.when ?? {}).every(([k, want]) => [want].flat().includes(facts[k]));

/** A list of fields for the keys that apply. */
export const form = (keys, target, options = {}) =>
  h("div", { className: "form" }, keys.filter(k => applies(k, options.facts)).map(k => field(k, target, { ...options, choices: options.choices?.[k.type] })));
