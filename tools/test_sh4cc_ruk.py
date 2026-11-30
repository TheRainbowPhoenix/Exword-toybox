#!/usr/bin/env python3
"""Exercise the packaged sh4cc EDL using Toybox's actual SHL1 argv layout."""
import io
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ruk, compiler, host = (Path(s).resolve(strict=True) for s in sys.argv[1:])
sys.path.insert(0, str(ruk))
from ruk.exword import EXWord
from ruk.jcore.edl import run_edl
from ruk.jcore.edl_hle import EDLServices
from run_edl import run


class ToyboxServices(EDLServices):
    def install(self):
        api, ret = super().install()
        argv = [self.string(v) for v in ("sh4cc", *self.args)]
        ptr = self.allocate(struct.pack(">" + "I" * (len(argv) + 1), *argv, 0))
        self.words(api + 25 * 4, argv[0], len(argv), ptr)
        return api, ret

    def invoke(self, name):
        if name != "file_write":
            return super().invoke(name)
        addr, offset, buf, size, flags = (self.arg(i) for i in range(5))
        if size > 65536 or flags & ~3:
            return -1
        try:
            path = self.native_path(self.cstring(addr))
            if not path.parent.is_dir() or (not path.exists() and not flags & 1):
                return -1
            mode = "wb" if flags & 2 else "r+b" if path.exists() else "wb"
            with path.open(mode) as f:
                f.seek(offset)
                f.write(self.read(buf, size))
            return size
        except (OSError, ValueError):
            return -1


class A8500(EXWord):
    arena_start, arena_end = 0x8c700000, 0x8c7f0000
    stack_start, stack_end = 0x8c7f8000, 0x8c800000


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "host").mkdir()
    src = root / "hello.c"
    src.write_text("int main(void){volatile int x=7;return x*6;}\n")
    for machine_type in (EXWord, A8500):
        for mode in ("O0", "O2"):
            basename = "hello.edl"
            image = root / basename
            image.unlink(missing_ok=True)
            oracle = root / "host" / basename
            flags = ["-O0"] if mode == "O0" else []
            subprocess.run([str(host), "--no-libc", "--sh4-out",
                            *(["--no-opt"] if flags else []),
                            "-o", str(oracle), str(src)], check=True)
            machine = machine_type()
            log = io.StringIO()
            services = ToyboxServices(machine, root, compiler, script="sh4cc",
                                       args=(*flags, src.name, basename), output=log)
            symbols = run_edl(machine, compiler, services)
            rc, steps, _ = run(machine, services, symbols, max_steps=3200000)
            assert rc == 0 and image.is_file(), (rc, log.getvalue())
            assert image.read_bytes() == oracle.read_bytes()
            target = EXWord()
            io_service = EDLServices(target, root, image, output=io.StringIO())
            symbols = run_edl(target, image, io_service)
            result, _, _ = run(target, io_service, symbols, max_steps=300000)
            assert result == 42, result
            print(f"PASS Toybox sh4cc {mode} at {machine.arena_start:#x}: "
                  f"host parity, generated SH4 returned {result} ({steps} compile steps)")
    machine = EXWord()
    log = io.StringIO()
    services = ToyboxServices(machine, root, compiler, script="sh4cc",
                               args=("--rv32-out", "hello.c", "hello.elf"), output=log)
    symbols = run_edl(machine, compiler, services)
    rc, _, _ = run(machine, services, symbols, max_steps=3200000)
    assert rc == 0, (rc, log.getvalue())
    raw = (root / "hello.elf").read_bytes()
    assert raw[:7] == b"\x7fELF\x01\x01\x01" and struct.unpack_from("<H", raw, 18)[0] == 243
    print("PASS optional RV32 output from packaged Toybox sh4cc")
