"""Changes values in a YAML file and leaves every other character as it is.

ruamel.yaml finds where each value is in the text, the edits replace only those places.
"""

import json
import math
import re

from ruamel.yaml import YAML
from ruamel.yaml.error import YAMLError
from ruamel.yaml.nodes import MappingNode, ScalarNode, SequenceNode

# what the sim's parser (fkYAML) takes for a number, anything else is text to it
INTEGER = re.compile(r"[-+]?(0|[1-9]\d*)|0o[0-7]+|0x[\da-fA-F]+")
FLOAT = re.compile(r"[-+]?(\.\d+|\d+(\.\d*)?)([eE][-+]?\d+)?")
CONSTANTS = {"": None, "~": None, "null": None, "Null": None, "NULL": None,
             "true": True, "True": True, "TRUE": True, "false": False, "False": False, "FALSE": False,
             ".inf": math.inf, "+.inf": math.inf, "-.inf": -math.inf, ".nan": math.nan}
PLAIN = re.compile(r"[A-Za-z_./][\w./+-]*( [\w./+-]+)*")


def read_scalar(text):
    """The value of an unquoted scalar, as the sim reads it."""
    if text in CONSTANTS:
        return CONSTANTS[text]
    if INTEGER.fullmatch(text):
        value = int(text, 0)
        return value if abs(value) < 2**63 else text
    if FLOAT.fullmatch(text) and not re.match(r"[-+]?0\d", text):
        value = float(text)
        return value if math.isfinite(value) else text
    return text


def write_scalar(value, old=""):
    """Text for a value. old is the text it replaces, its quotes and number style are kept."""
    if value is None:
        return "null"
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, str):
        if old.startswith("'") and not re.search(r"['\\\n]", value):
            return f"'{value}'"
        if not old.startswith('"') and PLAIN.fullmatch(value) and read_scalar(value) == value:
            return value
        return json.dumps(value, ensure_ascii=False)
    if not math.isfinite(value):
        return ".nan" if math.isnan(value) else ".inf" if value > 0 else "-.inf"
    if isinstance(value, float) or abs(value) >= 2**63 or (re.search(r"[.eE]", old) and not old.startswith("0x")):
        return repr(float(value))
    return str(int(value))


def same(a, b):
    """True if two values are equal. 1 and 1.0 are, 1 and true are not."""
    if isinstance(a, dict) and isinstance(b, dict):
        return a.keys() == b.keys() and all(same(a[k], b[k]) for k in a)
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(map(same, a, b))
    if isinstance(a, float) and not math.isfinite(a) and b is None:
        return True  # JSON has no inf, so the page sends null back
    if is_number(a) and is_number(b):
        return float(a) == float(b) or a != a and b != b
    return type(a) is type(b) and a == b


def is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def inline(value, old=""):
    """A value on one line, lists as [a, b]."""
    if isinstance(value, list):
        return "[" + ", ".join(inline(v) for v in value) + "]"
    if isinstance(value, dict):
        return "{" + ", ".join(f"{write_scalar(k)}: {inline(v)}" for k, v in value.items()) + "}"
    return write_scalar(value, old)


def is_block(value):
    """True for values that go on their own lines: filled mappings and lists of them."""
    return bool(value) and (isinstance(value, dict) or isinstance(value, list) and all(isinstance(v, dict) and v for v in value))


def block(value, indent=0):
    """Lines of a filled mapping or a list of them."""
    pad, lines = " " * indent, []
    if isinstance(value, list):
        for item in value:
            first, *rest = block(item, indent + 2)
            lines += [f"{pad}- {first.lstrip()}", *rest]
        return lines
    for key, v in value.items():
        if is_block(v):
            lines += [f"{pad}{write_scalar(key)}:", *block(v, indent + 2)]
        else:
            lines.append(f"{pad}{write_scalar(key)}: {inline(v)}")
    return lines


def dump(value):
    """A new YAML file."""
    return "\n".join(block(value)) + "\n" if value else "{}\n"


def plain(node):
    """A node as dicts, lists and values."""
    if isinstance(node, MappingNode):
        return {k.value: plain(v) for k, v in node.value}
    if isinstance(node, SequenceNode):
        return [plain(v) for v in node.value]
    if node is None:
        return None
    return node.value if node.style else read_scalar(node.value)


