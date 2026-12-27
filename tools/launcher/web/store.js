// the open setup and its unsaved edits, shared by the Rockets and Simulation sections

import { api, attempt, report } from "./ui.js";

export const store = {
  schema: null,    // definitions/config_keys.json
  setups: [],      // GET /api/setups
  setup: null,     // GET /api/setups/{name}
  config: null,    // {sim, rocket, imu} with the edits
  dirty: false,
};

const listeners = new Set();
/** Calls fn(what) when "setup" (another setup or fresh from disk), "config" (an edit) or "saved" happens. */
export const subscribe = fn => { listeners.add(fn); return () => listeners.delete(fn); };
const tell = what => listeners.forEach(fn => fn(what));

/** Call after changing store.config. */
export function changed() {
  store.dirty = JSON.stringify(store.config) !== JSON.stringify(store.setup.config);
  tell("config");
}

function take(setup) {
  store.setup = setup;
  store.config = structuredClone(setup.config);
  store.dirty = false;
}

export async function loadSetups() {
  store.setups = await api("/api/setups");
}

export async function openSetup(name) {
  await attempt("setup", async () => {
    take(await api(`/api/setups/${encodeURIComponent(name)}`));
    localStorage.setItem("setup", name);
    report("save");
    tell("setup");
  });
}

/** Writes the edits to the yaml files. Returns true if they are on disk. */
export async function save() {
  if (!store.dirty) return true;
  const { name, version } = store.setup, sent = JSON.stringify(store.config);
  try {
    const fresh = await api(`/api/setups/${encodeURIComponent(name)}`, { config: store.config, version });
    if (store.setup.name !== name) return true;
    const newer = JSON.stringify(store.config) !== sent && store.config; // edits made while saving
    take(fresh);
    if (newer) store.config = newer;
    report("save");
    tell("saved");
    if (newer) changed();
    return true;
  } catch (e) {
    report("save", e.message);
    return false;
  }
}

export function revert() {
  take(store.setup);
  report("save");
  tell("setup");
}
