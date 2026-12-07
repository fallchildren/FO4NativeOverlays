#!/usr/bin/env python3
"""Portable artifact checks and the actual Makefile ZIP recipe; no game/SDK."""
import hashlib
import json
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch
from support import ROOT
from check_release import FILES, NOTICE, check_inputs, dll_version, packed_version, verify_zip


def metadata_dll(version='0.2.0'):
    data = bytearray(0x1000)
    def put(pos, value, fmt='<I'): struct.pack_into(fmt, data, pos, value)
    data[:2] = b'MZ'; put(0x3c, 0x80)
    data[0x80:0x84] = b'PE\0\0'
    put(0x84, 0x8664, '<H'); put(0x86, 1, '<H')
    put(0x94, 0xf0, '<H'); put(0x96, 0x2000, '<H')
    put(0x98, 0x20b, '<H')
    put(0x98 + 112, 0x1000); put(0x98 + 116, 0x80)
    put(0x188 + 12, 0x1000); put(0x188 + 16, 0x800); put(0x188 + 20, 0x200)
    for offset, value in ((20,1),(24,1),(28,0x1100),(32,0x1120),(36,0x1140)):
        put(0x200 + offset, value)
    put(0x300, 0x1200); put(0x320, 0x1160)
    data[0x360:0x373] = b'F4SEPlugin_Version\0'
    put(0x400, 1); put(0x404, packed_version(version))
    return bytes(data)


def payloads():
    result = {name: ('payload:' + source).encode() for name, source in FILES.items()}
    result['Data/F4SE/Plugins/NativeOverlays.dll'] = metadata_dll()
    result['Data/F4SE/Plugins/NativeOverlays/settings.json'] = json.dumps(dict(
        schemaVersion=1, engineLighting=True, diagnostics=False,
        bloodProbe=False, residentBudgetMiB=256, lightingReadCache=True)).encode()
    result[NOTICE] = ("NativeOverlays 0.2.0 - licences\n" + SOURCE + '\n').encode()
    return result


SOURCE = 'https://github.com/fallchildren/FO4NativeOverlays/tree/0.2.0'


