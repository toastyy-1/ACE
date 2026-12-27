// the Analysis section: its tabs, and what they share

import { h, api, attempt, report } from "./ui.js";
import { flightView } from "./flight_plots.js";
import { batchView } from "./batch_plots.js";

const POLL_MS = 3000;

/** What both tabs use. */
const shared = {
  plots: {},                        // GET /api/plots
  sources: { runs: [], files: [] }, // GET /api/sources
  /** Opens a tab. rest is the part of the address after its name. */
  open: (tab, rest) => { location.hash = address(tab, rest); },
  /** Puts what is shown into the address, without a new step for the back button. */
  setAddress: (tab, rest) => { last = { tab, rest }; history.replaceState(null, "", address(tab, rest)); markTab(tab); },
  /** Saves an entry of plots.json, null deletes it. Returns true if it worked. */
  save: async (section, name, value) => {
    const saved = await attempt("plots", () => api("/api/plots", { section, name, value }));
    if (saved) shared.plots = saved;
    return !!saved;
  },
  /** Names for the text boxes: channels of a flight, then functions. */
  suggestions: channels => [...channels.map(c => ({ name: c.name, help: c.help })),
    ...Object.entries(shared.plots.functions ?? {}).map(([name, help]) => ({ name, help, isFunction: true }))],
};

const LABELS = { flight: "Flight", batch: "Batch" };
const views = {};
let last = { tab: "flight", rest: "" }, links, timer = 0, visible = false;

const address = (tab, rest) => `#analysis/${tab}${rest ? `/${rest.split("/").map(encodeURIComponent).join("/").replaceAll("%3A", ":").replaceAll("%2C", ",")}` : ""}`;

function markTab(tab) {
  for (const [name, a] of Object.entries(links)) {
    if (name === tab) a.setAttribute("aria-current", "page"); else a.removeAttribute("aria-current");
    views[name].el.hidden = name !== tab;
  }
}

async function loadSources() {
  try {
    shared.sources = await api("/api/sources");
    report("sources");
  } catch (e) { report("sources", e.message); }
}

async function poll() {
  await loadSources();
  if (!visible) return;
  await views[last.tab].update();
  if (visible) timer = setTimeout(poll, POLL_MS);
}

export function init(root) {
  Object.assign(views, { flight: flightView(shared), batch: batchView(shared) });
  links = Object.fromEntries(Object.entries(LABELS).map(([tab, label]) => {
    const a = h("a", { href: `#analysis/${tab}` }, label);
    a.onclick = e => { if (tab === last.tab) e.preventDefault(); };
    return [tab, a];
  }));
  root.append(h("nav", { className: "row subtabs", ariaLabel: "Analysis" }, Object.values(links)), ...Object.values(views).map(v => v.el));
  matchMedia("(prefers-color-scheme: dark)").addEventListener("change", () => Object.values(views).forEach(v => v.redraw()));
}

export async function show(args) {
  clearTimeout(timer);
  visible = true;
  const tab = views[args[0]] ? args[0] : last.tab;
  const rest = args.length > 1 ? args.slice(1).join("/") : args[0] ? null : last.rest;
  last = { tab, rest: rest ?? "" };
  markTab(tab);
  const [plots] = await Promise.all([attempt("plots", () => api("/api/plots")), loadSources()]);
  if (plots) shared.plots = plots;
  if (!visible || last.tab !== tab) return;
  await views[tab].show(rest);
  clearTimeout(timer);
  timer = setTimeout(poll, POLL_MS);
}

export function hide() {
  visible = false;
  clearTimeout(timer);
}
