"""Execute differing native sequences and fresh source-contract probes.

Native pairs retain the inspected instructions (names/syntax normalized to
NASM). Source probes are separately labelled: observation can change XLT86's
liveness choices, so they do not prove the original application context.
"""
import os
from pathlib import Path
import re
import sys
import tempfile
from arith import fixture, reference
from toolrun import runner, assembler, gencmd, env
from xltref import legacy_text


def translated_pair(work, source):
    command, build, execute = runner(work, 'cpm86')
    common = legacy_text(source)
    (work/'probe.asm').write_bytes(common)
    log = command([os.environ.get('XLT86', 'cpm_xlt86'), 'probe'])
    assert b'Translate-86' in log and b'Number of Errors:' not in log, log
    log = command([assembler, 'probe'])
    assert b'NUMBER OF ERRORS:   0' in log and b'ERROR NO:' not in log, log
    command([gencmd, 'probe', '8080'])
    old = execute('probe').strip()
    build('new', common, 'asm86')
    return old, execute('new').strip()


def state_probe(work, report):
    """Compare a full source-state snapshot on every legal incoming PSW."""
    psws = [s | 2 for s in range(256) if not s & ~0xd5]
    source = """ org 100h
 lxi h,0
 dad sp
 shld oldsp
 lxi h,table
again: shld before
 mov e,m
 mvi d,55h
 push d
 pop psw
 lxi b,0a53ch
 lxi d,0c36ah
 push psw
 call outer
 pop psw
 push psw
 shld shadow
 shld shadow+1
 cpi 55h
 jnz failed
"""
    for reg, value in zip('bcde', (0xa5, 0x3c, 0xc3, 0x6a)):
        source += f' mov a,{reg}\n cpi {value}\n jnz failed\n'
    # Overlapping word stores exercise both address parities. The expected
    # bytes come from the original pointer, independent of the two layouts.
    for address, reg in [('before', 'l'), ('before+1', 'h'), ('shadow', 'l'),
                         ('shadow+1', 'l'), ('shadow+2', 'h')]:
        source += f' lda {address}\n cmp {reg}\n jnz failed\n'
    source += """ pop b
 mov a,b
 cpi 55h
 jnz failed
 mov a,c
 cmp m
 jnz failed
 lda guard
 cpi 165
 jnz failed
 lda lastby
 cpi 90
 jnz failed
 inx h
 mov a,m
 cpi 255
 jnz again
 lhld oldsp
 xchg
 lxi h,0
 dad sp
 mov a,h
 cmp d
 jnz failed
 mov a,l
 cmp e
 jnz failed
 lxi d,good
 jmp print
failed: lxi d,bad
print: mvi c,9
 call 5
 jmp 0
outer: call inner
 ret
inner: xra a
 ret
oldsp: ds 2
before: ds 2
guard: db 165
shadow: ds 3
lastby: db 90
good: db 'OK$'
bad: db 'FAIL$'
table:
"""
    for i in range(0, len(psws), 8):
        source += ' db '+','.join(map(str, psws[i:i+8]))+'\n'
    old, new = translated_pair(work, source+' db 255\n end\n')
    assert old == new == b'OK', (old, new)
    report += ['Both fresh translations passed all 32 PSWs across nested calls, '
               'A/B/C/D/E/H/L, balanced SP and overlapping word stores with two guard bytes.', '']


def source_probes(work, report):
    probes = [('sub', 'immediate', (16, 1, 2)),
              ('cmp', 'immediate', (16, 1, 2)),
              ('sbb', 'b', (16, 1, 3)),
              ('dcr', 'a', (16, 0, 2)),
              ('ana', 'a', (8, 8, 2)),
              ('ana', 'immediate', (0, 127, 2))]
    report += ['| Fresh source probe | Expected A/PSW | XLT86 | xlt88 |',
               '| --- | --- | --- | --- |']
    for op, form, values in probes:
        source = fixture(op, form, [values])
        old, new = translated_pair(work, source)
        actual = old.decode()
        expected = reference(op, *values)
        if actual == 'OK':
            observed = expected
        else:
            assert re.fullmatch(r'0000[0-9A-F]{4}', actual), actual
            observed = (int(actual[4:6], 16), int(actual[6:8], 16))
        assert new == b'OK', (op, form, new)
        fmt = lambda pair: f'{pair[0]:02X}/{pair[1]:02X}'
        report.append(f'| {op} {form}, {values} | {fmt(expected)} | {fmt(observed)} | {fmt(expected)} |')
    report += ['', 'Expected values use the existing 8080 reference model. These are six witnesses, not exhaustive CPU coverage.', '']


