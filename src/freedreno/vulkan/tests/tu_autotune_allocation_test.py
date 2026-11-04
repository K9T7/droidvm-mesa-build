#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise production autotune allocation/emission/retirement with failed BOs."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def definition(source, name):
    match = re.search(r'(?:void|bool)\s+' + re.escape(name) +
                      r'\([^;]*?\)\s*(?:const\s*)?\{', source)
    if not match:
        raise AssertionError(name)
    depth = 0
    for i in range(source.index('{', match.start()), len(source)):
        depth += (source[i] == '{') - (source[i] == '}')
        if not depth:
            return source[match.start():i + 1]
    raise AssertionError(name)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--source', type=Path)
    args = parser.parse_args()
    here = Path(__file__).resolve().parent
    source = (args.source or here.parent / 'tu_autotune.cc').read_text()
    entry = source.split('struct tu_autotune::rp_entry {', 1)[1]
    methods = definition(entry, 'allocate')
    # The baseline lacks this accessor; fixture peers use it only to reject
    # invalid access. Allocation, emission gates, and retirement are extracted.
    methods += '\n' + (definition(entry, 'is_allocated') if 'bool is_allocated()' in entry
                       else 'bool is_allocated() const { return map != nullptr; }')
    names = ['begin_renderpass', 'end_renderpass', 'begin_tile', 'end_tile', 'process_entries']
    production = '\n\n'.join(definition(source, 'tu_autotune::' + n) for n in names)
    unit = (here / 'tu_autotune_allocation_test.cpp').read_text().replace(
        '// ENTRY_METHODS', methods).replace('// AUTOTUNE_METHODS', production)
    with tempfile.TemporaryDirectory(prefix='tu-autotune-allocation-') as tmp:
        p = Path(tmp)
        (p / 'test.cpp').write_text(unit)
        command = ['c++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                   str(p / 'test.cpp'), '-o', str(p / 'test')]
        if args.sanitize:
            command += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        subprocess.run(command, check=True, cwd=p)
        return subprocess.run([str(p / 'test')], cwd=p).returncode


if __name__ == '__main__':
    raise SystemExit(main())
