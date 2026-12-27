"""The language of plots, channels and metrics: "Title: a, b as label [unit] vs x".

A value is a pair (v, unit). v is a number or an array with one entry per row. unit is None for plain numbers (they
fit anything) and "" when there is none or it is unknown.
"""

import re
from functools import lru_cache
from typing import NamedTuple

import numpy as np

from .layout import ApiError

TOKEN = re.compile(r"\s*(?:(\d+\.?\d*(?:[eE][+-]?\d+)?|\.\d+(?:[eE][+-]?\d+)?)|([A-Za-z_]\w*)|(<=|>=|==|!=|[-+*/^(),<>]))",
                   re.ASCII)
NAME = re.compile(r"[A-Za-z_]\w*", re.ASCII)


class ExprError(ApiError):
    """An expression that can't be read or evaluated."""


# ---- units ----

def same_unit(units):
    known = {u for u in units if u is not None}
    return known.pop() if len(known) == 1 else "" if known else None


def no_unit(units):
    return None if all(u is None for u in units) else ""


# ---- functions ----

def each(fn, unit=no_unit):
    """A function that works row by row."""
    def run(args, t):
        units = [u for _, u in args]
        return fn(*(v for v, _ in args)), unit if isinstance(unit, str) else unit(units)
    return run


def whole(fn):
    """A function that reduces a channel to one number for the whole flight, ignoring nan."""
    def run(args, t):
        v, unit = args[0]
        if np.ndim(v):
            v = v[np.isfinite(v)]
            v = np.float64(fn(v) if len(v) else np.nan)
        return v, unit
    return run


def norm(*args):
    return np.sqrt(sum(a * a for a in args))


def reduce_with(fn):
    def run(first, *rest):
        for a in rest:
            first = fn(first, a)
        return first
    return run


def ddt(args, t):
    y, unit = args[0]
    if not np.ndim(y):
        return np.float64(0), ""
    n = len(t)
    lo, hi = np.maximum(np.arange(n) - 1, 0), np.minimum(np.arange(n) + 1, n - 1)
    dt = t[hi] - t[lo]
    return np.where(dt > 0, (y[hi] - y[lo]) / np.where(dt > 0, dt, 1), np.nan), f"{unit}/s" if unit else ""


def integral(args, t):
    y = np.broadcast_to(args[0][0], t.shape)
    step = 0.5 * (y[1:] + y[:-1]) * np.diff(t)
    out = np.zeros(len(t))
    np.cumsum(np.where(np.isfinite(step), step, 0), out=out[1:])
    return out, ""


def at(args, t):
    (x, unit), (condition, _) = args
    condition = np.broadcast_to(condition, t.shape)
    hits = np.flatnonzero((condition != 0) & ~np.isnan(condition))
    return np.float64(np.broadcast_to(x, t.shape)[hits[0]] if len(hits) else np.nan), unit


# name: (implementation, fewest arguments, most arguments, help)
FUNCTIONS = {
    "norm": (each(norm, same_unit), 1, 9, "length of a vector: norm(vx, vy, vz)"),
    "deg": (each(lambda x: x * 180 / np.pi, "deg"), 1, 1, "radians to degrees"),
    "rad": (each(lambda x: x * np.pi / 180, "rad"), 1, 1, "degrees to radians"),
    "ddt": (ddt, 1, 1, "rate of change over time"),
    "integral": (integral, 1, 1, "running integral over time"),
    "peak": (whole(np.max), 1, 1, "highest value of the flight"),
    "lowest": (whole(np.min), 1, 1, "lowest value of the flight"),
    "first": (whole(lambda v: v[0]), 1, 1, "value at the start"),
    "last": (whole(lambda v: v[-1]), 1, 1, "value at the end"),
    "mean": (whole(np.mean), 1, 1, "average over all rows"),
    "at": (at, 2, 2, "value when a condition is first true: at(altitude, mach > 1)"),
    "abs": (each(np.abs, same_unit), 1, 1, "absolute value"),
    "min": (each(reduce_with(np.minimum), same_unit), 2, 9, "smaller of the arguments, row by row"),
    "max": (each(reduce_with(np.maximum), same_unit), 2, 9, "larger of the arguments, row by row"),
    "sqrt": (each(np.sqrt), 1, 1, "square root"),
    "exp": (each(np.exp), 1, 1, "e^x"),
    "log": (each(np.log), 1, 1, "natural log"),
    "log10": (each(np.log10), 1, 1, "base 10 log"),
    "sin": (each(np.sin), 1, 1, "sine, radians in"),
    "cos": (each(np.cos), 1, 1, "cosine, radians in"),
    "tan": (each(np.tan), 1, 1, "tangent, radians in"),
    "asin": (each(lambda x: np.arcsin(np.clip(x, -1, 1)), "rad"), 1, 1, "radians out"),
    "acos": (each(lambda x: np.arccos(np.clip(x, -1, 1)), "rad"), 1, 1, "radians out"),
    "atan": (each(np.arctan, "rad"), 1, 1, "radians out"),
    "atan2": (each(np.arctan2, "rad"), 2, 2, "atan2(y, x), radians out"),
}


def as_number(compare):
    return lambda a, b: compare(a, b) * 1.0


BINARY = {
    "+": (np.add, same_unit), "-": (np.subtract, same_unit),
    "*": (np.multiply, no_unit), "/": (np.divide, no_unit), "^": (lambda a, b: a ** b, no_unit),
    "<": (as_number(np.less), no_unit), ">": (as_number(np.greater), no_unit),
    "<=": (as_number(np.less_equal), no_unit), ">=": (as_number(np.greater_equal), no_unit),
    "==": (as_number(np.equal), no_unit), "!=": (as_number(np.not_equal), no_unit),
}
LEVELS = (("<", ">", "<=", ">=", "==", "!="), ("+", "-"), ("*", "/"))  # weakest first


