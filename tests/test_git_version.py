#!/usr/bin/env python3
"""Tag-derived versions and native metadata generation, without building a DLL."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path
from support import ROOT


class GitVersionTests(unittest.TestCase):
    def repo(self, directory):
        root = Path(directory)
        def git(*args):
            return subprocess.check_output(['git', '-C', str(root), *args], text=True, stderr=subprocess.DEVNULL).strip()
        git('init', '-b', 'main')
        git('config', 'user.name', 'Version test')
        git('config', 'user.email', 'version-test@localhost')
        (root / 'tracked').write_text('first\n')
        git('add', 'tracked')
        git('commit', '-m', 'first')
        return root, git

    def versions(self, root):
        # Query the real Makefiles without building or copying their recipes.
        # Ignore inherited CI versions/Make overrides for these fixture repos.
        env = {key: value for key, value in os.environ.items()
               if key not in ('VERSION', 'MAKEFLAGS', 'MFLAGS', 'MAKEOVERRIDES', 'GNUMAKEFLAGS')}
        native = root / 'native'
        native.mkdir(exist_ok=True)
        values = []
        for directory, makefile in ((root, ROOT/'Makefile'), (native, ROOT/'native/Makefile')):
            result = subprocess.run(['make', '--no-print-directory', '-C', str(directory),
                '-f', str(makefile), '-f', '-', '__test_print_version'],
                input=".PHONY: __test_print_version\n__test_print_version:\n\t@printf '%s\\n' '$(VERSION)'\n",
                env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            values.append(result.stdout.strip())
        return tuple(values)

    def test_clean_tag(self):
        with tempfile.TemporaryDirectory() as directory:
            root, git = self.repo(directory)
            git('tag', '1.2.3')
            self.assertEqual(self.versions(root), ('1.2.3', '1.2.3'))

    def test_optional_v_prefix(self):
        with tempfile.TemporaryDirectory() as directory:
            root, git = self.repo(directory)
            git('tag', 'v1.2.3')
            self.assertEqual(self.versions(root), ('1.2.3', '1.2.3'))

    def test_distance_hash_and_dirty(self):
        with tempfile.TemporaryDirectory() as directory:
            root, git = self.repo(directory)
            git('tag', '1.2.3')
            (root / 'tracked').write_text('second\n')
            git('commit', '-am', 'second')
            for value in self.versions(root):
                self.assertRegex(value, r'^1\.2\.3-1-g[0-9a-f]+$')
            (root / 'tracked').write_text('dirty\n')
            for value in self.versions(root):
                self.assertRegex(value, r'^1\.2\.3-1-g[0-9a-f]+-dirty$')

    def test_untagged_hash(self):
        with tempfile.TemporaryDirectory() as directory:
            root, _ = self.repo(directory)
            for value in self.versions(root): self.assertRegex(value, r'^[0-9a-f]+$')

    def test_source_export_does_not_describe_parent_repo(self):
        with tempfile.TemporaryDirectory() as directory:
            root, git = self.repo(directory)
            git('tag', '1.2.3')
            exported = root / 'exported'
            exported.mkdir()
            self.assertEqual(self.versions(exported), ('0.0.0', '0.0.0'))

    def header(self, directory, version):
        target = Path(directory) / 'version.h'
        result = subprocess.run(['make', '--no-print-directory', '-C', str(ROOT / 'native'),
            f'BUILD={directory}', str(target), f'VERSION={version}'], capture_output=True, text=True)
        return result, target

    def test_native_tag_and_describe_metadata(self):
        with tempfile.TemporaryDirectory() as directory:
            result, target = self.header(directory, '1.2.3-4-gabcdef-dirty')
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            header = target.read_text()
            for name, value in (('MAJOR', '1'), ('MINOR', '2'), ('PATCH', '3')):
                self.assertIn(f'#define NO_VERSION_{name} {value}\n', header)
            self.assertIn('"1.2.3-4-gabcdef-dirty"', header)

    def test_numeric_hash_is_not_a_semantic_major(self):
        with tempfile.TemporaryDirectory() as directory:
            result, target = self.header(directory, '1234567')
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            for name in ('MAJOR', 'MINOR', 'PATCH'):
                self.assertIn(f'#define NO_VERSION_{name} 0\n', target.read_text())

    def test_native_metadata_packing_bounds(self):
        with tempfile.TemporaryDirectory() as directory:
            result, _ = self.header(directory, '256.0.0')
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('packing bounds', result.stdout)


if __name__ == '__main__': unittest.main()
