"""Reads the sim's CSVs, also while they are being written. Finished runs get a .csv.npy cache that opens instantly.

Flights of a batch only keep that cache and a .csv.header with the column names, see pack().
"""

import csv
import io
import itertools
import os
from collections import OrderedDict
from pathlib import Path
from threading import Lock, RLock, get_ident
from typing import NamedTuple

import numpy as np

BLOCK = 4 << 20             # bytes of text parsed at a time, small so other requests get their turn
MEMORY_LIMIT = 1 << 30      # bytes of parsed data kept in memory
FILES_LIMIT = 5000          # files kept open, cached ones take almost no memory
CHECK_LINES = 5000          # lines compared at a time by same_numbers
TAIL = 200                  # bytes compared to notice that a file was replaced
CACHE_SUFFIX = ".npy"
HEADER_SUFFIX = ".header"    # there instead of the CSV once it is packed
PACKED = "packed"

_versions = itertools.count(1)


class Stopped(Exception):
    """Raised by a check function to give up on a long read."""


def no_check():
    pass


class Table(NamedTuple):
    """The rows read so far. data has one line per column, so a column is contiguous. version changes with the data."""
    names: list
    data: np.ndarray
    version: int

    @property
    def rows(self):
        return self.data.shape[1]


def parse_rows(text, width):
    """Parses complete CSV lines into rows x width. Lines with a wrong number of values are skipped, blanks are nan."""
    if not text.strip():
        return np.empty((0, width))
    try:
        rows = np.loadtxt(io.BytesIO(text), delimiter=",", comments=None, ndmin=2)
        if rows.shape[1] == width:
            return rows
    except ValueError:
        pass
    rows = []
    for line in text.split(b"\n"):
        cells = line.split(b",")
        if len(cells) == width:
            try:
                rows.append([float(c) if c.strip() else np.nan for c in cells])
            except ValueError:
                pass
    return np.array(rows).reshape(-1, width)


