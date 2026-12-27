// plot specs ("Title: a, b as label [unit] vs x") and the math inside them

const TOKEN = /\s*(?:(\d+\.?\d*(?:e[+-]?\d+)?|\.\d+(?:e[+-]?\d+)?)|([a-z_]\w*)|(<=|>=|==|!=|[-+*/^(),<>]))/iy;

// every value is {v, unit}: v is a number or one Float64Array entry per row.
// unit is null for plain numbers (fits anything) and "" when there is none or it is unknown
const sameUnit = args => {
  const units = [...new Set(args.map(a => a.unit).filter(u => u !== null))];
  return units.length === 1 ? units[0] : units.length ? "" : null;
};
const noUnit = args => args.every(a => a.unit === null) ? null : "";

/** Applies fn row by row, spreading plain numbers over all rows. */
function map(fn, args, unit) {
  const n = Math.max(...args.map(a => a.v.length ?? -1));
  if (n < 0) return { v: fn(...args.map(a => a.v)), unit };
  const out = new Float64Array(n), row = new Array(args.length);
  for (let i = 0; i < n; i++) {
    for (let k = 0; k < args.length; k++) row[k] = typeof args[k].v === "number" ? args[k].v : args[k].v[i];
    out[i] = fn(...row);
  }
  return { v: out, unit };
}

/** Reduces a channel to one number, for the whole flight. */
const whole = fn => ([a]) => ({ v: typeof a.v === "number" ? a.v : fn(a.v.filter(Number.isFinite)), unit: a.unit });
const each = (fn, unit = noUnit) => args => map(fn, args, typeof unit === "string" ? unit : unit(args));
const clamp1 = x => Math.min(1, Math.max(-1, x));

function ddt([a], t) {
  const y = a.v, n = t.length, out = new Float64Array(n);
  if (typeof y === "number") return { v: 0, unit: "" };
  for (let i = 0; i < n; i++) {
    const lo = Math.max(i - 1, 0), hi = Math.min(i + 1, n - 1), dt = t[hi] - t[lo];
    out[i] = dt > 0 ? (y[hi] - y[lo]) / dt : NaN;
  }
  return { v: out, unit: a.unit ? `${a.unit}/s` : "" };
}

function integral([a], t) {
  const at = i => typeof a.v === "number" ? a.v : a.v[i];
  const out = new Float64Array(t.length);
  for (let i = 1; i < t.length; i++) {
    const step = 0.5 * (at(i) + at(i - 1)) * (t[i] - t[i - 1]);
    out[i] = out[i - 1] + (Number.isFinite(step) ? step : 0);
  }
  return { v: out, unit: "" };
}

// name: [implementation, fewest arguments, most arguments, help]
export const FUNCTIONS = {
  norm: [each(Math.hypot, sameUnit), 1, 9, "length of a vector: norm(vx, vy, vz)"],
  deg: [each(x => x * 180 / Math.PI, "deg"), 1, 1, "radians to degrees"],
  rad: [each(x => x * Math.PI / 180, "rad"), 1, 1, "degrees to radians"],
  ddt: [ddt, 1, 1, "rate of change over time"],
  integral: [integral, 1, 1, "running integral over time"],
  peak: [whole(v => v.reduce((a, b) => Math.max(a, b), -Infinity)), 1, 1, "highest value of the flight"],
  first: [whole(v => v[0] ?? NaN), 1, 1, "value at the start"],
  last: [whole(v => v[v.length - 1] ?? NaN), 1, 1, "value at the end"],
  mean: [whole(v => v.reduce((a, b) => a + b, 0) / v.length), 1, 1, "average over all rows"],
  abs: [each(Math.abs, sameUnit), 1, 1, "absolute value"],
  min: [each(Math.min, sameUnit), 2, 9, "smaller of the arguments, row by row"],
  max: [each(Math.max, sameUnit), 2, 9, "larger of the arguments, row by row"],
  sqrt: [each(Math.sqrt), 1, 1, "square root"],
  exp: [each(Math.exp), 1, 1, "e^x"],
  log: [each(Math.log), 1, 1, "natural log"],
  log10: [each(Math.log10), 1, 1, "base 10 log"],
  sin: [each(Math.sin), 1, 1, "sine, radians in"],
  cos: [each(Math.cos), 1, 1, "cosine, radians in"],
  tan: [each(Math.tan), 1, 1, "tangent, radians in"],
  asin: [each(x => Math.asin(clamp1(x)), "rad"), 1, 1, "radians out"],
  acos: [each(x => Math.acos(clamp1(x)), "rad"), 1, 1, "radians out"],
  atan: [each(Math.atan, "rad"), 1, 1, "radians out"],
  atan2: [each(Math.atan2, "rad"), 2, 2, "atan2(y, x), radians out"],
};

const BINARY = {
  "+": [(a, b) => a + b, sameUnit], "-": [(a, b) => a - b, sameUnit],
  "*": [(a, b) => a * b, noUnit], "/": [(a, b) => a / b, noUnit], "^": [(a, b) => a ** b, noUnit],
  "<": [(a, b) => +(a < b), noUnit], ">": [(a, b) => +(a > b), noUnit],
  "<=": [(a, b) => +(a <= b), noUnit], ">=": [(a, b) => +(a >= b), noUnit],
  "==": [(a, b) => +(a === b), noUnit], "!=": [(a, b) => +(a !== b), noUnit],
};
const LEVELS = [["<", ">", "<=", ">=", "==", "!="], ["+", "-"], ["*", "/"]];

