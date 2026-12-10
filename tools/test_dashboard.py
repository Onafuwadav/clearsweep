# Host tests: dashboard/index.html is one self-contained page that works offline.
import os
import re
import unittest

PAGE = os.path.join(os.path.dirname(__file__), "..", "dashboard", "index.html")


class TestDashboard(unittest.TestCase):
    def setUp(self):
        with open(PAGE, encoding="utf-8") as f:
            self.text = f.read()

    def test_self_contained(self):
        # No external script, style sheet, font, image or link of any kind.
        self.assertNotIn("://", self.text)
        self.assertIsNone(re.search(r"\b(src|href)\s*=", self.text))
        self.assertNotIn("<link", self.text)
        self.assertNotIn("@import", self.text)
        self.assertNotIn("url(", self.text)

    def test_uses_only_httpd_endpoints(self):
        # Every request the page makes goes to one of httpd's own paths.
        paths = set(re.findall(r"""(?:fetch|EventSource)\(\s*["']([^"']+)["']""", self.text))
        self.assertEqual(paths, {"/status", "/stream", "/autofocus"})

    def test_fits_httpd_page_limit(self):
        # httpd refuses a page of PAGE_MAX - 1 bytes or more; PAGE_MAX is OUT_MAX - 512.
        src = os.path.join(os.path.dirname(__file__), "..", "src", "httpd", "httpd.c")
        with open(src, encoding="utf-8") as f:
            c = f.read()
        out_max = int(re.search(r"#define OUT_MAX\s+(\d+)", c).group(1))
        self.assertIsNotNone(re.search(r"#define PAGE_MAX\s+\(OUT_MAX - 512\)", c))
        self.assertLess(len(self.text.encode("utf-8")), out_max - 512 - 1)


if __name__ == "__main__":
    unittest.main()
