// the Rockets section: edits config.rocket of the open setup. list on the left, the rocket and its stages in the middle, picture on the right

import { h, api, attempt, debounce, getPath, setPath, number } from "./ui.js";
import { store, subscribe, changed } from "./store.js";
import { field, select, applies, problemWith } from "./forms.js";
import { drawVehicle, isThin } from "./vehicle_view.js";
import { curveName, curvePlot, editCurve } from "./curve_editor.js";

const STARTS = [{ value: "ground", label: "Launch site" }, { value: "orbit", label: "Orbit" }, { value: "eci", label: "Position and velocity" }];
const VECTORS = ["eci_position_m", "eci_velocity_m_s", "initial_attitude_q"];
const NOSE = [{ value: "forward", label: "Along the velocity" }, { value: "up", label: "Straight up" }, { value: "own", label: "Own attitude", disabled: true }];
const FRAMES = [{ value: "over_ground", label: "the ground" }, { value: "inertial", label: "inertial space" }];
const SPACE = 1e5;         // m, from here up speeds are shown relative to inertial space
const DECIMALS = { altitude: 3, speed: 4 };  // of the start, 6 for its angles
// filled in when that start is picked and the values are missing: a circular orbit, 400 km up
const START_VALUES = {
  ground: { origin_lat: 0, origin_lon: 0 },
  orbit: { semi_major_axis_km: 6778.137, eccentricity: 0, inclination_deg: 51.6 },
  eci: { eci_position_m: [6778137, 0, 0], eci_velocity_m_s: [0, 7668.56, 0] },
};
// how far a copy is moved, because rockets that start at the same place collide at once
const APART = { ground: ["origin_lon", 0.01], orbit: ["true_anomaly_deg", 0.1], eci: ["eci_position_m.0", 1000] };
// yaml keys that share one input
const INPUT_OF = { start_in_orbit: "_start", start_in_eci: "_start" };

const $ = {};              // the fixed parts of the page
let chosen = 0;            // index of the rocket in the form
let stage = 0;             // index of the stage last worked on
let open = [true];         // which stages are unfolded
let checked = null;        // last answer of /api/check
let live = [];             // called after every edit, to update texts inside the form
let plots = [];
let fillStart = () => {};  // shows the last check in the start fields
let relativeTo = null;     // what the user wants speeds relative to
let setupName = null;

const rockets = () => store.config?.rocket?.rockets ?? [];
const rocket = () => rockets()[chosen];
const readonly = () => store.setup?.readonly ?? true;
const pathOf = (i, s) => `rocket.rockets.${i}` + (s === undefined ? "" : `.stage.${s}`);
const plural = (n, word) => `${n} ${word}${n === 1 ? "" : "s"}`;
// the hover text is only for symbols, a word says it already
const button = (text, about, onclick, disabled = false) => h("button", { type: "button", title: text.length > 1 ? "" : about, ariaLabel: about, onclick, disabled, hidden: readonly() }, text);

// ---- editing the config ----

const startOf = r => r.start_in_orbit ? "orbit" : r.start_in_eci ? "eci" : "ground";

function setStart(r, start) {
  for (const [key, value] of [["start_in_orbit", start === "orbit"], ["start_in_eci", start === "eci"]]) if (value || key in r) r[key] = value;
  const keys = store.schema.rocket.flatMap(g => g.keys);
  for (const [name, value] of Object.entries(START_VALUES[start])) {
    if (r[name] === undefined || problemWith(keys.find(k => k.key === name) ?? {}, r[name])) r[name] = structuredClone(value);
  }
}

/** The name itself, or with the next free number at its end. */
function freeName(name) {
  const taken = new Set(rockets().map(r => r.name));
  if (!taken.has(name)) return name;
  const base = name.replace(/_?\d+$/, "");
  let n = 2;
  while (taken.has(`${base}_${n}`)) n++;
  return `${base}_${n}`;
}

function moveApart(r) {
  const start = startOf(r), [path, step] = APART[start];
  const placeOf = q => JSON.stringify(Object.keys(START_VALUES[start]).concat(path).map(p => getPath(q, p) ?? 0));
  while (typeof getPath(r, path) === "number" && rockets().some(q => q !== r && startOf(q) === start && placeOf(q) === placeOf(r))) {
    setPath(r, path, Number((getPath(r, path) + step).toFixed(6)));
  }
}

