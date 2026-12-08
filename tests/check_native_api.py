#!/usr/bin/env python3
"""Compare declared Papyrus types/order with the actual C++ wrapper bindings.

Source contract check, not a VM execution/PEX bytecode certification. Optional
--previous verifies that an earlier declaration set remains source compatible.
"""
import argparse
import json
import re
from pathlib import Path


def declarations(path):
    text = path.read_text()
    found = re.findall(r'^\s*(\w+)\s+Function\s+(\w+)\s*\(([^)]*)\)\s+global\s+native\s*$', text, re.M | re.I)
    result = {}
    for ret, name, args in found:
        if name.lower() in {n.lower() for n in result}:
            raise ValueError(f'duplicate Papyrus API {name}')
        params = []
        for arg in args.split(',') if args.strip() else []:
            match = re.fullmatch(r'\s*(\w+)\s+(\w+)(?:\s*=\s*(.*))?\s*', arg)
            if not match:
                raise ValueError(f'cannot parse {name}: {arg}')
            params.append({'type': match[1].lower(), 'name': match[2].lower(), 'default': match[3]})
        result[name] = {'return': ret.lower(), 'parameters': params}
    if not result:
        raise ValueError(f'no native declarations in {path}')
    return result


REMOVED_DEVELOPMENT_API = set('''
Show Hide IsShown SetVisible SetOpacity GetOpacity FadeOpacity SetLayerOpacity
SetEffect GetEffect SetAutoCycle SetParam GetParam GetLayerCount GetActivePath
GetLoadState GetLastError Describe ProbeAnimationVariable ProbeEnvironmentLight
CaptureEnvironmentLight GetEnvironmentLightLevel SetAmbientLight
'''.split())


def check(source, cpp, previous=None, contract=None):
    declared = declarations(source)
    text = cpp.read_text()
    bindings = re.findall(r'BindNativeMethod\(kScript,\s*"(\w+)",\s*(\w+)\)', text)
    if len(dict(bindings)) != len(bindings) or set(dict(bindings)) != set(declared):
        raise ValueError('binding names must exactly match declarations, without duplicates')
    wrappers = {name: (ret, args) for ret, name, args in re.findall(r'\b(bool|float|std::int32_t|std::string)\s+(\w+)\s*\(([^()]*)\)\s*\{', text)}
    types = {'bool': 'bool', 'float': 'float', 'std::int32_t': 'int', 'std::string': 'string'}
    for name, function in bindings:
        ret, args = wrappers[function]
        args = [arg.strip() for arg in args.split(',')]
        if not re.fullmatch(r'std::monostate(?:\s+\w+)?', args.pop(0)):
            raise ValueError(f'{function}: first native parameter must be the global self slot')
        native_types = []
        for arg in args:
            match = re.fullmatch(r'(std::int32_t|std::string|bool|float)\s+\w+', arg)
            if not match:
                raise ValueError(f'{function}: unsupported native parameter {arg}')
            native_types.append(types[match[1]])
        if types[ret] != declared[name]['return'] or native_types != [p['type'] for p in declared[name]['parameters']]:
            raise ValueError(f'{name}: native return/parameter types or order differ from Papyrus')
    if previous:
        for name, signature in declarations(previous).items():
            if declared.get(name) != signature:
                raise ValueError(f'previous API changed: {name}')
    if contract:
        for name, signature in json.loads(contract.read_text()).items():
            if declared.get(name) != signature:
                raise ValueError(f'frozen 3.x API changed: {name}')
        retired_names = {name.lower() for name in REMOVED_DEVELOPMENT_API}
        retired = {name for name in declared if name.lower() in retired_names}
        if retired:
            raise ValueError(f'retired development API exported: {sorted(retired)}')
    marker = re.search(r'Papyrus: bound (\d+) native functions', text)
    if not marker or int(marker[1]) != len(declared):
        raise ValueError('startup binding count does not match actual bindings')
    return declared


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=Path('scripts/Source/NativeOverlays.psc'))
    parser.add_argument('--cpp', type=Path, default=Path('native/src/Papyrus.cpp'))
    parser.add_argument('--previous', type=Path)
    parser.add_argument('--contract', type=Path, default=Path('tests/api-3.json'))
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    api = check(args.source, args.cpp, args.previous, args.contract)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(api, indent=2) + '\n')
    print(f'OK: {len(api)} native bindings match declaration types/order; frozen 3.x contract preserved' + ('; previous API preserved' if args.previous else ''))


if __name__ == '__main__':
    main()