def is_block_node(node):
    return not isinstance(node, ScalarNode) and not node.flow_style and bool(node.value)


def match_items(old, new):
    """For every new list item the index of the old one it comes from, or None."""
    def label(item):
        return next((str(item[k]) for k in ("name", "id") if item.get(k) is not None), None)

    before, after = [label(i) for i in old], [label(i) for i in new]
    unique = {l for l in before if l is not None and before.count(l) == after.count(l) == 1}
    found = [before.index(l) if l in unique else None for l in after]
    for i in range(min(len(old), len(new))):
        if found[i] is None and i not in found:
            found[i] = i
    return found


class Document:
    """A parsed YAML text. data is its content, edit() returns the text with new content."""

    def __init__(self, text):
        self.text = text
        self.newline = "\r\n" if "\r\n" in text else "\n"
        try:
            self.root = YAML(typ="safe", pure=True).compose(text)
        except YAMLError as e:
            mark = getattr(e, "problem_mark", None)
            where = f"line {mark.line + 1}: " if mark else ""
            raise ValueError(where + (getattr(e, "problem", None) or str(e).splitlines()[0])) from None
        self._check_twice(self.root)
        self.data = plain(self.root)

    def _check_twice(self, node):
        if isinstance(node, ScalarNode) or node is None:
            return
        if isinstance(node, MappingNode):
            seen = set()
            for key, value in node.value:
                if not isinstance(key, ScalarNode):
                    raise ValueError(f"line {key.start_mark.line + 1}: keys have to be plain text")
                if key.value in seen:
                    raise ValueError(f'line {key.start_mark.line + 1}: "{key.value}" is there twice')
                seen.add(key.value)
                self._check_twice(value)
        else:
            for value in node.value:
                self._check_twice(value)

    def edit(self, new):
        """The text with its content changed to new. Only the places that differ change."""
        if same(self.data, new):
            return self.text
        if not isinstance(self.root, MappingNode) or not is_block_node(self.root) or not new:
            comments = self.text if self.root is None else ""
            return comments + ("\n" if comments and not comments.endswith("\n") else "") + dump(new)
        edits = []
        self._mapping(self.root, new, edits)
        text = self._apply(0, len(self.text), edits)
        if not same(Document(text).data, new):
            raise ValueError("the change could not be written, edit the file by hand (does it use anchors?)")
        return text

    # places in the text

    def _line_start(self, i):
        return self.text.rfind("\n", 0, i) + 1

    def _line_end(self, i):
        """Where the line's text ends, before the line break."""
        end = self.text.find("\n", i)
        end = len(self.text) if end < 0 else end
        return end - 1 if self.text[end - 1:end] == "\r" else end

    def _next_line(self, i):
        end = self.text.find("\n", i)
        return len(self.text) if end < 0 else end + 1

    def _colon(self, key):
        return self.text.index(":", key.end_mark.index) + 1

    def _end(self, key, node):
        """Where a value ends. key is only needed for an empty one."""
        if is_block_node(node):
            last = node.value[-1]
            return self._end(*last) if isinstance(node, MappingNode) else self._end(None, last)
        if isinstance(node, ScalarNode) and node.start_mark.index == node.end_mark.index:
            return self._colon(key) if key else node.start_mark.index
        end = node.end_mark.index
        return len(self.text[:end].rstrip()) if isinstance(node, ScalarNode) and node.style in ("|", ">") else end

    # edits, each is (start, end, text)

    def _apply(self, start, end, edits):
        out = []
        for a, b, text in sorted(edits, key=lambda e: e[:2]):
            out += [self.text[start:a], text]
            start = b
        return "".join(out) + self.text[start:end]

    def _lines(self, lines):
        return self.newline.join(lines)

    def _value(self, key, node, new, edits):
        """Changes one value. key is None for list items and inside [] and {}."""
        old = plain(node)
        if same(old, new):
            return
        if isinstance(node, MappingNode) and is_block_node(node) and isinstance(new, dict) and new:
            self._mapping(node, new, edits)
        elif is_block_node(node) and is_block(old) and is_block(new) and isinstance(new, list):
            self._items(node, new, edits)
        elif isinstance(old, dict) and old and isinstance(new, dict) and old.keys() == new.keys():
            for k, v in node.value:
                self._value(None, v, new[k.value], edits)
        elif isinstance(old, list) and isinstance(new, list) and len(old) == len(new):
            for item, v in zip(node.value, new):
                self._value(None, item, v, edits)
        elif key is None or not (is_block_node(node) or is_block(new) and not node.value or self._end(key, node) == self._colon(key)):
            start, end = node.start_mark.index, self._end(key, node)
            edits.append((start, end, inline(new, self.text[start:end])))
        else:
            text = self.newline + self._lines(block(new, key.start_mark.column + 2)) if is_block(new) else " " + inline(new)
            edits.append((self._colon(key), self._end(key, node), text))

    def _mapping(self, node, new, edits):
        kept = [(k, v) for k, v in node.value if k.value in new]
        first, column = node.value[0][0], node.start_mark.column
        if not kept:
            edits.append((first.start_mark.index, self._end(None, node), self._lines(block(new, column)).lstrip()))
            return

        # a removed first key can share its line with the dash of a list item, the next one moves up then
        after_dash = self.text[self._line_start(first.start_mark.index):first.start_mark.index].strip() != ""
        moved_to = kept[0][0].start_mark.index if after_dash and first.value not in new else 0
        if moved_to:
            edits.append((first.start_mark.index, moved_to, ""))
        for key, value in node.value:
            if key.value in new:
                self._value(key, value, new[key.value], edits)
            elif key.start_mark.index >= moved_to:
                edits.append((self._line_start(key.start_mark.index), self._next_line(self._end(key, value)), ""))

        # new values go below the last simple one, new blocks at the end
        have = {k.value for k, _ in node.value}
        added = {k: v for k, v in new.items() if k not in have}
        simple = [pair for pair in kept if not is_block_node(pair[1])] or kept
        for after, part in ((simple[-1], {k: v for k, v in added.items() if not is_block(v)}),
                            (kept[-1], {k: v for k, v in added.items() if is_block(v)})):
            if part:
                at = self._line_end(self._end(*after))
                edits.append((at, at, self.newline + self._lines(block(part, column))))

    def _items(self, node, new, edits):
        """Changes, adds, removes and reorders the items of a list of mappings."""
        dash, keys = node.start_mark.column, node.value[0].start_mark.column
        starts, ends = self._item_spans(node, dash)
        found = match_items(plain(node), new)
        gaps = [self.text[a:b] for a, b in zip(ends, starts[1:])]  # line breaks and empty lines between items
        chunks = []
        for item, old in zip(new, found):
            if old is None:
                lines = block(item, keys)
                chunks.append(" " * dash + "-" + " " * (keys - dash - 1) + self._lines(lines).lstrip())
            else:
                inner = []
                self._value(None, node.value[old], item, inner)
                chunks.append(self._apply(starts[old], ends[old], inner))

        text = chunks[0]
        for before, old, chunk in zip(found, found[1:], chunks[1:]):
            follows = old is not None and before == old - 1
            text += (gaps[old - 1] if follows or old else gaps[0] if gaps else self.newline) + chunk
        edits.append((starts[0], ends[-1], text))

    def _item_spans(self, node, dash):
        """Start and end of every item with its comments: those above its dash, and deeper ones below it."""
        starts, ends = [self._line_start(node.start_mark.index)], []
        for i, item in enumerate(node.value):
            last = i == len(node.value) - 1
            end = self._line_end(self._end(None, item))
            pos, start = self._next_line(end), None
            while pos < len(self.text):
                line = self.text[pos:self._line_end(pos)]
                body = line.lstrip()
                if body.startswith("#") and len(line) - len(body) > dash:
                    end, start = self._line_end(pos), None
                elif body.startswith("#") and start is None:
                    start = pos
                elif body and not body.startswith("#"):
                    start = pos if start is None else start
                    break
                pos = self._next_line(pos)
            ends.append(end)
            if not last:
                starts.append(start)
        return starts, ends