function insertRocket(r, at) {
  r.name = freeName(r.name);
  store.config.rocket ??= {};
  store.config.rocket.rockets ??= [];
  rockets().splice(at, 0, r);
  moveApart(r);
  changed();
  choose(at);
}

function newStage(from) {
  const s = structuredClone(from);
  s.thrust_curve ??= store.setup.curves[0]?.file;
  return s;
}

function addRocket() {
  const r = structuredClone(store.schema.new.rocket);
  r.stage = r.stage.map(newStage);
  insertRocket(r, rockets().length);
}

function moveRocket(by) {
  const [r] = rockets().splice(chosen, 1);
  rockets().splice(chosen + by, 0, r);
  changed();
  choose(chosen + by, true);
}

function removeRocket() {
  if (!confirm(`Remove ${rocket().name}?`)) return;
  rockets().splice(chosen, 1);
  changed();
  choose(chosen);
}

/** Changes the list of stages, and the list of unfolded ones along with it. Ids always count from 1. */
function editStages(at, remove, added = [], unfold = true) {
  const stages = rocket().stage ??= [];
  stages.splice(at, remove, ...added);
  open.splice(at, remove, ...added.map(() => unfold));
  stages.forEach((s, i) => { s.id = i + 1; });
  stage = Math.min(at, stages.length - 1);
  changed();
  render();
  checkNow();
}

function moveStage(i, by, nth) {
  const [s] = rocket().stage.splice(i, 1), [wasOpen] = open.splice(i, 1);
  editStages(i + by, 0, [s], wasOpen);
  focusPath(pathOf(chosen, i + by), nth);
}

function addStage() {
  const s = newStage(store.schema.new.stage), below = rocket().stage?.at(-1);
  if (below?.geometry?.radius > 0) s.geometry.radius = below.geometry.radius;
  editStages(rocket().stage?.length ?? 0, 0, [s]);
  focusPath(pathOf(chosen, stage));
}

// ---- list ----

const problemsOf = i => (checked?.problems ?? []).filter(p => p.path === pathOf(i) || p.path.startsWith(`${pathOf(i)}.`));

function countText(problems) {
  const errors = problems.filter(p => p.level === "error").length, warnings = problems.length - errors;
  return [errors && h("span", { className: "bad" }, plural(errors, "error")), warnings && h("span", { className: "warn" }, plural(warnings, "warning"))]
    .filter(Boolean).flatMap((el, i) => i ? [", ", el] : [el]);
}

function renderList() {
  const hadFocus = $.list.contains(document.activeElement);
  $.list.replaceChildren(...rockets().map((r, i) => {
    const a = h("a", { href: `#rockets/${i}` }, h("b", {}, r.name ?? "no name"),
      h("span", { className: "small dim" }, `${plural(r.stage?.length ?? 0, "stage")}, ${r.fc ? r.fc.split("/").pop().replace(/\.so$/, "") : "no controller"}`),
      h("span", { className: "small" }, countText(problemsOf(i))));
    if (i === chosen) a.setAttribute("aria-current", "true");
    return h("li", {}, a);
  }));
  $.list.hidden = !rockets().length;
  if (hadFocus) $.list.querySelector("[aria-current]")?.focus();
  const last = rockets().length - 1, none = last < 0;
  for (const b of [$.add, $.copy, $.up, $.down, $.remove]) b.hidden = readonly();
  $.copy.disabled = none;
  $.up.disabled = none || chosen === 0;
  $.down.disabled = none || chosen === last;
  $.remove.disabled = none || last === 0;
}

// ---- docking pairs ----

function setTarget(r, target) {
  const order = Object.keys(r);
  setPath(r, "target_vehicle", target);
  keepOrder(r, order);
}

