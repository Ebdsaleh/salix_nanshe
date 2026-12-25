"""Fail-closed checks for the Windows evidence parser, runnable on either platform."""

import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

import eridu


class Inventory(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.report = Path(self.folder.name) / "ctest.xml"
        self.suite = ET.Element("testsuite")
        for name in sorted(eridu.TESTS):
            ET.SubElement(self.suite, "testcase", name=name, status="run")

    def parse(self):
        ET.ElementTree(self.suite).write(self.report)
        eridu.validate(self.report)

    def test_complete(self):
        self.assertEqual(11, len(self.suite))
        self.parse()

    def test_missing(self):
        self.suite.remove(self.suite[-1])
        self.assertRaises(RuntimeError, self.parse)

    def test_duplicate(self):
        self.suite[-1].set("name", self.suite[0].get("name"))
        self.assertRaises(RuntimeError, self.parse)

    def test_disabled(self):
        self.suite[0].set("status", "notrun")
        self.assertRaises(RuntimeError, self.parse)

    def test_broken(self):
        for state in ("skipped", "error", "failure"):
            with self.subTest(state=state):
                marker = ET.SubElement(self.suite[0], state)
                self.assertRaises(RuntimeError, self.parse)
                self.suite[0].remove(marker)


if __name__ == "__main__":
    unittest.main()
