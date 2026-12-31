import copy
import unittest
import warnings

from backend import figure
from backend.layout import ApiError
from backend.server import Request

LINE = {"label": "a", "mark": "line", "color": "s1", "dash": [], "width": 1.75, "size": 4, "alpha": 1, "x": [0, 1, 2, 3], "y": [0, 5, None, 2]}
PANEL = {"label": "a (m)", "range": [0, 6], "plain": False, "bars": False, "legend": True, "series": [LINE], "bands": [], "shapes": [], "points": [], "limit": None}
PLOT = {"title": "A", "format": "png", "equal": False, "x": {"label": "time (s)", "range": [0, 3], "plain": False}, "uprights": [], "panels": [PANEL]}


def save(panel=None, **changes):
    plot = {**copy.deepcopy(PLOT), **changes}
    plot["panels"] = [{**p, **(panel or {})} for p in plot["panels"]]
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        return figure.post_figure(Request({}, {}, plot))


def size(png):
    return int.from_bytes(png.body[16:20]), int.from_bytes(png.body[20:24])


class Figure(unittest.TestCase):
    def test_formats(self):
        png, pdf = save(), save(format="pdf")
        self.assertEqual((png.body[:4], png.mime), (b"\x89PNG", "image/png"))
        self.assertEqual((pdf.body[:4], pdf.mime), (b"%PDF", "application/pdf"))
        self.assertEqual(size(png), (1920, 1440))

    def test_bad_requests(self):
        for changes in ({"format": "exe"}, {"panels": []}):
            with self.assertRaises(ApiError):
                save(**changes)

    def test_every_mark(self):
        save({"series": [{**LINE, "mark": "dots"}, {**LINE, "label": "b", "dash": [7, 4], "color": "text-2"}],
              "bands": [{"label": "band", "color": "s1", "x": [0, 1], "low": [0, None], "high": [2, 3]}],
              "points": [{"x": 1, "y": 5, "label": "up"}, {"x": 1.1, "y": 5, "label": "down"}, {"x": 9, "y": 9, "label": "outside"}],
              "limit": {"unit": "m", "y": 3, "label": "keep-out"}, "plain": True})
        save({"bars": True, "series": [{**LINE, "mark": "bars", "x": [0, 1, 2], "y": [3, 4]}]})
        shapes = [{"x": 1, "y": 2, "a": 2, "b": 1, "angle": 0.5, "label": "1σ", "color": "text-2"}, {"x": 0, "y": 0, "a": 0, "b": 0, "angle": 0, "label": "", "color": "text-2"},
                  {"x": 0, "y": 0, "label": "target", "color": "bad"}]
        save({"shapes": shapes}, equal=True)

    def test_names_are_no_formulas(self):
        save({"label": "$x", "series": [{**LINE, "label": "_a_$b$"}]}, title=r"$\nope$ 100 %")

    def test_room_around_the_plot(self):
        apart = [{"x": 0, "label": "ignition"}, {"x": 1.5, "label": "burnout"}]
        self.assertEqual(size(save(uprights=apart)), (1920, 1440))
        self.assertGreater(size(save(uprights=[*apart, {"x": 1.7, "label": "staging"}]))[1], 1440)
        self.assertGreater(size(save({"series": [{**LINE, "label": str(i)} for i in range(8)]}))[0], 1920)

    def test_close_marks_share_a_label(self):
        marks = [{"x": x, "label": label} for x, label in ((0, "a"), (1, "b"), (1.5, "a"), (9, "c"))]
        found = figure.merged(marks, lambda p, q: abs(p["x"] - q["x"]) < 2)
        self.assertEqual([label for _, label in found], ["a, b", "c"])


if __name__ == "__main__":
    unittest.main()