def operand_probes(work, report):
    """One identical-input witness per CPU operand form, including PSW."""
    from cpufinal import groups
    counts = {}
    report += ['| Operation | Operand forms | XLT86 matches | xlt88 matches |',
               '| --- | ---: | ---: | ---: |']
    differences = []
    forms = [(op, form) for op, form, _ in groups()] + [('daa', '')]
    for op, form in forms:
        # Set bit 3, exercise incoming carry and keep AF clear for the
        # emulator's rotate limitation. The CPU matrix checks both AF states.
        values = (0x98, 0x98 if form == 'a' else 1, 3)
        expected = reference(op, *values)
        source = fixture(op, form, [values])
        old, new = translated_pair(work, source)
        assert new == b'OK', (op, form, expected, new)
        row = counts.setdefault(op, [0, 0])
        row[0] += 1
        row[1] += old == b'OK'
        if old != b'OK':
            assert re.fullmatch(rb'0000[0-9A-F]{4}', old), (op, form, old)
            actual = tuple(bytes.fromhex(old[4:].decode()))
            differences.append((op, form, expected, actual))
    for op, (total, passed) in counts.items():
        report.append(f'| {op} | {total} | {passed} | {total} |')
    n = len(forms)
    report += [f'| Total | {n} | {n-len(differences)} | {n} |', '',
               'One vector per form with A=98h, operand=01h (A aliases itself), PSW=03h. '
               'Unary operations use A as the initial byte. Each test checks the result and PSW.', '']
    for op, form, expected, actual in differences:
        report.append(f'- {op} {form} expected {expected[0]:02X}/{expected[1]:02X}, '
                      f'XLT86 returned {actual[0]:02X}/{actual[1]:02X}.')
    report.append('')


def contract_probes(work, report):
    for drive in ('A', 'B', 'C'):
        env['EMU2_DRIVE_'+drive] = str(work)
    suffix = """ lxi d,good
 jmp print
failed: lxi d,bad
print: mvi c,9
 call 5
 jmp 0
good: db 'OK$'
bad: db 'FAIL$'
 end
"""
    probes = [
        ('PUSH PSW with A immediately live', """ lxi h,55d7h
 push h
 pop psw
 push psw
 mov b,a
 pop psw
 cpi 55h
 jnz failed
 mov a,b
 cpi 55h
 jnz failed
"""),
        ('BDOS 13 selects drive A', """ mvi e,1
 mvi c,14
 call 5
 mvi c,13
 call 5
 mvi c,25
 call 5
 ora a
 jnz failed
"""),
        ('BDOS 6 outputs FEh', """ mvi e,254
 mvi c,6
 call 5
"""),
    ]
    report += ['| Fresh context/OS probe | XLT86 | xlt88 |', '| --- | --- | --- |']
    for name, body in probes:
        old, new = translated_pair(work, ' org 100h\n'+body+suffix)
        if 'FEh' in name:
            assert b'\xfe' in new, new
            a, b = ('FEh output' if b'\xfe' in output else 'no FEh output' for output in (old, new))
        else:
            assert new == b'OK', (name, new)
            a, b = old.decode(), new.decode()
        report.append(f'| {name} | {a} | {b} |')
    report += ['', 'OS results are observations under the configured CP/M-86 emulator, not hardware validation.', '']


def native(work, code, checks, setup='', flags=True):
    """Observe source-visible registers, memory and S/Z/AC/P/C immediately."""
    command, _, execute = runner(work, 'msdos')
    lines = ['bits 16', 'cpu 8086', 'org 100h']
    # All 32 combinations of the five source flags; both carry outcomes for
    # doubling, and positive/negative/wrap boundaries for word increments.
    for index, (status, word) in enumerate((s | 2, w)
            for s in range(256) if not s & ~0xd5
            for w in (0, 0x7fff, 0x8000, 0xffff)):
        lines += [f'case{index}:', 'mov cx,5', 'mov dx,8000h', f'mov bx,{word}',
                  setup.format(word=word), f'mov ax,{status * 256 + 0x55}', 'sahf', code,
                  'pushf', 'pop di', checks.format(word=word, inc=(word+3)&65535,
                                                twice=(word*2+(5 if word & 32768 else 0))&65535,
                                                double=(word*2)&65535, zpath=2 if status & 64 else 1)]
        if flags:
            lines += ['and di,0d5h', f'cmp di,{status & 0xd5}', 'jne failed']
    lines += ['mov dx,good', 'jmp print', 'failed: mov dx,bad',
              'print: push cs', 'pop ds', 'mov ah,9', 'int 21h', 'int 20h',
              "good: db 'OK$'", "bad: db 'FAIL$'", 'align 2',
              'guard: db 0a5h', 'cell: db 11h,22h,33h', 'after: db 5ah',
              'times 8192 db 0']
    (work/'native.asm').write_text('\n'.join(lines))
    command([os.environ.get('NASM', 'nasm'), '-f', 'bin', 'native.asm', '-o', 'native.com'])
    result = execute('native').strip().decode()
    assert result in ('OK', 'FAIL'), result
    return result


