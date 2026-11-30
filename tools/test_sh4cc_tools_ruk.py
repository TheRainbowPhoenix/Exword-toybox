#!/usr/bin/env python3
"""Run the SH4CC tools in RuK as Toybox would: sh4cc -> shlink -> run the result.

    python3 tools/test_sh4cc_tools_ruk.py ../RuK build/sh4cc-tools

The emulated shell services enforce Toybox's rules (8.3 names, installed modules
write-protected, relative paths from a `work` current directory), and raw native
file calls are rejected, so the tools must go through the shell.
"""
import io
from pathlib import Path
import re
import shutil
import sys
import tempfile

if len(sys.argv) != 3:
    sys.exit(__doc__)
ruk, tools = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
sys.path.insert(0, str(ruk))
from run_edl import run                                    # noqa: E402
from ruk.exword import EXWord                              # noqa: E402
from ruk.jcore.edl import run_edl                          # noqa: E402
from ruk.jcore.edl_hle import EDLServices                  # noqa: E402

NAME = re.compile(r'[A-Za-z0-9_$~-]{1,8}(\.[A-Za-z0-9_$~-]{1,3})?\Z')
PROTECTED = {'sh4cc.edl', 'shlink.edl', 'asmsh.edl'}


class Toybox(EDLServices):
    cwd = 'work'

    def writable(self, name):
        path = self.native_path(name)
        if not NAME.match(path.name):
            raise ValueError('not 8.3: ' + path.name)
        if path.parent == self.root and path.name.lower() in PROTECTED:
            raise ValueError('protected: ' + path.name)
        return path

    def invoke(self, name):
        a, b, c, d = (self.arg(i) for i in range(4))
        try:
            if name == 'resolve_path':
                given = self.cstring(a)
                if not given.startswith(('\\', '/')):
                    given = self.cwd + '/' + given
                parts = []
                for part in given.replace('\\', '/').split('/'):
                    if part == '..' and parts:
                        parts.pop()
                    elif part not in ('', '.', '..'):
                        parts.append(part)
                if given.startswith(('\\', '/')):
                    native = '\\\\' + '\\'.join(parts)
                else:
                    native = '\\\\drv0\\toybox\\' + '\\'.join(parts)
                self.write(b, native.encode() + b'\0')
                return 0
            if name == 'file_size':
                path = self.native_path(self.cstring(a))
                return path.stat().st_size if path.is_file() else -1
            if name == 'read':
                data = self.native_path(self.cstring(a)).read_bytes()
                if b + d > len(data):
                    return -1
                self.write(c, data[b:b + d])
                return d
            if name == 'file_write':
                offset, data, length, flags = b, c, d, self.arg(4)
                path = self.writable(self.cstring(a))
                if flags & 2:
                    path.write_bytes(b'')
                elif not path.exists():
                    if not flags & 1:
                        return -1
                    path.write_bytes(b'')
                content = bytearray(path.read_bytes())
                content[offset:offset + length] = self.read(data, length)
                path.write_bytes(content)
                return length
            if name == 'file_delete':
                self.writable(self.cstring(a)).unlink()
                return 0
            if name == 'os_call' and a in (0x34, 0x35, 0x37, 0x38, 0x3c, 0x3d):
                raise RuntimeError('raw native file call under the shell')
        except (OSError, ValueError):
            return -1
        return super().invoke(name)


def start(root, program, *args):
    """returns (exit status, console output)"""
    machine = EXWord(debug=False)
    output = io.StringIO()
    services = Toybox(machine, root, root / program, args[0] if args else '', args[1:], output=output)
    # argv[0] is the command name, as typed in the shell (RuK hardcodes "js")
    command = Path(program).stem
    string = services.string
    services.string = lambda v: string(command if v == 'js' else v)
    if not args:
        raise ValueError('RuK needs at least one argument')
    symbols = run_edl(machine, root / program, services)
    result, _, _ = run(machine, services, symbols, 3_000_000_000)
    return result, output.getvalue()


PROGRAM = r'''int write(int fd, char *buffer, int count);
int twice(int x);
int main(int argc, char **argv) {
  int i;
  for (i = 0; i < argc; i++) {
    int n = 0; while (argv[i][n]) n++;
    write(1, argv[i], n); write(1, "\n", 1);
  }
  return twice(argc) - 6;
}
'''
HELPER = 'int twice(int x) { return x + x; }\n'
# more initialized data than sh4cc keeps in memory: forces its temporary files
BIG = ('int table[6000] = {' + ','.join(str(i % 97) for i in range(6000)) + '};\n'
       'int main(void) { int i; int s = 0; for (i = 0; i < 6000; i++) s += table[i]; '
       'return s != %d; }\n' % sum(i % 97 for i in range(6000)))
ASSEMBLY = '''        .SECTION P,CODE,ALIGN=4
        .EXPORT _answer
_answer:
        RTS
        MOV #42,R0
        .END
'''


def main():
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder).resolve()
        for name in ('sh4cc.edl', 'shlink.edl', 'asmsh.edl', 'edlrt.obj'):
            shutil.copy(tools / name, root / name)
        work = root / 'work'
        work.mkdir()
        (work / 'main.c').write_text(PROGRAM)
        (work / 'two.c').write_text(HELPER)
        (work / 'big.c').write_text(BIG)
        (work / 'part.src').write_text(ASSEMBLY)

        def ok(program, *args):
            status, text = start(root, program, *args)
            assert status == 0, (program, args, status, text)
            return text

        # what the shell's `cc main.c two.c` runs
        ok('sh4cc.edl', 'main.c', '-o', 'main.obj')
        ok('sh4cc.edl', 'two.c', '-o', 'two.obj')
        ok('shlink.edl', '-o', 'main.edl', 'edlrt.obj', 'main.obj', 'two.obj')
        status, text = start(root, 'work/main.edl', 'one', 'two')
        assert (status, text) == (0, 'main\none\ntwo\n'), (status, text)
        print('PASS: sh4cc -> shlink -> main, edlrt.obj found from work/')
        status, _ = start(root, 'work/main.edl', 'one')
        assert status == -2, status
        print('PASS: exit status reaches the shell')

        ok('sh4cc.edl', 'big.c', '-o', 'big.obj')
        assert not list(work.glob('big.t*')), 'temporary files left behind'
        ok('shlink.edl', '-o', 'big.edl', 'edlrt.obj', 'big.obj')
        ok('work/big.edl', 'x')
        print('PASS: temporary files use 8.3 names and are removed')

        ok('asmsh.edl', 'part.src', '-object', 'part.obj')
        assert (work / 'part.obj').read_bytes()[:4] == b'\x7fELF'
        print('PASS: asmsh writes an object')

        before = (root / 'shlink.edl').read_bytes()
        status, text = start(root, 'shlink.edl', '-o', '../shlink.edl', 'edlrt.obj', 'main.obj', 'two.obj')
        assert status != 0 and (root / 'shlink.edl').read_bytes() == before, (status, text)
        print('PASS: an installed tool cannot be overwritten')
        status, text = start(root, 'sh4cc.edl', 'absent.c', '-o', 'absent.obj')
        assert status != 0 and text, (status, text)
        print('PASS: compile errors give a message and a non-zero status')


if __name__ == '__main__':
    main()
