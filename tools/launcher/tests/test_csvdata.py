import os
import tempfile
import unittest
from pathlib import Path

import numpy as np

from backend import csvdata


class Csv(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "r.csv"
        self.cache = Path(folder.name) / "r.csv.npy"

    def write(self, text, mode="w"):
        with open(self.path, mode) as f:
            f.write(text)

    def rows(self, **options):
        return csvdata.read(self.path, **options).data.T.tolist()

    def test_grows(self):
        self.write("t,a\n1,2\n3,")
        first = csvdata.read(self.path)
        self.assertEqual((first.names, first.data.T.tolist()), (["t", "a"], [[1, 2]]))
        self.assertEqual(csvdata.read(self.path).version, first.version)
        self.write("4\n5,6\n", "a")
        second = csvdata.read(self.path)
        self.assertEqual(second.data.T.tolist(), [[1, 2], [3, 4], [5, 6]])
        self.assertNotEqual(second.version, first.version)
        self.assertEqual(first.data.T.tolist(), [[1, 2]])

    def test_many_small_steps(self):
        self.write("t,a\n")
        for i in range(300):
            self.write(f"{i},{i * 2}\n", "a")
            table = csvdata.read(self.path)
        np.testing.assert_array_equal(table.data, [np.arange(300), 2 * np.arange(300)])

    def test_no_rows_yet(self):
        self.write("t,")
        self.assertEqual(csvdata.read(self.path).rows, 0)
        self.write("a\n", "a")
        self.assertEqual(csvdata.read(self.path).names, ["t", "a"])

    def test_starts_over(self):
        self.write("t,a\n1,2\n3,4\n")
        self.rows()
        self.write("t,a\n9,9\n")
        self.assertEqual(self.rows(), [[9, 9]])
        self.write("t,b,c\n7,8,9\n7,8,9\n7,8,9\n7,8,9\n")  # longer than before, but another file
        self.assertEqual(self.rows(), [[7, 8, 9]] * 4)
        self.assertEqual(csvdata.read(self.path).names, ["t", "b", "c"])

    def test_bad_lines(self):
        self.write("t,a\n1,2\n3\n4,\n5,nan\n6,x\n7,8,9\n8,inf\n")
        np.testing.assert_array_equal(self.rows(), [[1, 2], [4, np.nan], [5, np.nan], [8, np.inf]])

    def test_cache(self):
        self.write("t,a\n1,2\n3,4\n")
        self.rows()
        self.assertFalse(self.cache.exists())
        self.assertEqual(self.rows(finished=True), [[1, 2], [3, 4]])
        np.save(self.cache, np.array([[1.0], [5.0]]))  # shows that the cache is what is read
        csvdata._files.clear()
        self.assertEqual(self.rows(finished=True), [[1, 5]])
        self.write("t,a\n8,8\n")
        os.utime(self.path, ns=(2 * 10**18, 2 * 10**18))
        self.assertEqual(self.rows(finished=True), [[8, 8]])

    def test_broken_cache(self):
        self.write("t,a\n1,2\n")
        self.cache.write_bytes(b"nonsense")
        self.assertEqual(self.rows(finished=True), [[1, 2]])

    def test_missing(self):
        with self.assertRaises(OSError):
            csvdata.read(self.path)


if __name__ == "__main__":
    unittest.main()