def native_probes(work, report):
    reg_check = 'cmp al,55h\njne failed\ncmp cx,5\njne failed\n'
    pairs = [
        ('Short conditional versus inverted condition plus JMP',
         'jz .taken\nmov bx,1\njmp .done\n.taken: mov bx,2\n.done:',
         'jnz .skip\njmp .taken\n.skip: mov bx,1\njmp .done\n.taken: mov bx,2\n.done:',
         reg_check+'cmp bx,{zpath}\njne failed', ''),
        ('Three word increments',
         '\n'.join(['lahf\ninc bx\nsahf']*3),
         'lahf\ninc bx\ninc bx\ninc bx\nsahf',
         reg_check+'cmp bx,{inc}\njne failed\ncmp dx,8000h\njne failed', ''),
        ('PSW save/restore around doubling and carry branch',
         'lahf\nxchg al,ah\npush ax\nshl bx,1\nxchg bx,dx\nshl bx,1\nxchg bx,dx\njnc .skip\nadd bx,cx\n.skip:\npop ax\nxchg al,ah\nsahf',
         'lahf\nxchg al,ah\npush ax\nxchg al,ah\nadd bx,bx\nxchg bx,dx\nadd bx,bx\nxchg bx,dx\njnc .skip\nadd bx,cx\n.skip:\npop ax\nxchg al,ah\nsahf',
         reg_check+'cmp bx,{twice}\njne failed\ncmp dx,{double}\njne failed', 'mov dx,{word}'),
        ('Byte stores through SI versus DI, odd address and neighbours',
         'mov si,bx\nmov [si],al\nmov al,[si]',
         'mov di,bx\nmov [di],al\nmov al,[di]',
         reg_check+'cmp byte [guard],0a5h\njne failed\ncmp byte [cell+1],22h\njne failed\ncmp byte [cell+2],33h\njne failed\ncmp byte [after],5ah\njne failed',
         'mov bx,cell'),
        ('CS versus DS direct access with shared segments',
         'mov al,[cs:cell+1]', 'mov al,[cell+1]',
         'cmp al,22h\njne failed\ncmp cx,5\njne failed', ''),
        ('Odd-address word read/write with byte canaries, shared segments',
         'mov [cs:cell],bx\nmov bx,[cs:cell]',
         'mov [cell],bx\nmov bx,[cell]',
         reg_check+'cmp bx,{word}\njne failed\ncmp byte [guard],0a5h\njne failed\ncmp byte [cell+2],33h\njne failed\ncmp byte [after],5ah\njne failed', ''),
        ('PSW push: A observed before restoration (deliberately stricter context)',
         'lahf\nxchg al,ah\npush ax\npop si',
         'lahf\nxchg al,ah\npush ax\nxchg al,ah\npop si',
         reg_check, ''),
    ]
    report += ['| Selected native sequence | XLT86 sequence | xlt88 sequence |',
               '| --- | --- | --- |']
    for name, old, new, checks, setup in pairs:
        results = [native(work, code, checks, setup) for code in (old, new)]
        assert results[1] == 'OK', (name, results)
        if 'stricter' not in name:
            assert results[0] == 'OK', (name, results)
        else:
            assert results[0] == 'FAIL', (name, results)
        report.append(f'| {name} | {results[0]} | {results[1]} |')
    different_ds = ('push cs\npop ax\nadd ax,100h\nmov ds,ax\n'
                    'mov byte [cs:cell+1],22h\nmov byte [cell+1],77h')
    for code, expected in [('mov al,[cs:cell+1]', 0x22), ('mov al,[cell+1]', 0x77)]:
        assert native(work, code, f'cmp al,{expected}\njne failed', different_ds) == 'OK'
    report.append('| CS versus DS with different segments | reads 22h | reads 77h |')
    for restore in ('', 'sahf\n'):
        # VTL term restores A, then overwrites flags before observing them.
        code = ('lahf\nxchg al,ah\npush ax\nxchg al,ah\nstc\n'
                'pop ax\nxchg al,ah\n'+restore+'xor al,al')
        assert native(work, code, 'cmp al,0\njne failed\nand di,0d5h\ncmp di,44h\njne failed', flags=False) == 'OK'
    report.append('| POP PSW restore omitted before a full flag overwrite | OK | OK |')
    report += ['', 'Passing native variants each complete 128 states (32 PSWs × four word boundaries); negative witnesses stop at the first mismatch.',
               'A FAIL under the deliberately stricter A-observation test is a context requirement, not proof of an application defect.', '']


def main():
    report = ['# XLT86/xlt88 sequence validation', '',
              'Native excerpts and fresh source probes are deliberately distinguished.', '']
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        state_probe(work, report)
        source_probes(work, report)
        if '--operands' in sys.argv[1:]:
            operand_probes(work, report)
        native_probes(work, report)
        contract_probes(work, report)
    result = '\n'.join(report)+'\n'
    paths = [arg for arg in sys.argv[1:] if arg != '--operands']
    if paths:
        Path(paths[0]).write_text(result)
    print(result)


if __name__ == '__main__':
    main()
