import unittest

import numpy as np

from backend.expr import FUNCTIONS, ExprError, compile_expr, parse_item, parse_spec


class Context:
    """Two columns and a time."""

    def __init__(self):
        self.t = np.array([0.0, 1.0, 2.0, 4.0])
        self.columns = {"a": (np.array([1.0, 4.0, np.nan, 2.0]), "m"), "b": (np.array([3.0, 0.0, 1.0, -1.0]), "m"),
                        "angle": (np.array([0.0, 1.0, 2.0, 3.0]), "rad"), "k": (np.float64(5), None)}

    def get(self, name):
        if name not in self.columns:
            raise ExprError(f'no "{name}"')
        return self.columns[name]


def evaluate(text):
    return compile_expr(text)(Context())


class Values(unittest.TestCase):
    def check(self, text, expected, unit=None):
        v, u = evaluate(text)
        np.testing.assert_allclose(v, expected, rtol=1e-14, atol=1e-14)
        if unit is not None:
            self.assertEqual(u, unit)

    def test_precedence(self):
        self.check("1 + 2*3", 7)
        self.check("-2^2", -4)
        self.check("2^3^2", 512)
        self.check("2^-1", 0.5)
        self.check("(1 + 2)*3 >= 9", 1)
        self.check("6/3/2", 1)
        self.check("1e3 + .5 + 2.", 1002.5)

    def test_rows(self):
        self.check("a + b", [4, 4, np.nan, 1], "m")
        self.check("b > 0", [1, 0, 1, 0])
        self.check("min(b, 1)", [1, 0, 1, -1], "m")
        self.check("max(b, 1, 2)", [3, 2, 2, 2])
        self.check("norm(3, 4)", 5)
        self.check("asin(2)", np.pi / 2, "rad")

    def test_units(self):
        self.assertEqual(evaluate("a*b")[1], "")
        self.assertEqual(evaluate("a + 1")[1], "m")
        self.assertEqual(evaluate("a + angle")[1], "")
        self.assertEqual(evaluate("deg(angle)")[1], "deg")
        self.assertEqual(evaluate("ddt(a)")[1], "m/s")
        self.assertIsNone(evaluate("2*pi")[1])

    def test_whole_flight_ignores_nan(self):
        self.check("peak(a)", 4, "m")
        self.check("lowest(a)", 1, "m")
        self.check("first(a)", 1)
        self.check("last(a)", 2)
        self.check("mean(a)", 7 / 3)
        self.check("peak(a/0*0)", np.nan)

    def test_calculus(self):
        self.check("ddt(b)", [-3, -1, -1 / 3, -1])
        self.check("integral(b)", [0, 1.5, 2, 2])
        self.check("integral(2)", [0, 2, 4, 8])
        self.check("integral(a)", [0, 2.5, 2.5, 2.5])

    def test_at(self):
        self.check("at(b, a > 1)", 0, "m")
        self.check("at(angle, b < 0)", 3)
        self.check("at(a, b > 100)", np.nan)
        self.check("at(7, a > 1)", 7)

    def test_bad_numbers_dont_raise(self):
        self.check("(-8)^0.5", np.nan)
        self.check("0/0", np.nan)
        self.check("log(-1)", np.nan)

    def test_errors(self):
        for text, message in (("a +", "incomplete"), ("", "nothing to plot"), ("(a", 'missing ")"'), ("a b", 'unexpected "b"'),
                              ("a $ b", "can't read"), ("nope(a)", "no function called nope()"), ("norm()", "wrong number"),
                              ("atan2(a)", "wrong number"), ("missing", 'no "missing"'), ("a, b", 'unexpected ","'),
                              ("(" * 5000 + "a", "too many levels"), ("__import__(1)", "no function"), ("a.real", "can't read")):
            with self.subTest(text[:20]), self.assertRaises(ExprError) as e:
                evaluate(text)
            self.assertIn(message, str(e.exception))

    def test_every_function_has_help(self):
        self.assertTrue(all(f[3] for f in FUNCTIONS.values()))


class Specs(unittest.TestCase):
    def test_item(self):
        self.assertEqual(parse_item(" thrust/(m*9.81) as T/W [g] "), ("thrust/(m*9.81)", "g", "T/W"))
        self.assertEqual(parse_item("a"), ("a", None, "a"))
        self.assertEqual(parse_item("a []").unit, "")

    def test_spec(self):
        spec = parse_spec("Moments about z (roll): max(a, b) as top [N m], c vs norm(x, y)")
        self.assertEqual(spec.title, "Moments about z (roll)")
        self.assertEqual([y.expr for y in spec.ys], ["max(a, b)", "c"])
        self.assertEqual(spec.x.expr, "norm(x, y)")

    def test_defaults(self):
        spec = parse_spec("altitude")
        self.assertEqual((spec.title, spec.x.expr), ("", "t"))
        self.assertEqual(parse_spec("Title:").ys, [])

    def test_colon_in_parentheses(self):
        self.assertEqual(parse_spec("Roll (x: aft): a").title, "Roll (x: aft)")

    def test_two_vs(self):
        with self.assertRaises(ExprError):
            parse_spec("a vs b vs c")


if __name__ == "__main__":
    unittest.main()
