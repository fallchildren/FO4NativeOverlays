#!/usr/bin/env python3
"""Portable source-contract regression tests; no game, compiler or sibling SDK."""
import json
import re
import tempfile
import unittest
from pathlib import Path
from support import ROOT
from check_native_api import check, declarations, REMOVED_DEVELOPMENT_API

ROOT = Path(__file__).resolve().parents[1]
PSC = ROOT / 'scripts/Source/NativeOverlays.psc'
CPP = ROOT / 'native/src/Papyrus.cpp'
CONTRACT = ROOT / 'docs/api-v1.json'


class ContractTests(unittest.TestCase):
    def altered(self, source=None, cpp=None):
        with tempfile.TemporaryDirectory() as directory:
            psc, native = Path(directory)/'api.psc', Path(directory)/'api.cpp'
            psc.write_text(PSC.read_text() if source is None else source)
            native.write_text(CPP.read_text() if cpp is None else cpp)
            return check(psc, native, contract=CONTRACT)

    def test_baseline(self):
        api = self.altered()
        self.assertEqual(len(json.loads(CONTRACT.read_text())), 28)
        self.assertTrue(set(api).isdisjoint(REMOVED_DEVELOPMENT_API))

    def test_retained_development_signatures(self):
        # The pre-V1 reduction is intentional; subsequent baseline changes are not.
        self.assertEqual(declarations(PSC)['ReloadInstance']['parameters'][-1]['default'], '""')

    def test_named_argument_change(self):
        with self.assertRaisesRegex(ValueError, 'frozen V1 API changed: CreateInstance'):
            self.altered(source=PSC.read_text().replace('string asOwner', 'string owner', 1))

    def test_default_change(self):
        with self.assertRaisesRegex(ValueError, 'frozen V1 API changed: ReloadInstance'):
            self.altered(source=PSC.read_text().replace('asPath = ""', 'asPath = "other.json"'))

    def test_coordinated_return_type_change(self):
        with self.assertRaisesRegex(ValueError, 'frozen V1 API changed: ReleaseInstance'):
            self.altered(source=PSC.read_text().replace('bool Function ReleaseInstance', 'int Function ReleaseInstance'),
                         cpp=CPP.read_text().replace('bool ReleaseInstance(', 'std::int32_t ReleaseInstance('))

    def test_removal(self):
        source=re.sub(r'^.* Function GetVersion\(\).*\n', '', PSC.read_text(), flags=re.M)
        cpp=re.sub(r'^.*BindNativeMethod\(kScript, "GetVersion".*\n', '', CPP.read_text(), flags=re.M).replace('bound 28 native','bound 27 native')
        with self.assertRaisesRegex(ValueError, 'frozen V1 API changed: GetVersion'):
            self.altered(source=source, cpp=cpp)

    def test_retired_alias(self):
        source=PSC.read_text()+'\nbool Function SetAutoCycle(bool enabled) global native\n'
        cpp=CPP.read_text().replace('namespace\n{','bool SetAutoCycle(std::monostate, bool enabled) { return true; }\nnamespace\n{',1)
        cpp=cpp.replace('constexpr const char* kScript = "NativeOverlays";', 'constexpr const char* kScript = "NativeOverlays";\na_vm->BindNativeMethod(kScript, "SetAutoCycle", SetAutoCycle);').replace('bound 28 native','bound 29 native')
        for name in ('SetAutoCycle', 'setautocycle'):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'retired development API exported'):
                self.altered(source=source.replace('SetAutoCycle', name), cpp=cpp.replace('SetAutoCycle', name))

    def test_parameter_order(self):
        with self.assertRaisesRegex(ValueError, 'types or order differ'):
            self.altered(source=PSC.read_text().replace('string asOwner, int aiHandle', 'int aiHandle, string asOwner',1))

    def test_duplicate_binding(self):
        with self.assertRaisesRegex(ValueError, 'binding names'):
            self.altered(cpp=CPP.read_text().replace('"GetVersion", GetFrameworkVersion);', '"GetVersion", GetFrameworkVersion);\na_vm->BindNativeMethod(kScript, "GetVersion", GetFrameworkVersion);'))

    def test_documented_integration_only_uses_public_functions(self):
        source=(ROOT/'docs/integration.md').read_text()
        blocks=re.findall(r'```papyrus\n(.*?)```', source, re.S)
        self.assertTrue(blocks)
        code=re.sub(r';[^\n]*', '', '\n'.join(blocks))
        calls=set(re.findall(r'NativeOverlays\.(\w+)\s*\(', code))
        self.assertTrue(calls)
        self.assertLessEqual(calls, set(declarations(PSC)))
        self.assertIn('F4SE.GetPluginVersion("NativeOverlays")', code)
        self.assertIn('version >= 33554432 && version < 67108864', code)
        self.assertIn('Event OnPlayerLoadGame()', code)

    def test_version_gate_boundaries(self):
        gate=lambda version: 33554432 <= version < 67108864
        for version, wanted in [(-1,False),(0,False),(65536,False),(131072,False),
                                (16777216,False),(33554431,False),(33554432,True),(50331647,True),(50331648,True),(67108864,False)]:
            with self.subTest(version=version): self.assertEqual(gate(version), wanted)

    def test_version_uses_build_metadata(self):
        cpp=CPP.read_text()
        self.assertIn('#include "version.h"', cpp)
        self.assertRegex(cpp, r'GetFrameworkVersion\(std::monostate\)\s*\{ return NO_VERSION_STRING; \}')


if __name__ == '__main__':
    unittest.main()
