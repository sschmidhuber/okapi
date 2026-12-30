import unittest
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import urlsplit

ROOT = Path(__file__).resolve().parents[1]
WEBSITE = ROOT / "website"


class PageParser(HTMLParser):
    def __init__(self):
        super().__init__()
        self.assets = []
        self.buttons = []
        self.fragments = []
        self.headings = []
        self.ids = []
        self.images = []
        self.meta = []
        self.references = []
        self.scripts = []

    def handle_starttag(self, tag, attrs):
        attributes = dict(attrs)
        if "id" in attributes:
            self.ids.append(attributes["id"])

        for attribute in ("href", "src"):
            value = attributes.get(attribute)
            if not value:
                continue
            parsed = urlsplit(value)
            if value.startswith("#") and len(value) > 1:
                self.fragments.append(value[1:])
            elif not parsed.scheme and not parsed.netloc and parsed.path:
                self.references.append(parsed.path)

        if tag == "img":
            self.images.append(attributes)
            self.assets.append(attributes.get("src", ""))
        elif tag == "script":
            self.scripts.append(attributes)
            if "src" in attributes:
                self.assets.append(attributes["src"])
        elif tag == "button":
            self.buttons.append(attributes)
        elif tag == "h1":
            self.headings.append(attributes)
        elif tag == "meta":
            self.meta.append(attributes)


class WebsiteTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.parser = PageParser()
        cls.parser.feed((WEBSITE / "index.html").read_text(encoding="utf-8"))

    def test_ids_are_unique(self):
        self.assertEqual(len(self.parser.ids), len(set(self.parser.ids)))

    def test_local_references_exist(self):
        for reference in self.parser.references:
            with self.subTest(reference=reference):
                self.assertTrue((WEBSITE / reference).is_file())

    def test_fragments_exist(self):
        for fragment in self.parser.fragments:
            with self.subTest(fragment=fragment):
                self.assertIn(fragment, self.parser.ids)

    def test_images_have_alt_text_and_dimensions(self):
        for image in self.parser.images:
            with self.subTest(image=image.get("src")):
                self.assertIn("alt", image)
                self.assertIn("width", image)
                self.assertIn("height", image)

    def test_buttons_have_accessible_names(self):
        for button in self.parser.buttons:
            with self.subTest(button=button):
                self.assertTrue(button.get("aria-label"))

    def test_copy_and_navigation_targets_exist(self):
        targets = [button.get("data-copy-target") for button in self.parser.buttons]
        targets.extend(button.get("aria-controls") for button in self.parser.buttons)
        for target in filter(None, targets):
            with self.subTest(target=target):
                self.assertIn(target, self.parser.ids)

    def test_page_has_one_main_heading(self):
        self.assertEqual(len(self.parser.headings), 1)

    def test_description_is_present(self):
        descriptions = [
            meta.get("content", "")
            for meta in self.parser.meta
            if meta.get("name") == "description"
        ]
        self.assertEqual(len(descriptions), 1)
        self.assertTrue(descriptions[0])

    def test_scripts_are_local_and_deferred(self):
        self.assertTrue(self.parser.scripts)
        for script in self.parser.scripts:
            with self.subTest(script=script):
                self.assertIn("defer", script)
        for asset in self.parser.assets:
            with self.subTest(asset=asset):
                parsed = urlsplit(asset)
                self.assertFalse(parsed.scheme)
                self.assertFalse(parsed.netloc)


if __name__ == "__main__":
    unittest.main()
