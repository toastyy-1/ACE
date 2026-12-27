// how close two rockets came: separation channels and closest approaches, from their ECI states

import { Dataset } from "./expr.js";

export const SEPARATION = ["sep", "sep_rate", "v_rel"];
const STATE = ["t", "rx", "ry", "rz", "vx", "vy", "vz"];

const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];

/** Position and velocity at time t. Cubic between rows, so it stays accurate even if they are seconds apart. */
function stateAt({ columns: c, t: times }, t) {
  let i = 0, hi = times.length - 1;
  while (hi - i > 1) { const mid = (i + hi) >> 1; if (times[mid] <= t) i = mid; else hi = mid; }
  const h = times[i + 1] - times[i], s = (t - times[i]) / h, r = [], v = [];
  for (const axis of "xyz") {
    const r0 = c[`r${axis}`][i], dr = c[`r${axis}`][i + 1] - r0, v0 = c[`v${axis}`][i], v1 = c[`v${axis}`][i + 1];
    r.push(r0 + dr * s * s * (3 - 2 * s) + h * s * (1 - s) * (v0 * (1 - s) - v1 * s));
    v.push(6 * s * (1 - s) * dr / h + v0 * (1 - s) * (1 - 3 * s) + v1 * s * (3 * s - 2));
  }
  return { r, v };
}

/** Finds where fn changes sign between lo and hi. */
function root(fn, lo, hi) {
  const sign = fn(lo) < 0;
  for (let k = 0; k < 60; k++) { const mid = (lo + hi) / 2; if (fn(mid) < 0 === sign) lo = mid; else hi = mid; }
  return hi;
}

/**
 * Two files as one dataset: the columns of a, plus its distance and speed relative to b.
 * Rows are those of a, with one added at every closest approach.
 */
export class Pair extends Dataset {
  constructor(a, b, config, unitOf) {
    for (const d of [a, b]) {
      const missing = STATE.filter(n => !d.columns[n]);
      if (missing.length) throw new Error(`${d.name} has no ${missing.join(", ")}`);
    }
    const from = Math.max(a.t[0], b.t[0]) - 1e-6, to = Math.min(a.t.at(-1), b.t.at(-1)) + 1e-6;
    const relative = t => {
      const A = stateAt(a, t), B = stateAt(b, t);
      const dr = B.r.map((x, k) => x - A.r[k]), dv = B.v.map((x, k) => x - A.v[k]);
      return { dr, dv, closing: dot(dr, dv) }; // closing < 0 while they approach
    };

    const rows = []; // {t, i, s}: s of the way from row i of a to the next
    const minima = new Set();
    let last = null;
    for (let i = 0; i < a.rows; i++) {
      const t = a.t[i];
      if (!(t >= from && t <= to)) continue;
      const { closing } = relative(t);
      if (last && last.closing < 0 && closing >= 0) {
        const tca = root(x => relative(x).closing, last.t, t);
        minima.add(rows.length);
        if (t - tca > 1e-6) rows.push({ t: tca, i: last.i, s: (tca - last.t) / (t - last.t) });
      }
      rows.push({ t, i, s: 0 });
      last = { t, i, closing };
    }
    if (rows.length < 2) throw new Error(`${a.name} and ${b.name} have no time in common`);

    const columns = {};
    for (const [name, v] of Object.entries(a.columns)) {
      columns[name] = Float64Array.from(rows, ({ i, s }) => s ? v[i] + s * (v[i + 1] - v[i]) : v[i]);
    }
    columns.t = Float64Array.from(rows, row => row.t);
    for (const name of SEPARATION) columns[name] = new Float64Array(rows.length);
    const closing = rows.map(({ t }, k) => {
      const { dr, dv, closing } = relative(t), sep = Math.hypot(...dr), v_rel = Math.hypot(...dv);
      const values = [sep, sep > 0 ? closing / sep : v_rel, v_rel];
      SEPARATION.forEach((name, n) => { columns[name][k] = values[n]; });
      return closing;
    });

    super(`${a.name} – ${b.name}`, columns, config, unitOf);
    this.a = a;
    this.b = b;
    this.sepAt = t => Math.hypot(...relative(t).dr);
    const grounded = (d, t) => {
      const on = d.columns.on_ground;
      if (!on) return false;
      let i = 0, hi = d.rows - 1;
      while (i < hi) { const mid = (i + hi + 1) >> 1; if (d.t[mid] <= t + 1e-6) i = mid; else hi = mid - 1; }
      return on[i] === 1;
    };
    // standing next to each other on the ground doesn't count
    this.flying = rows.map(({ t }) => !(grounded(a, t) && grounded(b, t)));
    this.approaches = this.findApproaches(minima, closing);
  }

  /** Every closest approach, nearest first. Includes the ends of the data if they were closest there. */
  findApproaches(minima, closing) {
    const { t, sep, v_rel, altitude } = this.columns, found = [];
    let top = 0; // largest separation since the last one found
    for (let k = 0; k < this.rows; k++) {
      if (!this.flying[k]) continue;
      top = Math.max(top, sep[k]);
      const starts = !this.flying[k - 1] && closing[k] >= 0, ends = !this.flying[k + 1] && closing[k] < 0;
      if (!minima.has(k) && !starts && !ends) continue;

      const note = ends ? (k === this.rows - 1 ? "still closing when the data ends" : "both on the ground after this")
        : starts && !minima.has(k) ? (k === 0 ? "at the start of the data" : "at liftoff") : "";
      const approach = {
        pair: this, k, note, t: t[k], sep: sep[k], v_rel: v_rel[k],
        altitude: altitude?.[k] ?? NaN,
      };
      // tiny wobbles in the distance are one approach, not many
      const prev = found.at(-1), wobble = prev && top - Math.max(prev.sep, sep[k]) < Math.max(1, 0.01 * top);
      if (wobble && sep[k] >= prev.sep) continue;
      if (wobble) found.pop();
      found.push(approach);
      top = sep[k];
    }
    return found.sort((p, q) => p.sep - q.sep);
  }

  /** Seconds spent closer than limit, around row k. */
  timeInside(k, limit) {
    const { t, sep } = this.columns;
    if (!(sep[k] < limit)) return 0;
    const edge = step => {
      let j = k;
      while (this.flying[j + step] && sep[j + step] < limit) j += step;
      return this.flying[j + step] ? root(x => this.sepAt(x) - limit, t[j], t[j + step]) : t[j];
    };
    return edge(1) - edge(-1);
  }
}