function tokenize(src) {
  const tokens = [], text = src.trimEnd();
  TOKEN.lastIndex = 0;
  while (TOKEN.lastIndex < text.length) {
    const at = TOKEN.lastIndex, m = TOKEN.exec(text);
    if (!m) throw new Error(`can't read "${text.slice(at).trim()}"`);
    tokens.push(m[1] ? { num: Number(m[1]) } : m[2] ? { name: m[2] } : { op: m[3] });
  }
  return tokens;
}

/** Turns an expression into a function of {get(name), t}. Throws on bad syntax. */
export function compile(src) {
  const tokens = tokenize(src);
  let pos = 0;
  const op = o => tokens[pos]?.op === o && ++pos;
  const need = o => { if (!op(o)) throw new Error(`missing "${o}" in "${src.trim()}"`); };
  const apply = (o, a, b) => ctx => { const args = [a(ctx), b(ctx)]; return map(BINARY[o][0], args, BINARY[o][1](args)); };

  function level(i) {
    if (i === LEVELS.length) return unary();
    let a = level(i + 1);
    while (LEVELS[i].includes(tokens[pos]?.op)) a = apply(tokens[pos++].op, a, level(i + 1));
    return a;
  }
  function unary() {
    if (op("+")) return unary();
    if (op("-")) { const a = unary(); return ctx => { const x = a(ctx); return map(y => -y, [x], x.unit); }; }
    const a = primary();
    return op("^") ? apply("^", a, unary()) : a;
  }
  function primary() {
    const tok = tokens[pos++];
    if (!tok) throw new Error(src.trim() ? `"${src.trim()}" is incomplete` : "nothing to plot yet");
    if (tok.num !== undefined) return () => ({ v: tok.num, unit: null });
    if (tok.op === "(") { const a = level(0); need(")"); return a; }
    if (!tok.name) throw new Error(`unexpected "${tok.op}" in "${src.trim()}"`);
    if (!op("(")) return tok.name === "pi" ? () => ({ v: Math.PI, unit: null }) : ctx => ctx.get(tok.name);

    const fn = Object.hasOwn(FUNCTIONS, tok.name) && FUNCTIONS[tok.name];
    if (!fn) throw new Error(`no function called ${tok.name}()`);
    const args = [];
    if (!op(")")) { do args.push(level(0)); while (op(",")); need(")"); }
    if (args.length < fn[1] || args.length > fn[2]) throw new Error(`wrong number of values in ${tok.name}()`);
    return ctx => fn[0](args.map(a => a(ctx)), ctx.t);
  }

  const root = level(0);
  if (pos < tokens.length) throw new Error(`unexpected "${Object.values(tokens[pos])[0]}" in "${src.trim()}"`);
  return root;
}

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

/** Reads "expr as label [unit]". Label and unit are optional. */
export function parseItem(text) {
  let expr = text.trim(), unit, label;
  expr = expr.replace(/\s*\[([^\]]*)\]\s*$/, (_, u) => { unit = u.trim(); return ""; });
  expr = expr.replace(/\s+as\s+(.+)$/i, (_, l) => { label = l.trim(); return ""; });
  return { expr, unit, label: label ?? expr, text: text.trim() };
}

/** Reads a whole plot spec. x is time if there is no "vs". */
export function parseSpec(spec) {
  const [, title = "", body] = spec.match(/^(?:([^:]*):)?([^]*)$/);
  const [ys, ...xs] = body.split(/\s+vs\.?\s+/i);
  if (xs.length > 1) throw new Error('only one "vs" per plot');
  return { title: title.trim(), ys: splitList(ys).map(parseItem), x: parseItem(xs[0]?.trim() || "t") };
}

export function formatSpec({ title, ys, x }) {
  return (title ? `${title}: ` : "") + ys.map(y => y.text).join(", ") + (x.text === "t" ? "" : ` vs ${x.text}`);
}

/** Names of the channels and functions an expression uses. */
export function namesIn(text) {
  try { return tokenize(parseItem(text).expr).map(tok => tok.name).filter(Boolean); } catch { return []; }
}

/** Reads a CSV into {column name: values}. */
export function parseCsv(csv) {
  const lines = csv.split("\n");
  const header = lines[0].trim().split(",");
  // the sim may still be writing, so skip rows that aren't complete
  const rows = lines.slice(1).map(l => l.split(",")).filter(r => r.length === header.length);
  return Object.fromEntries(header.map((h, c) =>
    [h, Float64Array.from(rows, r => r[c].trim() === "" ? NaN : Number(r[c]))]));
}

/** One CSV file. Evaluates expressions over its columns and the derived channels. */
export class Dataset {
  constructor(name, columns, config, unitOf) {
    this.name = name;
    this.columns = columns;
    this.rows = Object.values(columns)[0].length;
    this.t = columns.t ?? Float64Array.from({ length: this.rows }, (_, i) => i);
    this.unitOf = unitOf;
    this.setChannels(config.channels ?? {});
  }

  setChannels(channels) {
    this.channels = channels;
    this.cache = new Map();
    this.busy = new Set();
  }

  get(name) {
    if (Object.hasOwn(this.columns, name)) return { v: this.columns[name], unit: this.unitOf(name) };
    if (!Object.hasOwn(this.channels, name)) throw new Error(`no "${name}" in ${this.name}`);
    if (this.busy.has(name)) throw new Error(`channel "${name}" uses itself`);
    this.busy.add(name);
    try { return this.eval(this.channels[name]); } finally { this.busy.delete(name); }
  }

  /** Evaluates "expr [unit]", always as one value per row. */
  eval(text) {
    if (!this.cache.has(text)) {
      const item = parseItem(text);
      let { v, unit } = compile(item.expr)(this);
      if (typeof v === "number") v = new Float64Array(this.rows).fill(v);
      this.cache.set(text, { v, unit: item.unit ?? unit ?? "" });
    }
    return this.cache.get(text);
  }
}
