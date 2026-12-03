"""The package skeleton: the extension's version against the package's and pyproject.toml's, the module error, and
the headers get_include() points at."""
import os
import re
import unittest

import logical
from logical import _logical

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, os.pardir)


class TestVersion(unittest.TestCase):
    def test_extension_matches_package(self):
        self.assertEqual(_logical.version(), logical.__version__)

    def test_calendar_version(self):
        self.assertRegex(logical.__version__, r"^20[0-9]{2}\.(1[0-2]|[1-9])\.(0|[1-9][0-9]*)$")

    def test_matches_pyproject(self):
        path = os.path.join(ROOT, "pyproject.toml")
        if not os.path.exists(path):
            self.skipTest("not run from a source tree")
        with open(path, encoding="utf-8") as f:
            found = re.search(r'^version = "([^"]+)"', f.read(), re.MULTILINE)
        self.assertIsNotNone(found)
        self.assertEqual(found.group(1), logical.__version__)

    def test_version_takes_no_argument(self):
        with self.assertRaises(TypeError):
            _logical.version(1)


class TestError(unittest.TestCase):
    def test_error_is_an_exception(self):
        self.assertTrue(issubclass(logical.error, Exception))
        self.assertIs(logical.error, _logical.error)
        self.assertEqual(logical.error.__module__ + "." + logical.error.__name__, "logical.error")


class TestGetInclude(unittest.TestCase):
    def test_headers_are_there(self):
        include = logical.get_include()
        self.assertTrue(os.path.isabs(include))
        for header in ("logical.hpp", os.path.join("core", "bitset.hpp"), os.path.join("core", "random.hpp"),
                       os.path.join("core", "freeze.hpp")):
            self.assertTrue(os.path.isfile(os.path.join(include, "logical", header)), header)

    def test_public_names(self):
        self.assertEqual(sorted(logical.__all__), ["__version__", "error", "get_include"])
        for name in logical.__all__:
            self.assertTrue(hasattr(logical, name), name)


if __name__ == "__main__":
    unittest.main()
