"""The columns of the sim's CSVs, and which of them a rocket exports (export_columns in rocket.yaml)."""

import functools
import re

from . import layout
from .layout import read_json

NOT_EXPORTED = "Separation"  # group of plots.json's columns that the launcher computes
SUFFIXES = ("xyz", "wxyz", "01234567")
FIN = re.compile(r"delta(?:_cmd)?(\d)")


def short_name(names):
    """What the sim calls these columns together, such as r for rx, ry and rz. None if they are no vector."""
    base = names[0][:-1]
    is_vector = len(names) > 1 and any(names == [base + s for s in suffixes] for suffixes in SUFFIXES)
    return base.removesuffix("_") if is_vector else None


@functools.cache
def catalog():
    """[{name, group, help, columns}] of everything the sim can export, in the order of plots.json. A vector is one entry."""
    found = []
    for group, entries in read_json(layout.DEFINITIONS / "plots.json")["columns"].items():
        for text, about in entries.items() if group != NOT_EXPORTED else ():
            names = text.split()
            short = short_name(names)
            found += [{"name": name, "group": group, "help": about, "columns": columns}
                      for name, columns in ([(short, names)] if short else [(n, [n]) for n in names])]
    return found


@functools.cache
def lookup():
    """{name that export_columns can have: its CSV columns}"""
    return {c: [c] for entry in catalog() for c in entry["columns"]} | {entry["name"]: entry["columns"] for entry in catalog()}


@functools.cache
def every_column():
    return frozenset(c for entry in catalog() for c in entry["columns"])


def is_fin(column):
    return FIN.fullmatch(column) is not None


def is_list(names):
    return isinstance(names, list) and all(isinstance(n, str) for n in names)


def unknown(names):
    return [n for n in names if n not in lookup()]


def available(rocket):
    """The CSV columns the sim has for this rocket. There are only as many fin columns as fins."""
    stages = rocket.get("stage") if isinstance(rocket.get("stage"), list) else []
    fins = [s["fins"].get("count") for s in stages if isinstance(s, dict) and isinstance(s.get("fins"), dict)]
    count = max((n for n in fins if isinstance(n, int)), default=0)
    return {c for c in every_column() if not is_fin(c) or int(c[-1]) < count}


def exported(rocket, names=None):
    """The CSV columns a run of this rocket writes. names replaces the rocket's own export_columns."""
    names = names or rocket.get("export_columns")
    have = available(rocket)
    return have & {c for n in for_rocket(names, rocket) for c in lookup().get(n, ())} if names and is_list(names) else have


def for_rocket(names, rocket):
    """The names a run is started with: always with the time, and without fins the rocket doesn't have."""
    have = available(rocket)
    return list(dict.fromkeys(["t", *(n for n in names if n not in lookup() or have.intersection(lookup()[n]))]))
