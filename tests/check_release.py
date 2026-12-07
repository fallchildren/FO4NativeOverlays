#!/usr/bin/env python3
"""Read-only release input/ZIP checks. The Makefile owns staging and packaging."""
import argparse
import hashlib
import json
import re
import struct
import subprocess
import zipfile
from pathlib import Path
from support import ROOT

FILES = {
    'Data/F4SE/Plugins/NativeOverlays.dll': 'native/build/NativeOverlays.dll',
    'Data/F4SE/Plugins/NativeOverlays/layer.hlsl': 'native/src/shaders/layer.hlsl',
    'Data/F4SE/Plugins/NativeOverlays/settings.json': 'config/settings.json',
    'Data/Scripts/NativeOverlays.pex': 'build/scripts/NativeOverlays.pex',
    'Data/Scripts/Source/NativeOverlays.psc': 'scripts/Source/NativeOverlays.psc',
    'Data/NativeOverlays/glass-fx/toadstorm-droplets.dds': 'Data/NativeOverlays/glass-fx/toadstorm-droplets.dds',
    'Data/NativeOverlays/glass-fx/toadstorm-rivulets.dds': 'Data/NativeOverlays/glass-fx/toadstorm-rivulets.dds',
    'Data/NativeOverlays/_framework/rain/droplets.dds': 'Data/NativeOverlays/glass-fx/toadstorm-droplets.dds',
    'Data/NativeOverlays/_framework/rain/rivulets.dds': 'Data/NativeOverlays/glass-fx/toadstorm-rivulets.dds',
}
NOTICE = 'Data/F4SE/Plugins/NativeOverlays/LICENSES.txt'


def packed_version(version):
    if not re.fullmatch(r'\d+\.\d+\.\d+', version):
        raise ValueError('release tag must be plain major.minor.patch')
    major, minor, patch = map(int, version.split('.'))
    if major > 255 or minor > 255 or patch > 4095:
        raise ValueError('version exceeds F4SE metadata packing bounds')
    return (major << 24) | (minor << 16) | (patch << 4)


def dll_version(data):
    """Read the actual x64 PE F4SEPlugin_Version export, not a string search."""
    def u16(pos): return struct.unpack_from('<H', data, pos)[0]
    def u32(pos): return struct.unpack_from('<I', data, pos)[0]
    try:
        pe = u32(0x3c)
        if data[:2] != b'MZ' or data[pe:pe + 4] != b'PE\0\0' or u16(pe + 4) != 0x8664:
            raise ValueError('not an x64 Windows PE DLL')
        if not u16(pe + 22) & 0x2000:
            raise ValueError('PE is not a DLL')
        opt, count, size = pe + 24, u16(pe + 6), u16(pe + 20)
        if u16(opt) != 0x20b or size < 120 or not 1 <= count <= 96:
            raise ValueError('invalid PE32+ header')
        sections = []
        for i in range(count):
            p = opt + size + i * 40
            sections.append((u32(p + 12), u32(p + 16), u32(p + 20)))
        def offset(rva, length=4):
            for base, rawsize, raw in sections:
                if base <= rva and rva + length <= base + rawsize:
                    pos = raw + rva - base
                    if pos + length <= len(data): return pos
            raise ValueError('unbacked/truncated PE RVA')
        export_rva, export_size = u32(opt + 112), u32(opt + 116)
        export = offset(export_rva, 40)
        functions, names = u32(export + 20), u32(export + 24)
        if not 1 <= names <= functions <= 4096: raise ValueError('invalid PE export count')
        addresses = offset(u32(export + 28), functions * 4)
        strings = offset(u32(export + 32), names * 4)
        ordinals = offset(u32(export + 36), names * 2)
        for i in range(names):
            p = offset(u32(strings + i * 4), len(b'F4SEPlugin_Version\0'))
            if data[p:p + 19] != b'F4SEPlugin_Version\0': continue
            ordinal = u16(ordinals + i * 2)
            if ordinal >= functions: raise ValueError('invalid export ordinal')
            rva = u32(addresses + ordinal * 4)
            if export_rva <= rva < export_rva + export_size:
                raise ValueError('forwarded metadata export is unsupported')
            p = offset(rva, 8)
            if u32(p) != 1: raise ValueError('unsupported F4SE metadata structure')
            return u32(p + 4)
        raise ValueError('missing F4SEPlugin_Version export')
    except struct.error as error:
        raise ValueError('truncated PE header') from error


def verify_zip(path, payloads):
    expected = set(FILES) | {NOTICE}
    with zipfile.ZipFile(path) as archive:
        names = archive.namelist()
        directories = {parent.as_posix() + '/' for name in expected
                       for parent in Path(name).parents if parent.as_posix() != '.'}
        actual_files = {info.filename for info in archive.infolist() if not info.is_dir()}
        if (len(names) != len(set(names)) or actual_files != expected or
                not set(names) <= expected | directories):
            raise ValueError('runtime ZIP differs from exact ten-file allowlist')
        for name in actual_files:
            if archive.read(name) != payloads[name]:
                raise ValueError(f'archive payload mismatch: {name}')


def check_inputs(root, version, source_url):
    expected = packed_version(version)
    if (root / '.git').exists():
        try:
            tag = subprocess.check_output(
                ['git', '-C', str(root), 'describe', '--tags', '--exact-match', '--dirty'],
                text=True, stderr=subprocess.DEVNULL).strip()
        except (OSError, subprocess.CalledProcessError) as error:
            raise ValueError('release requires a clean exact Git tag') from error
        if tag.removeprefix('v') != version:
            raise ValueError('release requires a clean exact Git tag matching the requested version')
    payloads = {name: (root / path).read_bytes() for name, path in FILES.items()}
    if dll_version(payloads['Data/F4SE/Plugins/NativeOverlays.dll']) != expected:
        raise ValueError('actual DLL metadata and requested release version disagree')
    header = (root / 'native/build/version.h').read_text()
    if f'#define NO_VERSION_STRING "{version}"' not in header:
        raise ValueError('native version header does not match release')
    settings = json.loads(payloads['Data/F4SE/Plugins/NativeOverlays/settings.json'])
    defaults = dict(schemaVersion=1, engineLighting=True, diagnostics=False,
                        bloodProbe=False, residentBudgetMiB=256, lightingReadCache=True)
    if settings != defaults or any(type(settings[key]) is not type(value) for key, value in defaults.items()):
        raise ValueError('release settings must match production defaults')
    inputs = json.loads((root / 'config/release-inputs.json').read_text())
    for name, digest in inputs['rainMaps'].items():
        if hashlib.sha256(payloads['Data/NativeOverlays/glass-fx/' + name]).hexdigest() != digest:
            raise ValueError(f'approved shared rain map changed: {name}')
    payloads[NOTICE] = (root / 'build/runtime' / NOTICE).read_bytes()
    notice = payloads[NOTICE].decode('utf-8')
    if not notice.startswith(f'NativeOverlays {version} - ') or '\n' + source_url + '\n' not in notice:
        raise ValueError('runtime licence notice does not match release version/source URL')
    return payloads


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--version', required=True)
    parser.add_argument('--source-url', required=True)
    parser.add_argument('--archive', type=Path)
    args = parser.parse_args()
    payloads = check_inputs(ROOT, args.version, args.source_url)
    if args.archive:
        verify_zip(args.archive, payloads)
        print('Verified runtime ZIP: exact ten-file allowlist and matching payloads')
    else:
        print('Verified matching release inputs')
