#!/usr/bin/env python3
"""Exercise Makefile notice assembly; not a full legal/source audit."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from support import ROOT

OUTPUT = Path('build/runtime/Data/F4SE/Plugins/NativeOverlays/LICENSES.txt')
INPUTS = (
    'LICENSE', 'EXCEPTIONS',
    'native/extern/commonlibf4/LICENSE',
    'native/extern/commonlibf4/EXCEPTIONS',
    'native/extern/commonlibf4/res/license/MIT',
    'native/extern/commonlibf4/lib/commonlib-shared/LICENSE',
    'native/extern/commonlibf4/lib/commonlib-shared/EXCEPTIONS',
    'native/extern/spdlog/LICENSE',
    'native/extern/spdlog/include/spdlog/fmt/bundled/fmt.license.rst',
    'native/extern/minhook/LICENSE.txt',
    'third_party/directxtk/LICENSE',
    'third_party/toadstorm-rainyglass/LICENSE',
    'third_party/toadstorm-rainyglass/NOTICE',
    'third_party/toadstorm-rainyglass/provenance.json',
)
SOURCE = 'https://github.com/fallchildren/FO4NativeOverlays/tree/1.2.3'


def text(root, path):
    return (root/path).read_text(encoding='utf-8-sig').strip()


class LicenceTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        for path in (*INPUTS, 'third_party/NOTICES.txt'):
            target = self.root / path
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT/path, target)

    def assemble(self):
        return subprocess.run(['make','--no-print-directory','-f',str(ROOT/'Makefile'),
            'license-file','VERSION=1.2.3','SOURCE_URL=' + SOURCE], cwd=self.root,
            capture_output=True, text=True)

    def render(self):
        result = self.assemble()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return (self.root/OUTPUT).read_text()

    def test_full_required_texts(self):
        result = self.render()
        for path in INPUTS:
            with self.subTest(path=path): self.assertIn(text(ROOT, path), result)

    def test_identical_gpl_and_exceptions_are_deduplicated(self):
        result = self.render()
        self.assertEqual(result.count(text(ROOT, 'LICENSE')), 1)
        self.assertEqual(result.count(text(ROOT, 'EXCEPTIONS')), 1)

    def test_copyright_attributions(self):
        result = self.render()
        for name in ('fallchildren', 'ryan-rsm-mckenzie', 'Gabi Melman',
                     'Microsoft Corporation', 'Tsuda Kageyu', 'Vyacheslav Patkov',
                     'Victor Zverovich', 'Toadstorm'):
            with self.subTest(name=name): self.assertIn(name, result)

    def test_one_packaged_file_and_requested_casing(self):
        self.render()
        files = [path.relative_to(self.root/'build/runtime').as_posix()
                 for path in (self.root/'build/runtime').rglob('*') if path.is_file()]
        self.assertEqual(files, ['Data/F4SE/Plugins/NativeOverlays/LICENSES.txt'])
        self.assertEqual((self.root/OUTPUT).stat().st_mode & 0o777, 0o644)

    def test_deterministic_without_private_paths(self):
        first = self.render()
        self.assertEqual(first, self.render())
        for path in INPUTS:
            self.assertNotIn(str(ROOT/path), first)
        self.assertNotIn(str(self.root), first)
        self.assertNotIn('/home/', first)

    def test_tagged_repository_is_source_without_an_archive(self):
        result = self.render()
        self.assertTrue(result.startswith('NativeOverlays 1.2.3 - '))
        self.assertIn(SOURCE, result)
        self.assertIn('git submodule update --init --recursive', result)
        self.assertRegex(result, r'No separate source archive\s+is necessary')

    def test_shader_keeps_its_separate_lgpl_notice(self):
        shader = (ROOT/'native/src/shaders/layer.hlsl').read_text()
        self.assertIn('This shader is distributed under LGPL-2.1', shader[:1500])
        self.assertIn('Modified 2026-11-27/28', shader[:1500])
        self.assertIn('a9f08a4242dbfcf5f74a20cec3b2319feaaf686b', shader[:1500])

    def test_missing_notice_fails_preserving_previous_output(self):
        previous = self.render()
        (self.root/'native/extern/minhook/LICENSE.txt').unlink()
        self.assertNotEqual(self.assemble().returncode, 0)
        self.assertEqual((self.root/OUTPUT).read_text(), previous)

    def test_changed_dependency_terms_require_review(self):
        for library in ('native/extern/commonlibf4', 'native/extern/commonlibf4/lib/commonlib-shared'):
            for filename in ('LICENSE','EXCEPTIONS'):
                path = self.root/library/filename
                original = path.read_bytes()
                path.write_text('Changed terms\n')
                result = self.assemble()
                with self.subTest(library=library, filename=filename):
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn('differs; review licensing', result.stderr)
                path.write_bytes(original)

    def test_empty_notice_fails_preserving_previous_output(self):
        previous = self.render()
        (self.root/'third_party/toadstorm-rainyglass/NOTICE').write_text(' \n\t')
        self.assertNotEqual(self.assemble().returncode, 0)
        self.assertEqual((self.root/OUTPUT).read_text(), previous)


if __name__ == '__main__': unittest.main()
