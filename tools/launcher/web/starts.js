// place, speed and direction of a rocket with an ECI state. Only its vectors are stored, the server turns one into the other

import { h, api, attempt } from "./ui.js";
import { store, changed } from "./store.js";
import { field, problemWith } from "./forms.js";

export const VECTORS = ["eci_position_m", "eci_velocity_m_s", "initial_attitude_q"];
const NOSE = [{ value: "forward", label: "Along the velocity" }, { value: "up", label: "Straight up" }, { value: "own", label: "Own attitude", disabled: true }];
const FRAMES = [{ value: "over_ground", label: "the ground" }, { value: "inertial", label: "inertial space" }];
const SPACE = 1e5;         // m, from here up speeds are shown relative to inertial space
const DECIMALS = { altitude: 3, speed: 4 };  // 6 for the angles

/** What speed and heading are relative to unless the user picks something. */
export const usualFrame = starts => starts.inertial.altitude >= SPACE ? "inertial" : "over_ground";

export const vectorsOf = r => Object.fromEntries(VECTORS.map(k => [k, r[k]]));

/** Puts keys that were emptied and filled again back in their place, and new ones above the stages, so the yaml stays readable. */
export function keepOrder(target, order) {
  const added = Object.keys(target).filter(k => !order.includes(k)), at = order.includes("stage") ? order.indexOf("stage") : order.length;
  const copy = { ...target };
  for (const k of [...order.slice(0, at), ...added, ...order.slice(at)]) if (k in copy) { delete target[k]; target[k] = copy[k]; }
}

/** The vectors of rocket r after changes to its start, from the state in `from`. undefined if that failed. */
export const movedVectors = (r, from, relative_to, changes) => attempt("start position", () =>
  api("/api/start", { config: { sim: store.config.sim, rocket: { rockets: [{ ...r, ...from }] } }, rocket: 0, relative_to, changes }));

/**
 * The inputs for one rocket. onFrame(frame) is called when the user picks what the speed is relative to.
 * While the user stays in these fields all edits start from the same state, so a speed of 0 on the way to 0.5 doesn't lose the heading.
 */
export function startFields(r, { base, readonly, onFrame }) {
  const place = {}, order = Object.keys(r), keys = [...store.schema.place.flatMap(g => g.keys), { key: "nose", label: "Nose", type: "choice", options: NOSE }];
  keys.splice(4, 0, { key: "relative_to", label: "Relative to", type: "choice", options: FRAMES, default: "over_ground" });
  let from = null, changes = {}, asked = 0;
  const reset = () => { from = null; changes = {}; };

  const onChange = async ({ key }) => {
    if (key === "relative_to") { reset(); onFrame(place.relative_to); return; }
    const spec = keys.find(k => k.key === key);
    if (place[key] === undefined || problemWith(spec, place[key])) return;
    from ??= vectorsOf(r);
    changes[key] = place[key];
    if (place.nose === "up") changes.nose = "up"; // the attitude follows the velocity otherwise
    const mine = ++asked, answer = await movedVectors(r, from, place.relative_to, changes);
    if (!answer || mine !== asked || !store.config.rocket?.rockets?.includes(r)) return;
    Object.assign(r, answer);
    keepOrder(r, order);
    changed();
  };
  const fields = keys.map(k => {
    const el = field(k, place, { readonly, onChange });
    el.dataset.path = `${base}._place.${k.key}`;
    return el;
  });
  const box = h("div", { className: "form startfields" }, fields);
  box.addEventListener("focusout", e => { if (!box.contains(e.relatedTarget)) reset(); });

  /** Shows a start as the server describes it, but leaves what the user is changing. */
  box.fill = (starts, frame) => {
    frame ??= usualFrame(starts);
    const now = { ...starts[frame], relative_to: frame };
    for (const [key, v] of Object.entries(now)) if (typeof v === "number") now[key] = Number(v.toFixed(DECIMALS[key] ?? 6));
    now.heading %= 360; // rounding can give 360
    keys.forEach((k, i) => { if (!(k.key in changes)) fields[i].write(now[k.key]); });
  };
  return box;
}