/** One row per rocket with a target vehicle: which one docks, and with what. */
function renderPairs() {
  const nth = controls($.pairs).indexOf(document.activeElement);
  const named = rockets().filter(r => r.name), free = named.filter(r => !r.target_vehicle), locked = readonly();
  const edit = fn => { fn(); changed(); render(); checkNow(); };
  const names = list => list.map(r => ({ value: r.name, label: r.name }));
  // a new pair starts with rockets that aren't in one yet
  const [next, other] = new Set([...free.filter(r => !named.some(q => q.target_vehicle === r.name)), ...free, ...named]);
  $.pairs.replaceChildren(
    h("div", { className: "row listhead" }, h("h2", {}, "Docking"), button("Add", "Add docking pair", () => edit(() => setTarget(next, other.name)), !free.length)),
    ...named.filter(r => r.target_vehicle).map(r => {
      const target = r.target_vehicle;
      const chaser = select(names(named.filter(q => q === r || !q.target_vehicle && q.name !== target)), r.name);
      const docksWith = select(names(named.filter(q => q !== r)), target);
      Object.assign(chaser, { ariaLabel: "Docking vehicle", disabled: locked, onchange: () => edit(() => { setTarget(r, undefined); setTarget(named.find(q => q.name === chaser.value), target); }) });
      Object.assign(docksWith, { ariaLabel: "Target vehicle", disabled: locked, onchange: () => edit(() => setTarget(r, docksWith.value)) });
      return h("div", { className: "pair" }, chaser, h("span", { className: "dim" }, "→"), docksWith, button("×", "Remove docking pair", () => edit(() => setTarget(r, undefined))));
    }));
  $.pairs.hidden = named.length < 2;
  if (nth >= 0) controls($.pairs)[nth]?.focus();
}

// ---- form ----

function choices() {
  const { controllers, curves } = store.setup;
  return {
    controller: controllers,
    curve: curves.map(c => ({ value: c.file, label: curveName(c.file) })),
    vehicle: rockets().filter(r => r !== rocket() && r.name).map(r => ({ value: r.name, label: r.name })),
    columns: { rockets: () => [rocket()] },
  };
}

/** What the thrust curve of a stage looks like, with buttons to change it. */
function curvePanel(s) {
  const plot = curvePlot(), problem = h("p", { className: "bad small" }), edit = button("Edit curve…", "Edit curve", () => openCurve(s, current()));
  const current = () => store.setup.curves.find(c => c.file === s.thrust_curve);
  let shown = null;
  const show = () => {
    const curve = current();
    if (curve === shown) return;
    shown = curve;
    plot.show(curve?.points ?? []);
    problem.textContent = curve?.problem ?? "";
    edit.disabled = !curve;
  };
  show();
  live.push(show);
  plots.push(plot);
  return h("div", { className: "curvepanel" }, plot.el, problem, h("div", { className: "row" }, edit, button("New curve…", "New curve", () => openCurve(s, null))));
}

function openCurve(s, curve) {
  const users = curve ? rockets().flatMap(r => (r.stage ?? []).flatMap((q, i) => q.thrust_curve === curve.file ? [`${r.name} stage ${i + 1}`] : [])) : [];
  const setup = store.setup;
  editCurve({ setup, curve, usedBy: users, onSaved: saved => {
    setup.curves = [...setup.curves.filter(c => c.file !== saved.file), saved].sort((a, b) => a.file.localeCompare(b.file));
    if (setup !== store.setup) return;
    s.thrust_curve = saved.file;
    changed();
    render();
    checkNow();
  } });
}

/**
 * The inputs of one schema group, or null if it doesn't apply.
 *   target: the rocket or stage, base its path, facts() what the keys' `when` depend on, onEdit(key) after a change
 */
