#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -std=c11 -O2 -DASMSH_NATIVE src/asmsh.c -o "$tmp/asmsh"
cc -std=c11 -O2 -DASMSH_NATIVE -DASMSH_SELFTEST src/asmsh.c -o "$tmp/selftest"
cc -std=c11 -ffreestanding -fsyntax-only -Itests/stubs -Iinclude src/asmsh.c
test "$("$tmp/asmsh" asm 'MOV #42,R0')" = E02A
test "$("$tmp/asmsh" asm 'PADD X0,Y0,A0')" = 'F800 B107'
test "$("$tmp/asmsh" dis F800 B107)" = 'PADD X0 Y0 A0'
if "$tmp/asmsh" dis ZZZZ; then exit 1; fi
if "$tmp/asmsh" dis F800; then exit 1; fi
"$tmp/selftest" --self-test
