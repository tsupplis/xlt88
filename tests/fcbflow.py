"""Separated FCB-address/service setup through every DOS emitter."""
import subprocess
from pathlib import Path
import tempfile
from toolrun import runner, root, exe

source = (root / 'tests/copy.asm').read_text().replace(
    'mvi c, 15', 'mvi a, 15\n        nop\n        mov c, a')
source = source.replace('service equ 5', 'service equ 5+0')
source = source.replace('lxi d, input\n        mvi a, 15', 'lxi h, input\n        xchg\n        mvi a, 15')
data = bytes(range(256)) + b'last'
# The caller supplies B for a shared copier. A label-only line and
# comments separate the loop instructions in expanded MAC sources.
masked = (root/'tests/copy.asm').read_text().replace('        call name', '        mvi b,12\n        call name')
masked = masked.replace('name:   mvi b, 12\nnext:   mov a, m',
                        'name:\n        mov a,m\n        ani 7fh\n; strip attributes')
masked = masked.replace('jnz next', 'jnz name')
compare = """compare:
        mov a,d
        cmp h
        rnz
        mov a,e
        cmp l
        ret
"""
leaf = (root/'tests/copy.asm').read_text().replace('        lxi h, buffer', '        call compare\n        lxi h, buffer', 1)
leaf = leaf.replace('success: db', compare+'success: db')
combined = masked.replace('        lxi h, buffer', '        call compare\n        lxi h, buffer', 1)
combined = combined.replace('success: db', compare+'success: db')
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    _, build, execute = runner(work, 'msdos')
    for flavor in ('nasm', 'asm86', 'masm3', 'drasm86'):
        (work / 'input.dat').write_bytes(data)
        (work / 'output.dat').unlink(missing_ok=True)
        build('fcbflow', source, flavor)
        assert b'COPY OK' in execute('fcbflow', 'input.dat', 'output.dat')
        assert (work / 'output.dat').read_bytes() == data + bytes(-len(data) % 128)
        print(flavor, 'nonadjacent FCB setup and padded copy passed', flush=True)

        for name, program in (('masked', masked), ('leaf', leaf), ('both', combined)):
            (work / 'output.dat').unlink()
            build(name, program, flavor)
            assert b'COPY OK' in execute(name, 'input.dat', 'output.dat')
            assert (work / 'output.dat').read_bytes() == data + bytes(-len(data) % 128)
    for unsafe in (masked.replace('mvi b,12', 'mvi b,13', 1),
                   masked.replace('mvi b,12', 'mov b,a', 1),
                   masked.replace('mvi b,12', 'mvi b,12\nentry:', 1),
                   masked.replace('ani 7fh', 'ani 3fh'),
                   masked.replace('jnz name', 'jnz error'),
                   masked.replace('        lxi h, buffer', '        jmp name\n        lxi h, buffer', 1),
                   leaf.replace('cmp h', 'cmp m'), leaf.replace('cmp h', 'sta input+12'),
                   leaf.replace('cmp h', 'push h'), leaf.replace('cmp h', 'call compare')):
        (work/'unsafe.80').write_text(unsafe)
        (work/'keep.asm').write_text('preserve')
        result = subprocess.run([str(exe), '--target=msdos', str(work/'unsafe.80'),
                                 str(work/'keep.asm')], capture_output=True)
        assert result.returncode and b'FCB analysis' in result.stderr, result.stderr
        assert (work/'keep.asm').read_text() == 'preserve'
    # The overlapping second default FCB still needs separate storage analysis.
    for expression in ('6ch',):
        text = f" org 100h\n lxi h,{expression}\n xchg\n mvi c,15\n call 5\n jmp 0\n end\n"
        (work/'unsafe.80').write_text(text)
        (work/'keep.asm').write_text('preserve')
        result = subprocess.run([str(exe), '--target=msdos', str(work/'unsafe.80'), str(work/'keep.asm')], capture_output=True)
        assert result.returncode and b'default CP/M FCB recognized' in result.stderr, result.stderr
        assert (work/'keep.asm').read_text() == 'preserve'