function groupBox(group, target, base, { facts, onEdit }) {
  const present = !group.optional || getPath(target, group.optional) !== undefined;
  const toggle = () => {
    setPath(target, group.optional, present ? undefined : structuredClone(store.schema.new[group.optional]));
    changed();
    render();
  };
  if (!applies(group, facts())) {
    if (!group.optional || !present) return null;
    return h("p", { className: "warn row" }, `${group.group}: ignored for this shape`, button("Remove", `Remove the ${group.group.toLowerCase()}`, toggle));
  }

  const options = { readonly: readonly(), onChange: onEdit }, lists = choices();
  const inputs = present && h("div", { className: "form" }, group.keys.filter(k => applies(k, facts())).map(key => {
    const el = key.type === "start"
      ? field({ ...key, type: "choice", options: STARTS }, { _start: startOf(target) }, { ...options, onChange: () => { setStart(target, el.querySelector("select").value); onEdit(key); } })
      : field(key, target, { ...options, choices: lists[key.type] });
    el.dataset.path = `${base}.${key.key}`;
    if (VECTORS.includes(key.key)) live.push(() => { if (!el.contains(document.activeElement)) el.write(target[key.key]); });
    if (key.type === "columns") live.push(() => el.querySelector("button").show()); // the fins count too
    return el;
  }));
  if (inputs && facts().start === "eci" && group.keys.some(k => k.type === "start")) {
    const vectors = [...inputs.children].filter(el => VECTORS.some(k => el.dataset.path === `${base}.${k}`));
    inputs.children[0].after(startFields(target, base, Object.keys(target)), h("details", {}, h("summary", {}, "ECI vectors"), h("div", { className: "form" }, vectors)));
  }
  const extra = present && group.keys.some(k => k.type === "curve") ? curvePanel(target) : null;
  if (group.closed) return h("details", { className: "group" }, h("summary", {}, group.group), inputs, extra);

  const title = !group.optional ? h("h3", {}, group.group) : h("h3", {}, h("label", {}, h("input", { type: "checkbox", checked: present, disabled: readonly(), onchange: toggle }), group.group));
  const box = h("div", { className: "group" }, title, inputs || null, extra);
  if (group.optional) title.dataset.path = `${base}.${group.optional}`;
  return box;
}

/** Puts keys that were emptied and filled again back in their place, and new ones above the stages, so the yaml stays readable. */
function keepOrder(target, order) {
  const added = Object.keys(target).filter(k => !order.includes(k)), at = order.includes("stage") ? order.indexOf("stage") : order.length;
  const copy = { ...target };
  for (const k of [...order.slice(0, at), ...added, ...order.slice(at)]) if (k in copy) { delete target[k]; target[k] = copy[k]; }
}

/**
 * Place, speed and direction of a rocket with an ECI state. Only the vectors are stored, the server turns one into the other.
 * While the user stays in these fields all edits start from the same state, so a speed of 0 on the way to 0.5 doesn't lose the heading.
 */
function startFields(r, base, order) {
  const place = {}, keys = [...store.schema.place.flatMap(g => g.keys), { key: "nose", label: "Nose", type: "choice", options: NOSE }];
  keys.splice(4, 0, { key: "relative_to", label: "Relative to", type: "choice", options: FRAMES, default: "over_ground" });
  let from = null, changes = {}, asked = 0;
  const reset = () => { from = null; changes = {}; };

  const onChange = async ({ key }) => {
    if (key === "relative_to") { relativeTo = place.relative_to; reset(); fillStart(); return; }
    const spec = keys.find(k => k.key === key);
    if (place[key] === undefined || problemWith(spec, place[key])) return;
    from ??= Object.fromEntries(VECTORS.map(k => [k, r[k]]));
    changes[key] = place[key];
    if (place.nose === "up") changes.nose = "up"; // the attitude follows the velocity otherwise
    const mine = ++asked, body = { config: { sim: store.config.sim, rocket: { rockets: [{ ...r, ...from }] } }, rocket: 0, relative_to: place.relative_to, changes };
    const answer = await attempt("start position", () => api("/api/start", body));
    if (!answer || mine !== asked || !rockets().includes(r)) return;
    Object.assign(r, answer);
    keepOrder(r, order);
    changed();
  };
  const fields = keys.map(k => {
    const el = field(k, place, { readonly: readonly(), onChange });
    el.dataset.path = `${base}._place.${k.key}`;
    return el;
  });
  const box = h("div", { className: "form startfields" }, fields);
  box.addEventListener("focusout", e => { if (!box.contains(e.relatedTarget)) reset(); });

  fillStart = () => {
    const starts = checked?.starts?.[chosen];
    if (!starts || r !== rocket()) return;
    const frame = relativeTo ?? (starts.inertial.altitude >= SPACE ? "inertial" : "over_ground");
    const now = { ...starts[frame], relative_to: frame };
    keys.forEach((k, i) => { if (!(k.key in changes)) fields[i].write(typeof now[k.key] === "number" ? Number(now[k.key].toFixed(DECIMALS[k.key] ?? 6)) : now[k.key]); });
  };
  fillStart();
  return box;
}

