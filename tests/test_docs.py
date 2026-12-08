#!/usr/bin/env python3
"""Public mod-author documentation must not link to ignored developer material."""
import json
import re
import unittest
from pathlib import Path
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[1]


class DocumentationTests(unittest.TestCase):
    def test_public_relative_links_resolve(self):
        for source in [ROOT / 'README.md', *(ROOT / 'docs').glob('*.md')]:
            for target in re.findall(r'\]\(([^)\s]+)\)', source.read_text()):
                url = urlsplit(target)
                if url.scheme or not url.path: continue
                resolved = (source.parent / unquote(url.path)).resolve()
                with self.subTest(source=source.name, target=target):
                    self.assertTrue(resolved.exists(), 'broken relative documentation link')
                    self.assertTrue(resolved.is_relative_to(ROOT))
                    self.assertNotIn(resolved.relative_to(ROOT).parts[0], ('internal','tools','examples','build'))

    def test_json_snippets_have_valid_syntax(self):
        for source in (ROOT / 'docs').glob('*.md'):
            for block in re.findall(r'```json\n(.*?)```', source.read_text(), re.S):
                with self.subTest(source=source.name):
                    # Some references deliberately show a root-property fragment.
                    json.loads('{' + block + '}' if block.lstrip().startswith('"') else block)

    def test_reference_lists_all_public_functions(self):
        reference = (ROOT / 'docs/api.md').read_text()
        for name in json.loads((ROOT / 'tests/api-3.json').read_text()):
            with self.subTest(function=name): self.assertIn('`' + name + '(', reference)


if __name__ == '__main__': unittest.main()
