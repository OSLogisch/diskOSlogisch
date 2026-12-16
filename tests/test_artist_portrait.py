import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("portrait", Path(__file__).resolve().parents[1] / "tools/artist-portrait.py")
p = importlib.util.module_from_spec(spec)
spec.loader.exec_module(p)

class PortraitTest(unittest.TestCase):
    def test_source(self):
        sample = {"pages":[{"title":"File:Example.jpg","imageinfo":[{"thumburl":"https://upload.wikimedia.org/example.jpg","descriptionurl":"https://commons.wikimedia.org/wiki/File:Example.jpg","extmetadata":{"Artist":{"value":"<b>Author</b>"},"LicenseShortName":{"value":"CC BY 4.0"},"LicenseUrl":{"value":"https://creativecommons.org/licenses/by/4.0/"}}}]}]}
        with patch.object(p, "query", return_value=sample):
            url, credit = p.choose("File:Example.jpg")
            self.assertEqual(credit["author"], "Author")
            self.assertTrue(p.safe_url(url,"upload.wikimedia.org"))
        self.assertFalse(p.safe_url("https://upload.wikimedia.org.evil.test/a","upload.wikimedia.org"))
        self.assertFalse(p.safe_url("http://upload.wikimedia.org/a","upload.wikimedia.org"))
    def test_install(self):
        with tempfile.TemporaryDirectory() as d:
            data=b"\xff\xd8\xff"+bytes(128)
            dest=p.install(d,"Souly",data,{"author":"Example","license":"CC BY 4.0"})
            self.assertEqual(dest.read_bytes(),data)
            self.assertTrue(dest.with_suffix(".credit.json").exists())
            with self.assertRaises(FileExistsError):
                p.install(d,"Souly",data,{})
            for name in ("../Other","a/b","COM1","bad."):
                with self.assertRaises(ValueError):
                    p.install(d,name,data,{})
            with self.assertRaises(ValueError):
                p.install(d,"Other",b"not an image",{})
if __name__=="__main__":
    unittest.main()