/** All groups of a schema list. The form is only built again when an edit changes which inputs apply. */
function groupBoxes(groups, target, base, facts, onKey) {
  const before = JSON.stringify(facts()), order = Object.keys(target);
  const onEdit = key => {
    keepOrder(target, order);
    onKey?.(key);
    changed();
    if (JSON.stringify(facts()) !== before) render();
  };
  return groups.map(g => groupBox(g, target, base, { facts, onEdit }));
}

function rocketForm(r) {
  // rockets that target this one follow when it is renamed
  const followers = r.name ? rockets().filter(q => q.target_vehicle === r.name) : [];
  const onKey = key => { if (key.key === "name") for (const q of followers) setPath(q, "target_vehicle", r.name); };
  return groupBoxes(store.schema.rocket, r, pathOf(chosen), () => ({ start: startOf(r) }), onKey);
}

function aboutStage(s, i) {
  const mass = (s.dry_mass || 0) + (s.fuel_mass || 0) + (s.fins?.mass || 0);
  return [i === 0 && "booster", s.geometry?.shape ?? "cylinder", `${number(mass)} kg`, s.thrust_curve && curveName(s.thrust_curve)].filter(Boolean).join(", ");
}

function stageForm(s, i, count) {
  const about = h("span", { className: "dim small" }), base = pathOf(chosen, i);
  const describe = () => { about.textContent = aboutStage(s, i); };
  describe();
  live.push(describe);
  const buttons = h("div", { className: "stagebuttons" },
    button("↑", "Burn earlier", () => moveStage(i, -1, 0), i === 0),
    button("↓", "Burn later", () => moveStage(i, 1, 1), i === count - 1),
    button("Duplicate", `Duplicate stage ${i + 1}`, () => editStages(i + 1, 0, [structuredClone(s)])),
    button("Remove", `Remove stage ${i + 1}`, () => { if (confirm(`Remove stage ${i + 1}?`)) editStages(i, 1); }, count === 1));
  const details = h("details", { open: open[i] ?? false }, h("summary", {}, `Stage ${i + 1}`, about),
    groupBoxes(store.schema.stage, s, base, () => ({ shape: s.geometry?.shape ?? "cylinder" })));
  details.ontoggle = () => { open[i] = details.open; };
  const el = h("div", { className: "panel stage" }, buttons, details);
  el.dataset.path = base;
  const pick = () => { if (stage !== i) { stage = i; renderPicture(); } };
  el.addEventListener("focusin", pick);
  el.addEventListener("click", pick);
  return el;
}

/** Runs fn, which builds the form again, and puts the cursor and the scroll position back. */
function keepPlace(fn) {
  const el = document.activeElement, path = $.edit.contains(el) && el.closest("[data-path]")?.dataset.path;
  const scrollers = [$.edit, $.body, $.stages], tops = scrollers.map(s => s.scrollTop);
  const nth = path ? controls(el.closest("[data-path]")).indexOf(el) : -1, cursor = el?.selectionStart;
  fn();
  const box = [...$.edit.querySelectorAll("[data-path]")].find(q => q.dataset.path === path), next = box && controls(box)[nth];
  next?.focus({ preventScroll: true });
  if (next && typeof cursor === "number") next.setSelectionRange(cursor, cursor);
  if (!path && el?.isConnected) el.focus({ preventScroll: true });
  scrollers.forEach((s, i) => { s.scrollTop = tops[i]; });
}

const controls = el => [...el.querySelectorAll("input, select, button, summary")];