class ReleaseTests(unittest.TestCase):
    def test_actual_metadata_parser(self):
        self.assertEqual(dll_version(metadata_dll('1.2.3')), (1 << 24) | (2 << 16) | (3 << 4))

    def test_metadata_rejects_wrong_architecture_and_truncation(self):
        data = bytearray(metadata_dll()); struct.pack_into('<H', data, 0x84, 0x14c)
        for bad in (bytes(data), b'MZ', metadata_dll()[:0x350]):
            with self.subTest(size=len(bad)), self.assertRaises(ValueError): dll_version(bad)

    def test_version_bounds(self):
        for version in ('1.2', '../other', '1.2.3-dirty', '256.0.0', '0.256.0', '0.0.4096'):
            with self.subTest(version=version), self.assertRaises(ValueError): packed_version(version)

    def zip_check(self, change=None, directories=False):
        expected = payloads(); actual = dict(expected)
        if change: change(actual)
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'runtime.zip'
            with zipfile.ZipFile(path, 'w') as archive:
                if directories:
                    for parent in sorted({p.as_posix() + '/' for name in expected
                                          for p in Path(name).parents if p.as_posix() != '.'}):
                        archive.writestr(parent, b'')
                for name, data in actual.items(): archive.writestr(name, data)
            verify_zip(path, expected)

    def test_exact_allowlist_with_or_without_directory_entries(self):
        self.zip_check(); self.zip_check(directories=True)

    def test_rejects_extras_missing_case_and_payload_changes(self):
        changes = [
            lambda files: files.update({'Data/Scripts/Example.pex': b'extra'}),
            lambda files: files.update({'Data/Docs/README.txt': b'extra'}),
            lambda files: files.update({'Data/Consumer/': b''}),
            lambda files: files.pop(NOTICE),
            lambda files: files.update({'data/Scripts/NativeOverlays.pex': files.pop('Data/Scripts/NativeOverlays.pex')}),
            lambda files: files.update({NOTICE: b'wrong content'}),
        ]
        for change in changes:
            with self.subTest(change=change), self.assertRaises(ValueError): self.zip_check(change)

    def input_tree(self, root):
        expected = payloads()
        for name, rel in FILES.items():
            path = root / rel; path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(expected[name])
        path = root / 'build/runtime' / NOTICE
        path.parent.mkdir(parents=True, exist_ok=True); path.write_bytes(expected[NOTICE])
        (root / 'native/build/version.h').write_text('#define NO_VERSION_STRING "0.2.0"\n')
        hashes = {Path(name).name: hashlib.sha256(data).hexdigest()
                  for name, data in expected.items() if '/glass-fx/' in name and name.endswith('.dds')}
        (root / 'config/release-inputs.json').write_text(json.dumps({'rainMaps': hashes}))
        return expected

    def test_input_checks_are_read_only_and_match_all_payloads(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory); expected = self.input_tree(root)
            self.assertEqual(check_inputs(root, '0.2.0', SOURCE), expected)
            self.assertEqual(list((root/'build').glob('*.zip')), [])

    def tagged_inputs(self, root):
        self.input_tree(root)
        def git(*args):
            return subprocess.check_output(['git', '-C', str(root), *args],
                text=True, stderr=subprocess.DEVNULL).strip()
        git('init', '-b', 'main')
        git('config', 'user.name', 'Version test')
        git('config', 'user.email', 'version-test@localhost')
        git('add', '.')
        git('commit', '-m', 'fixture')
        git('tag', '0.2.0')
        return git

    def test_accepts_clean_exact_release_tag(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory); self.tagged_inputs(root)
            self.assertEqual(check_inputs(root, '0.2.0', SOURCE), payloads())

    def test_rejects_wrong_missing_dirty_staged_and_nonexact_tags(self):
        for state in ('wrong', 'missing', 'dirty', 'staged', 'nonexact'):
            with self.subTest(state=state), tempfile.TemporaryDirectory() as directory:
                root = Path(directory); git = self.tagged_inputs(root)
                if state in ('wrong', 'missing'):
                    git('tag', '-d', '0.2.0')
                    if state == 'wrong': git('tag', '1.0.0')
                else:
                    shader = root/'native/src/shaders/layer.hlsl'
                    shader.write_bytes(shader.read_bytes() + b'\nchanged')
                    if state in ('staged', 'nonexact'): git('add', '.')
                    if state == 'nonexact': git('commit', '-m', 'after tag')
                with self.assertRaisesRegex(ValueError, 'clean exact Git tag'):
                    check_inputs(root, '0.2.0', SOURCE)

    def test_git_failure_does_not_fall_back_to_a_release_version(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory); self.tagged_inputs(root)
            with patch('check_release.subprocess.check_output', side_effect=FileNotFoundError):
                with self.assertRaisesRegex(ValueError, 'clean exact Git tag'):
                    check_inputs(root, '0.2.0', SOURCE)

    def test_rejects_wrong_binary_notice_settings_and_maps(self):
        changes = [
            ('native/build/NativeOverlays.dll', metadata_dll('1.0.0')),
            ('native/build/version.h', b'#define NO_VERSION_STRING "1.0.0"\n'),
            ('config/settings.json', b'{"schemaVersion":1,"engineLighting":1,"nightVision":true,"diagnostics":false,"bloodProbe":false}'),
            ('Data/NativeOverlays/glass-fx/toadstorm-droplets.dds', b'changed'),
            ('build/runtime/' + NOTICE, b'wrong version/source'),
        ]
        for name, data in changes:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as directory:
                root = Path(directory); self.input_tree(root); (root/name).write_bytes(data)
                with self.assertRaises(ValueError): check_inputs(root, '0.2.0', SOURCE)

    def make_package(self, root, reject_archive=False):
        expected = self.input_tree(root)
        script = root / 'tests/check_release.py'; script.parent.mkdir()
        # Test the unchanged Makefile staging recipe independently of SDK/PEX
        # compilation; the real validators are exercised separately above.
        script.write_text('import sys\nif "--archive" in sys.argv: sys.exit(' + str(1 if reject_archive else 0) + ')\n')
        source = (ROOT / 'Makefile').read_text()
        recipe = source[source.index('package:'):source.index('\n# No automatic game')]
        recipe = 'package:\n' + recipe.split('\n', 1)[1]
        sevenz = next((shutil.which(tool) for tool in ('7z','7zz','7za') if shutil.which(tool)), None)
        if not sevenz: self.skipTest('7-Zip not installed')
        makefile = root / 'Makefile'
        makefile.write_text(f'SHELL := /bin/bash\n.DEFAULT_GOAL := package\nBUILD := build\n'
            f'VERSION := 0.2.0\nSOURCE_URL := {SOURCE}\nPYTHON := {sys.executable}\n'
            f'SEVENZ := {sevenz}\nARCHIVE := build/NativeOverlays-0.2.0.zip\n'
            'PEX := build/scripts/NativeOverlays.pex\nPSC := scripts/Source/NativeOverlays.psc\n' + recipe)
        archive = root / 'build/NativeOverlays-0.2.0.zip'
        archive.write_bytes(b'previous archive')
        stale = root / 'build/package-stage.unrelated/Data/leave-me.txt'
        stale.parent.mkdir(parents=True); stale.write_text('unrelated staging')
        result = subprocess.run(['make','--no-print-directory'], cwd=root, capture_output=True, text=True)
        self.assertTrue(stale.is_file(), 'must not clean unrelated staging')
        self.assertEqual(list((root/'build').glob('.package.*.zip')), [])
        self.assertEqual(list((root/'build').glob('package-stage.*')), [stale.parents[1]])
        return result, archive, expected

    def test_makefile_creates_actual_zip_using_explicit_copies(self):
        with tempfile.TemporaryDirectory() as directory:
            result, archive, expected = self.make_package(Path(directory))
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            verify_zip(archive, expected)

    def test_failed_archive_check_preserves_previous_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            result, archive, _ = self.make_package(Path(directory), reject_archive=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(archive.read_bytes(), b'previous archive')


if __name__ == '__main__': unittest.main()