class CsvFile:
    """One CSV. read() only parses what was added since the last call."""

    def __init__(self, path, check=no_check):
        self.path = Path(path)
        self.check = check
        self.cache = self.path.with_name(self.path.name + CACHE_SUFFIX)
        self.header = self.path.with_name(self.path.name + HEADER_SUFFIX)
        self.lock = Lock()
        self.can_save = True
        self.reset()

    def reset(self):
        self.stamp = None
        self.names = []
        self.offset = 0         # up to where the text is parsed
        self.tail = b""         # the text just before offset
        self.rows = 0
        self.mapped = False     # data is the cache file, not memory
        self.data = np.empty((0, 0))
        self.version = next(_versions)

    @property
    def memory(self):
        return 0 if self.mapped else self.data.nbytes

    def read(self, finished=False):
        """Returns the Table with all complete rows. finished means nothing writes to the file anymore."""
        with self.lock:
            try:
                self.read_csv(finished)
            except FileNotFoundError:
                self.open_packed()
            return Table(self.names, self.data[:, :self.rows], self.version)

    def read_csv(self, finished):
        stat = self.path.stat()
        stamp = (stat.st_ino, stat.st_size, stat.st_mtime_ns)
        if stamp != self.stamp:
            if self.mapped or stat.st_size < self.offset:
                self.reset()
            if not (finished and not self.offset and self.open_cache(stat)):
                self.parse_new(stat.st_size)
            self.stamp = stamp
        if finished and self.rows and not self.mapped and self.can_save:
            self.save_cache()

    def open_packed(self):
        if self.stamp == PACKED:
            return
        self.reset()
        self.names = self.header.read_text(encoding="utf-8").split(",")
        if not self.map_cache():
            raise OSError(f"can't read {self.cache}")
        self.stamp = PACKED

    def parse_new(self, size):
        with open(self.path, "rb") as f:
            if self.offset:
                f.seek(self.offset - len(self.tail))
                if f.read(len(self.tail)) != self.tail:
                    self.reset()
            if not self.names and not self.read_header(f):
                return
            f.seek(self.offset)
            rest = b""
            while block := f.read(BLOCK):
                self.check()
                block = rest + block
                end = block.rfind(b"\n") + 1  # the last line may be half written
                rest = block[end:]
                if end:
                    self.append(parse_rows(block[:end], len(self.names)), size)
                    self.offset += end
                    self.tail = block[max(end - TAIL, 0):end]

    def read_header(self, f):
        f.seek(0)
        line = f.readline()
        if not line.endswith(b"\n"):
            return False
        self.names = [n.strip() for n in line.decode("utf-8", "replace").split(",")]
        self.offset, self.tail = len(line), line[-TAIL:]
        self.data = np.empty((len(self.names), 0))
        return True

    def append(self, rows, size):
        if not len(rows):
            return
        needed = self.rows + len(rows)
        if needed > self.data.shape[1]:
            # leave room to grow. earlier Tables keep the old array
            data = np.empty((len(self.names), needed if self.rows == 0 and size <= BLOCK else needed + needed // 2))
            data[:, :self.rows] = self.data[:, :self.rows]
            self.data = data
        self.data[:, self.rows:needed] = rows.T
        self.rows = needed
        self.version = next(_versions)

    def open_cache(self, stat):
        """Uses the cache file if it is newer than the CSV."""
        try:
            if self.cache.stat().st_mtime_ns < stat.st_mtime_ns:
                return False
            with open(self.path, "rb") as f:
                return self.read_header(f) and self.map_cache()
        except OSError:
            return False

    def map_cache(self):
        try:
            data = np.load(self.cache, mmap_mode="r")
        except (OSError, ValueError, EOFError):
            return False
        if data.ndim != 2 or len(data) != len(self.names) or data.dtype != np.float64:
            return False
        self.data, self.rows, self.mapped = data, data.shape[1], True
        return True

    def save_cache(self):
        tmp = self.cache.with_name(f".{self.cache.name}.{get_ident()}.tmp")
        try:
            with open(tmp, "wb") as f:
                np.save(f, self.data[:, :self.rows])
            os.replace(tmp, self.cache)
            self.map_cache()
        except OSError:  # a full or read only disk, works without
            tmp.unlink(missing_ok=True)
            self.can_save = False


_files = OrderedDict()  # path: CsvFile, least recently used first
_files_lock = RLock()


def read(path, finished=False):
    """Returns the Table of a CSV, from memory as far as possible. Raises OSError if there is no such file."""
    key = str(path)
    with _files_lock:
        file = _files.pop(key, None) or CsvFile(path)
        _files[key] = file
    try:
        table = file.read(finished)
    except OSError:
        with _files_lock:
            _files.pop(key, None)
        raise
    with _files_lock:
        used = sum(f.memory for f in _files.values()) if not file.mapped else 0
        while len(_files) > 1 and (used > MEMORY_LIMIT or len(_files) > FILES_LIMIT):
            used -= _files.popitem(last=False)[1].memory
    return table


def read_once(path, check=no_check):
    """The Table of a finished CSV that is about to be deleted, so nothing is cached. None if a part of it can't be read.

    check is called between blocks and can raise Stopped.
    """
    with open(path, "rb") as f:
        names = [n.strip() for n in f.readline().decode("utf-8", "replace").split(",")]
        parts, rest = [np.empty((0, len(names)))], b""
        while block := f.read(BLOCK):
            check()
            block = rest + block
            end = block.rfind(b"\n") + 1
            rows = parse_rows(block[:end], len(names))
            if len(rows) != block.count(b"\n"):
                return None
            parts.append(rows)
            rest = block[end:]
    if rest:
        return None
    return Table(names, np.ascontiguousarray(np.concatenate(parts).T), 0)


# ---- without the CSV ----

def same_numbers(text, table, check=no_check):
    """True if the table holds every number of the CSV text. Reads the text in another way than parse_rows."""
    header, _, body = text.partition(b"\n")
    if [n.strip() for n in header.decode("utf-8", "replace").split(",")] != table.names or not body.endswith(b"\n"):
        return False
    lines = body[:-1].split(b"\n")
    if len(lines) != table.rows:
        return False
    try:
        for i in range(0, len(lines), CHECK_LINES):
            check()
            rows = [list(map(float, line.split(b","))) for line in lines[i:i + CHECK_LINES]]
            if not np.array_equal(np.array(rows).T, table.data[:, i:i + CHECK_LINES], equal_nan=True):
                return False
    except ValueError:
        return False
    return True


def pack(path, check=no_check):
    """Deletes a finished CSV once its cache holds the same numbers. Returns False if the CSV had to stay."""
    file = CsvFile(path, check)
    table = file.read(finished=True)
    if not file.mapped or not same_numbers(file.path.read_bytes(), table, check):
        return False
    tmp = file.header.with_name(f".{file.header.name}.{get_ident()}.tmp")
    tmp.write_text(",".join(table.names), encoding="utf-8")
    os.replace(tmp, file.header)
    file.path.unlink()
    return True


def csv_bytes(path):
    """The CSV as the sim wrote it, or made again from the cache with the same numbers."""
    try:
        return Path(path).read_bytes()
    except FileNotFoundError:
        table, text = read(path, finished=True), io.StringIO()
        writer = csv.writer(text, lineterminator="\n")
        writer.writerow(table.names)
        writer.writerows(table.data.T.tolist())
        return text.getvalue().encode()


def has_data(path):
    """True if there is a CSV that isn't empty, or what is left of a packed one."""
    path = Path(path)
    try:
        return path.stat().st_size > 0
    except OSError:
        return path.with_name(path.name + HEADER_SUFFIX).exists()


def list_rockets(folder):
    """Names of the rockets with a CSV in the folder, packed or not."""
    names = (f.name.removesuffix(HEADER_SUFFIX) for f in Path(folder).iterdir() if not f.name.startswith("."))
    return sorted({n.removesuffix(".csv") for n in names if n.endswith(".csv")})