# ---- parser ----

def tokenize(text):
    """Splits an expression into (kind, value) with kind "number", "name" or "op"."""
    tokens, pos, text = [], 0, text.rstrip()
    while pos < len(text):
        m = TOKEN.match(text, pos)
        if not m:
            raise ExprError(f'can\'t read "{text[pos:].strip()}"')
        number, name, op = m.groups()
        tokens.append(("number", np.float64(number)) if number else ("name", name) if name else ("op", op))
        pos = m.end()
    return tokens


class Parser:
    """Builds a function of a context, which has get(name) -> value and the time t."""

    def __init__(self, text):
        self.text, self.tokens, self.pos = text.strip(), tokenize(text), 0

    def parse(self):
        run = self.level(0)
        if self.pos < len(self.tokens):
            raise ExprError(f'unexpected "{self.shown(self.pos)}" in "{self.text}"')
        return run

    def shown(self, i):
        kind, value = self.tokens[i]
        return f"{value:g}" if kind == "number" else value

    def next_op(self, *ops):
        """Takes the next token if it is one of these operators."""
        if self.pos < len(self.tokens):
            kind, value = self.tokens[self.pos]
            if kind == "op" and value in ops:
                self.pos += 1
                return value
        return None

    def need(self, op):
        if not self.next_op(op):
            raise ExprError(f'missing "{op}" in "{self.text}"')

    def level(self, i):
        if i == len(LEVELS):
            return self.unary()
        run = self.level(i + 1)
        while op := self.next_op(*LEVELS[i]):
            run = self.binary(op, run, self.level(i + 1))
        return run

    @staticmethod
    def binary(op, a, b):
        fn, unit = BINARY[op]

        def run(ctx):
            (x, x_unit), (y, y_unit) = a(ctx), b(ctx)
            return fn(x, y), unit((x_unit, y_unit))
        return run

    def unary(self):
        if self.next_op("+"):
            return self.unary()
        if self.next_op("-"):
            a = self.unary()

            def negative(ctx):
                v, unit = a(ctx)
                return -v, unit
            return negative
        a = self.primary()
        return self.binary("^", a, self.unary()) if self.next_op("^") else a

    def primary(self):
        if self.pos >= len(self.tokens):
            raise ExprError(f'"{self.text}" is incomplete' if self.text else "nothing to plot yet")
        kind, value = self.tokens[self.pos]
        self.pos += 1
        if kind == "number":
            return lambda ctx: (value, None)
        if value == "(":
            run = self.level(0)
            self.need(")")
            return run
        if kind == "op":
            raise ExprError(f'unexpected "{value}" in "{self.text}"')
        if self.next_op("("):
            return self.call(value)
        return (lambda ctx: (np.float64(np.pi), None)) if value == "pi" else (lambda ctx: ctx.get(value))

    def call(self, name):
        if name not in FUNCTIONS:
            raise ExprError(f"no function called {name}()")
        fn, fewest, most, _ = FUNCTIONS[name]
        args = []
        if not self.next_op(")"):
            args.append(self.level(0))
            while self.next_op(","):
                args.append(self.level(0))
            self.need(")")
        if not fewest <= len(args) <= most:
            raise ExprError(f"wrong number of values in {name}()")
        return lambda ctx: fn([a(ctx) for a in args], ctx.t)


@lru_cache(maxsize=2000)
def compile_expr(text):
    """Turns an expression into a function of a context. Raises ExprError on bad syntax."""
    try:
        run = Parser(text).parse()
    except RecursionError:
        raise ExprError("the expression has too many levels") from None

    def evaluate(ctx):
        with np.errstate(all="ignore"):
            return run(ctx)
    return evaluate


# ---- plot specs ----

class Item(NamedTuple):
    """One "expr as label [unit]". unit is None if it isn't given."""
    expr: str
    unit: str | None
    label: str


class Spec(NamedTuple):
    title: str
    ys: list
    x: Item


def outside(text, char):
    """Positions of a character that isn't inside parentheses."""
    depth, found = 0, []
    for i, c in enumerate(text):
        if c == "(":
            depth += 1
        elif c == ")":
            depth = max(depth - 1, 0)
        elif c == char and depth == 0:
            found.append(i)
    return found


def split_list(text):
    cuts = [-1, *outside(text, ","), len(text)]
    parts = [text[a + 1:b].strip() for a, b in zip(cuts, cuts[1:])]
    return [p for p in parts if p]


@lru_cache(maxsize=5000)
def parse_item(text):
    """Reads "expr as label [unit]". Label and unit are optional."""
    expr, unit, label = text.strip(), None, None
    if m := re.search(r"\s*\[([^\]]*)\]\s*\Z", expr):
        expr, unit = expr[:m.start()], m[1].strip()
    if m := re.search(r"\s+as\s+(.+)\Z", expr, re.IGNORECASE):
        expr, label = expr[:m.start()], m[1].strip()
    return Item(expr, unit, label or expr)


def parse_spec(text):
    """Reads a whole plot. x is time if there is no "vs"."""
    colons = outside(text, ":")
    title, body = (text[:colons[0]], text[colons[0] + 1:]) if colons else ("", text)
    ys, *xs = re.split(r"\s+vs\.?\s+", body, flags=re.IGNORECASE)
    if len(xs) > 1:
        raise ExprError('only one "vs" per plot')
    x = xs[0].strip() if xs else ""
    return Spec(title.strip(), [parse_item(y) for y in split_list(ys)], parse_item(x or "t"))


def names_in(text):
    """Names of the channels and functions an expression uses."""
    try:
        return [value for kind, value in tokenize(parse_item(text).expr) if kind == "name"]
    except ExprError:
        return []
