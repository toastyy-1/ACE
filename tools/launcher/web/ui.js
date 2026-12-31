// small helpers every section uses

/** Builds an element: h("button", {onclick, className}, ...children). null children are skipped. */
export function h(tag, props = {}, ...children) {
  const el = Object.assign(document.createElement(tag), props);
  el.append(...children.flat().filter(c => c !== null && c !== undefined));
  return el;
}

async function request(path, body) {
  const options = body && { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) };
  let res;
  try { res = await fetch(path, options); } catch { throw new Error("Lost the connection to launcher.py. Start it again to keep going."); }
  if (!res.ok) throw Object.assign(new Error((await res.json()).error), { status: res.status });
  return res;
}

/** GET without a body, POST with one. Throws the server's error text; error.status is the HTTP status. */
export const api = async (path, body) => (await request(path, body)).json();

/** Posts body and saves the answer as a file. */
export async function download(path, body, filename) {
  const url = URL.createObjectURL(await (await request(path, body)).blob());
  h("a", { href: url, download: filename.replace(/[^\w.-]+/g, "_") }).click();
  setTimeout(() => URL.revokeObjectURL(url), 10000);
}

const errors = new Map();
/** Shows an error at the top of the page until report(source) clears it. */
export function report(source, text) {
  if (text) errors.set(source, text); else errors.delete(source);
  const el = document.getElementById("message");
  el.textContent = [...errors.values()].join("   ·   ");
  el.hidden = errors.size === 0;
}

/** Runs an async function and reports what it throws. Returns undefined then. */
export async function attempt(source, fn) {
  try { const result = await fn(); report(source); return result; } catch (e) { report(source, e.message); }
}

/** Calls fn once, ms after the last call. */
export function debounce(fn, ms = 300) {
  let timer;
  return (...args) => { clearTimeout(timer); timer = setTimeout(() => fn(...args), ms); };
}

/** Reads and sets "a.b.0.c" inside nested objects and lists. Setting undefined removes the key, and empty parents with it. */
export const getPath = (obj, path) => path.split(".").reduce((o, k) => o?.[k], obj);
export function setPath(obj, path, value) {
  const keys = path.split("."), last = keys.pop(), parents = [obj];
  for (const k of keys) {
    let next = parents.at(-1)[k];
    if (next === undefined || next === null) {
      if (value === undefined) return;
      next = parents.at(-1)[k] = {};
    }
    parents.push(next);
  }
  if (value !== undefined) { parents.at(-1)[last] = value; return; }
  delete parents.at(-1)[last];
  for (let i = keys.length; i > 0 && !Array.isArray(parents[i]) && !Object.keys(parents[i]).length; i--) delete parents[i - 1][keys[i - 1]];
}

/** A number for people: 4 to 5 useful digits. */
export function number(v, digits = 5) {
  if (typeof v !== "number" || !Number.isFinite(v)) return "–";
  if (v === 0) return "0";
  const size = Math.abs(v);
  if (size >= 1e7 || size < 1e-3) return v.toExponential(3);
  return size >= 10 ** (digits - 1) ? v.toFixed(0) : String(Number(v.toPrecision(digits)));
}

export const ago = seconds => {
  const s = Math.max(0, Date.now() / 1000 - seconds);
  return s < 60 ? "just now" : s < 3600 ? `${Math.floor(s / 60)} min ago` : s < 86400 ? `${Math.floor(s / 3600)} h ago` : `${Math.floor(s / 86400)} d ago`;
};