function renderForm() {
  plots.forEach(p => p.destroy());
  plots = [];
  live = [];
  fillStart = () => {};
  const r = rocket(), stages = r?.stage ?? [];
  $.stages.hidden = !r;
  if (!r) return $.body.replaceChildren(button("Add rocket", "Add rocket", addRocket));
  const name = h("h2"), rename = () => { name.textContent = r.name || "Rocket"; };
  rename();
  live.push(rename);
  $.body.replaceChildren(
    h("div", { className: "row stagehead" }, name, h("div", { className: "actions" }, $.up, $.down, $.copy, $.remove)),
    h("div", { className: "panel" }, ...rocketForm(r).filter(Boolean)));
  $.stages.replaceChildren(
    h("div", { className: "row stagehead" }, h("h2", {}, "Stages"), button("Add stage", "Add stage", addStage)),
    ...stages.map((s, i) => stageForm(s, i, stages.length)));
}

// ---- picture, problems and numbers ----

/** Opens and focuses the input of a config path, or the closest thing to it. */
function focusPath(path, nth) {
  const boxes = [...$.edit.querySelectorAll("[data-path]")], keys = path.split(".").map(k => INPUT_OF[k] ?? k);
  for (let n = keys.length; n > 2; n--) {
    const el = boxes.find(b => b.dataset.path === keys.slice(0, n).join("."));
    if (!el) continue;
    for (let d = el.querySelector(":scope > details") ?? el.closest("details"); d; d = d.parentElement.closest("details")) d.open = true;
    const wanted = el.matches(".stage") && nth === undefined ? el.querySelector("summary") : controls(el)[nth ?? (Number(keys[n]) || 0)];
    const target = wanted && !wanted.disabled ? wanted : controls(el).find(c => !c.disabled) ?? el;
    target.scrollIntoView({ block: el.matches(".stage") ? "start" : "center" });
    return target.focus({ preventScroll: true });
  }
}

function renderPicture() {
  const vehicle = checked?.vehicles?.[chosen], drawable = vehicle?.shapes?.length > 0, thin = drawable && isThin(vehicle);
  $.stretchrow.hidden = !thin;
  if (!drawable) return $.picture.replaceChildren(h("p", { className: "dim" }, "No radius or length yet"));
  const focused = [...$.picture.querySelectorAll(".stage")].indexOf(document.activeElement);
  $.picture.replaceChildren(drawVehicle(vehicle, { stage, stretch: thin && $.stretch.checked, action: readonly() ? "View" : "Edit", onStage: i => focusPath(pathOf(chosen, i)) }));
  if (focused >= 0) $.picture.querySelectorAll(".stage")[focused]?.focus();
}

/** For a key the sim ignores and that has no input here, so there is no other way to get rid of it. */
function removeButton({ level, path }) {
  const shown = [...$.edit.querySelectorAll("[data-path]")].some(el => el.dataset.path === path);
  if (level !== "warn" || shown || getPath(store.config, path) === undefined) return null;
  return button("Remove", `Remove ${path.split(".").pop()} from the setup`, () => { setPath(store.config, path, undefined); changed(); checkNow(); });
}

function renderProblems() {
  const mine = problemsOf(chosen), general = [...store.setup.problems.filter(p => p.path === "rocket"), ...(checked?.problems ?? []).filter(p => /^rocket\.(?!rockets\.\d)/.test(p.path))];
  // every text starts with the rocket's name, which is clear here
  const short = text => text.replace(`${rocket()?.name}, `, "").replace(`${rocket()?.name}: `, "").replace(/^stage/, "Stage");
  const lists = [["error", "bad"], ["warn", "warn"]].map(([level, className]) => {
    const found = [...general, ...mine].filter(p => p.level === level);
    return found.length ? [h("ul", { className }, found.map(p => h("li", { className: "row" }, h("button", { type: "button", className: "link", onclick: () => focusPath(p.path) }, short(p.text)), removeButton(p))))] : [];
  });
  $.problems.replaceChildren(...lists.flat());
  for (const el of $.edit.querySelectorAll(".key")) {
    const { path } = el.dataset;
    const hit = mine.filter(p => { const at = p.path.replace(/start_in_(orbit|eci)$/, "_start"); return at === path || at.startsWith(`${path}.`); });
    el.dataset.level = hit.some(p => p.level === "error") ? "error" : hit.length ? "warn" : "";
  }
}

const withUnit = s => s.label + (s.unit ? ` (${s.unit})` : "");

