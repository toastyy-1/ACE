// which results a batch keeps when it deletes its flights: the button in the form, and the dialog behind it

import { h, attempt } from "./ui.js";
import { loadColumns, resultChoices } from "./columns.js";

/** Works like columnsButton: `names` are the value, undefined for every result. alone(): true with a single rocket. */
export function resultsButton(names, { alone }) {
  const el = h("button", { type: "button", className: "results", names });
  el.show = () => { el.textContent = !el.names ? "all" : el.names.length === 1 ? el.names[0] : el.names.length ? `${el.names.length} results` : "none"; };
  el.onclick = () => attempt("results", async () => {
    await loadColumns(); // own results may be new
    openDialog(el, resultChoices(alone()));
  });
  el.show();
  return el;
}

function openDialog(el, choices) {
  const boxes = choices.map(({ name }) => h("input", { type: "checkbox", value: name, checked: !el.names || el.names.includes(name), onchange: () => apply() }));
  function apply() {
    const chosen = boxes.filter(b => b.checked).map(b => b.value);
    el.names = chosen.length === boxes.length ? undefined : chosen;
    el.show();
    el.dispatchEvent(new Event("change"));
  }
  const every = (text, checked) => h("button", { type: "button", onclick: () => { for (const b of boxes) b.checked = checked; apply(); } }, text);
  const dialog = h("dialog", { className: "resultsdialog" }, h("h2", {}, "Results to keep"),
    h("div", { className: "list" }, choices.map((c, i) => h("label", { title: c.help }, boxes[i], c.name))),
    h("div", { className: "row" }, h("button", { type: "button", className: "primary", onclick: () => dialog.close() }, "Done"), every("All", true), every("None", false)));
  dialog.onclose = () => { dialog.remove(); el.focus(); };
  document.body.append(dialog);
  dialog.showModal();
}
