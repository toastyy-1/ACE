// the text side of plots ("Title: a, b as label [unit] vs x") and a text box that completes names. The math is in backend/expr.py

import { h } from "./ui.js";

/** Splits at commas that aren't inside parentheses. */
function splitList(text) {
  const parts = [""];
  let depth = 0;
  for (const c of text) {
    if (c === "(") depth++;
    if (c === ")") depth--;
    if (c === "," && depth === 0) parts.push(""); else parts[parts.length - 1] += c;
  }
  return parts.map(p => p.trim()).filter(Boolean);
}

/** Reads "expr as label [unit]" into {expr, label, unit, text}. */
export function parseItem(text) {
  let expr = text.trim(), unit, label;
  expr = expr.replace(/\s*\[([^\]]*)\]\s*$/, (_, u) => { unit = u.trim(); return ""; });
  expr = expr.replace(/\s+as\s+(.+)$/i, (_, l) => { label = l.trim(); return ""; });
  return { expr, unit, label: label ?? expr, text: text.trim() };
}

/** Reads a plot into {title, ys, x}. x is time if there is no "vs". */
export function parseSpec(spec) {
  const [, title = "", body] = spec.match(/^(?:([^:]*):)?([^]*)$/);
  const [ys, x] = body.split(/\s+vs\.?\s+/i);
  return { title: title.trim(), ys: splitList(ys).map(parseItem), x: parseItem(x?.trim() || "t") };
}

export const formatSpec = ({ title, ys, x }) =>
  (title ? `${title}: ` : "") + ys.map(y => y.text).join(", ") + (x.text === "t" ? "" : ` vs ${x.text}`);

/** Reads "name = expression" into [name, expression], or returns null. */
export const parseDefinition = text => text.trim().match(/^([a-z_]\w*)\s*=(?!=)\s*(.+)$/i)?.slice(1) ?? null;

/** True if an expression uses one of the names, directly or through a derived channel. */
export function usesAny(expr, wanted, channels = {}, seen = new Set()) {
  return (parseItem(expr).expr.match(/[a-z_]\w*/gi) ?? []).some(name => {
    if (wanted.includes(name)) return true;
    if (seen.has(name) || !Object.hasOwn(channels, name)) return false;
    seen.add(name);
    return usesAny(channels[name], wanted, channels, seen);
  });
}

/**
 * A text box that suggests names while typing. Enter submits, Tab or a click completes.
 *   names(): [{name, help, isFunction}], submit(text), onLeave: also submit when the box loses focus
 */
export function specInput({ names, submit, value = "", placeholder = "", label, onLeave = false }) {
  const input = h("input", { className: "spec", value, placeholder, ariaLabel: label, spellcheck: false, autocomplete: "off" });
  const menu = h("div", { className: "complete", hidden: true });
  let options = [], picked = -1;
  const wordAt = () => input.value.slice(0, input.selectionStart).match(/[a-z_]\w*$/i)?.[0] ?? "";
  const close = () => { menu.hidden = true; options = []; picked = -1; };
  const accept = ({ name, isFunction }) => {
    const end = input.selectionStart;
    input.setRangeText(name + (isFunction ? "(" : ""), end - wordAt().length, end, "end");
    close();
    input.focus();
  };
  const show = () => {
    const word = wordAt().toLowerCase(), starts = n => n.name.toLowerCase().startsWith(word);
    const found = names().filter(n => n.name.toLowerCase().includes(word) && n.name.toLowerCase() !== word);
    found.sort((a, b) => starts(b) - starts(a) || a.name.length - b.name.length);
    options = word ? found.slice(0, 9) : [];
    picked = -1;
    menu.replaceChildren(...options.map(n => h("div", { onpointerdown: e => { e.preventDefault(); accept(n); } }, n.name, h("small", {}, n.help))));
    menu.hidden = options.length === 0;
  };
  input.addEventListener("input", show);
  input.addEventListener("blur", () => { close(); if (onLeave) submit(input.value.trim()); });
  input.addEventListener("keydown", e => {
    if (e.key === "Escape") close();
    else if (e.key === "Tab" && options.length && !e.shiftKey) { e.preventDefault(); accept(options[Math.max(picked, 0)]); }
    else if (e.key === "Enter" && picked >= 0) { e.preventDefault(); accept(options[picked]); }
    else if (e.key === "Enter") { close(); submit(input.value.trim()); }
    else if ((e.key === "ArrowDown" || e.key === "ArrowUp") && options.length) {
      e.preventDefault();
      picked = e.key === "ArrowDown" ? (picked + 1) % options.length : (picked <= 0 ? options.length : picked) - 1;
      [...menu.children].forEach((c, i) => c.classList.toggle("on", i === picked));
    }
  });
  return { el: h("div", { className: "specbox" }, input, menu), input };
}