function renderStats() {
  const vehicle = checked?.vehicles?.[chosen];
  if (!vehicle?.stages) return $.stats.replaceChildren();
  const labels = [...new Set(vehicle.stages.flatMap(s => s.stats.map(withUnit)))];
  const cell = v => h("td", { className: "num" }, typeof v === "string" ? v : number(v, 4));
  $.stats.replaceChildren(
    h("h3", {}, "Whole rocket"),
    h("table", {}, h("tbody", {}, vehicle.stats.map(s => h("tr", {}, h("td", {}, withUnit(s)), cell(s.value))))),
    h("h3", {}, "Stages"),
    h("table", {},
      h("thead", {}, h("tr", {}, h("th", {}, ""), vehicle.stages.map((_, i) => h("th", { className: "num" }, i + 1)))),
      h("tbody", {}, labels.map(label => h("tr", {}, h("td", {}, label), vehicle.stages.map(s => cell(s.stats.find(q => withUnit(q) === label)?.value)))))));
}

function renderResult() {
  renderList();
  renderPairs();
  renderPicture();
  renderProblems();
  renderStats();
}

let checks = 0;
async function checkNow() {
  const n = ++checks;
  const answer = await attempt("rockets", () => api("/api/check", { setup: store.setup.name, config: store.config }));
  if (n !== checks || !answer) return;
  checked = answer;
  fillStart();
  renderResult();
}
const checkSoon = debounce(checkNow, 250);

// ---- the section ----

function render() {
  keepPlace(renderForm);
  renderResult();
}

/** Shows another rocket. keepOpen is for the same rocket at another place in the list. */
function choose(i, keepOpen = false) {
  chosen = Math.max(0, Math.min(i, rockets().length - 1));
  if (!keepOpen) { stage = 0; open = [true]; relativeTo = null; }
  history.replaceState(null, "", `#rockets/${chosen}`);
  render();
  if (!keepOpen) for (const s of [$.edit, $.body, $.stages]) s.scrollTop = 0;
  checkNow();
}

const visible = () => !$.root.hidden;

export function init(root) {
  $.root = root;
  $.list = h("ul", { className: "rocketlist" });
  $.add = button("Add", "Add rocket", addRocket);
  $.copy = button("Duplicate", "Duplicate rocket", () => insertRocket(structuredClone(rocket()), chosen + 1));
  $.up = button("↑", "Move up", () => moveRocket(-1));
  $.down = button("↓", "Move down", () => moveRocket(1));
  $.remove = button("Remove", "Remove rocket", removeRocket);
  $.pairs = h("div", { className: "pairs" });
  $.body = h("div");
  $.stages = h("div");
  $.edit = h("div", { className: "edit" }, $.body, $.stages);
  $.picture = h("div", {});
  $.stretch = h("input", { type: "checkbox", checked: localStorage.getItem("stretch") === "1", onchange: () => { localStorage.setItem("stretch", $.stretch.checked ? "1" : "0"); renderPicture(); } });
  $.stretchrow = h("label", { className: "small" }, $.stretch, "Stretch width");
  $.problems = h("div", { className: "problems" });
  $.stats = h("div", { className: "stats" });
  root.replaceChildren(h("div", { className: "rockets" },
    h("aside", { className: "list" },
      h("div", { className: "row listhead" }, h("h2", {}, "Rockets"), $.add), $.list, $.pairs),
    $.edit,
    h("aside", { className: "look" }, h("div", {}, $.picture, $.stretchrow, $.problems), $.stats)));

  subscribe(what => {
    if (what === "setup") {
      checked = null;
      if (setupName && setupName !== store.setup.name) chosen = 0;
      setupName = store.setup.name;
    }
    if (!visible()) return;
    if (what === "config") { live.forEach(fn => fn()); renderList(); renderPairs(); checkSoon(); }
    else if (what === "setup") choose(chosen);
    else { render(); checkNow(); }
  });
}

/** args is [rocket index]. Always builds the form again, the other sections may have changed the config. */
export function show([index]) {
  if (!store.setup) return;
  const i = index === undefined ? chosen : Number(index) || 0;
  choose(i, i === chosen && open.length > 0);
}
