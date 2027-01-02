import ast
import unittest
from pathlib import Path


class WindowsManagerSourceTests(unittest.TestCase):
    def test_app_is_valid_python(self):
        source = Path(__file__).with_name("app.py").read_text(encoding="utf-8")
        ast.parse(source)

    def test_manager_uses_existing_hub_api(self):
        source = Path(__file__).with_name("app.py").read_text(encoding="utf-8")
        self.assertIn('/v1/titles', source)
        self.assertIn('"--root"', source)
        self.assertIn('"--port"', source)


if __name__ == "__main__":
    unittest.main()
