#!/usr/bin/env python3
"""RuK ewxord smoke and optional complete oracle test. Requires a built EDL."""
import argparse
from pathlib import Path
import struct
import subprocess
import sys


def load_span(path):
    b = path.read_bytes()
    if b[:7] != b'\x7fELF\x01\x02\x01':
        raise ValueError('not a 32-bit big-endian ELF')
    phoff = struct.unpack_from('>I', b, 28)[0]
    entsize, count = struct.unpack_from('>HH', b, 42)
    if entsize != 32 or phoff + entsize * count > len(b):
        raise ValueError('invalid program headers')
    regions = []
    for i in range(count):
        kind, _, addr, _, _, memsz, _, _ = struct.unpack_from('>8I', b, phoff + i*entsize)
        if kind == 1 and memsz:
            regions.append((addr, addr + memsz))
    if not regions:
        raise ValueError('ELF has no loadable segments')
    span = max(b for _, b in regions) - min(a for a, _ in regions)
    print(f'{path.name}: file={path.stat().st_size} bytes, PT_LOAD span={span} bytes')
    return span


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('ruk', type=Path, help='RuK checkout at ewxord')
    p.add_argument('edl', type=Path)
    p.add_argument('--full', type=Path, help='asmtest.edl with the complete oracle')
    p.add_argument('--max-steps', type=int, default=300_000_000)
    p.add_argument('--ram-budget', type=int, default=131072, help='production payload span limit')
    a = p.parse_args()
    runner = a.ruk.resolve() / 'run_edl.py'
    edl = a.edl.resolve()
    if load_span(edl) > a.ram_budget:
        raise SystemExit('asmsh.edl exceeds the configured production RAM budget')

    def run(image, mode, args, expected, steps=1_000_000, ok=True):
        cmd = [sys.executable, str(runner), str(image), '--script='+mode,
               '--max-steps', str(steps)] + ['--arg='+v for v in args]
        proc = subprocess.run(cmd, cwd=runner.parent, text=True, capture_output=True)
        print(proc.stdout, end='')
        print(proc.stderr, end='', file=sys.stderr)
        if (proc.returncode == 0) != ok or expected not in proc.stdout:
            raise SystemExit(f'RuK failed: {mode} {args}')

    run(edl, 'asm', ['NOP'], '0009')
    run(edl, 'asm', ['MOV #42,R0'], 'E02A')
    run(edl, 'asm', ['PADD X0,Y0,A0'], 'F800 B107')
    run(edl, 'dis', ['F800', 'B107'], 'PADD X0 Y0 A0')
    run(edl, 'dis', ['ZZZZ'], 'expected 16-bit hexadecimal words', ok=False)
    if a.full:
        full = a.full.resolve()
        load_span(full)
        run(full, '--self-test', [], 'roundtrip ok=18479 bad=0', a.max_steps)
    print('PASS: asmsh RuK tests')


if __name__ == '__main__':
    main()
