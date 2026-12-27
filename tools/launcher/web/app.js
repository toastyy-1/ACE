// page shell: tabs, the setup bar, and starting the three sections

import { h, api, attempt, report } from "./ui.js";
import { loadColumns } from "./columns.js";
import { store, subscribe, loadSetups, openSetup, save, revert } from "./store.js";
import * as rockets from "./rockets.js";
import * as sim from "./sim.js";
import * as analysis from "./analysis.js";

// a section exports init(root), and optionally show(args) and hide(). args are the parts of the address after its name
const SECTIONS = { rockets, sim, analysis };
const $ = id => document.getElementById(id);
let current = null;

function route() {
  const [name, ...args] = location.hash.slice(1).split("/").map(decodeURIComponent);
  const next = SECTIONS[name] ? name : "rockets";
  if (current && current !== next) SECTIONS[current].hide?.();
  current = next;
  for (const id of Object.keys(SECTIONS)) $(id).hidden = id !== current;
  for (const a of $("tabs").children) if (a.hash === `#${current}`) a.setAttribute("aria-current", "page"); else a.removeAttribute("aria-current");
  $("setupbar").hidden = current === "analysis";
  SECTIONS[current].show?.(args);
}

function renderBar() {
  const { setup, setups, dirty } = store;
  $("setup").replaceChildren(...setups.map(s => h("option", { value: s.name }, s.name)));
  $("setup").value = setup?.name ?? "";
  const readonly = setup?.readonly ?? true;
  $("setup-state").textContent = setup && readonly ? "read only" : "";
  $("setup-state").className = "dim";
  $("setup-copy").classList.toggle("primary", readonly);
  $("save").hidden = readonly;
  $("save").disabled = !dirty || readonly;
  $("revert").hidden = !dirty;
  $("setup-delete").hidden = readonly;
}

const mayLeave = () => !store.dirty || confirm(`Discard the changes to ${store.setup.name}?`);

$("setup").onchange = async () => {
  if (mayLeave()) await openSetup($("setup").value); else $("setup").value = store.setup.name;
};
$("save").onclick = save;
$("revert").onclick = () => { if (mayLeave()) revert(); };

$("setup-copy").onclick = () => attempt("setup", async () => {
  if (!mayLeave()) return;
  const from = store.setup.name, to = prompt("Name of the new setup:", `${from}-2`)?.trim();
  if (!to) return;
  await api(`/api/setups/${encodeURIComponent(from)}/copy`, { to });
  await loadSetups();
  await openSetup(to);
});

$("setup-delete").onclick = () => attempt("setup", async () => {
  const { name } = store.setup;
  if (!confirm(`Delete the setup ${name}? It is moved to data/trash.`)) return;
  await api(`/api/setups/${encodeURIComponent(name)}/delete`, {});
  await loadSetups();
  await openSetup(store.setups[0].name);
});

addEventListener("keydown", e => {
  if ((e.ctrlKey || e.metaKey) && e.key === "s") { e.preventDefault(); if (!$("save").disabled) save(); }
});
addEventListener("beforeunload", e => { if (store.dirty) e.preventDefault(); });
addEventListener("hashchange", route);

try {
  store.schema = await api("/api/schema");
  await Promise.all([loadSetups(), loadColumns()]);
  subscribe(renderBar);
  for (const [id, section] of Object.entries(SECTIONS)) section.init($(id));
  const last = localStorage.getItem("setup");
  await openSetup(store.setups.some(s => s.name === last) ? last : store.setups[0]?.name ?? "example");
} catch (e) {
  report("start", e.message);
}
route();
