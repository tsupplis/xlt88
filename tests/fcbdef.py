"""Default-FCB native-memory boundary, independent of application names."""
from pathlib import Path
import subprocess
import tempfile
from toolrun import runner, exe


def program(access=''):
    return ''' org 100h
''' + access + ''' lxi d,handle
 mvi c,15
 call service
 cpi 255
 jz failed
 lxi d,handle
 mvi c,16
 call service
 cpi 255
 jz failed
 lxi d,good
 jmp print
failed: lxi d,bad
print: mvi c,9
 call service
 jmp 0
service equ 5+0
handle equ 5ch
good: db 'DEFAULT OK$'
bad: db 'DEFAULT FAILED$'
 end
'''


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    # Z80 absolute pair transfers must follow the same field rules as HL.
    def z80_access(access, private=False, safe=False):
        handle = 'handle' if private else '5ch'
        storage = 'handle: ds 36' if private else ''
        source = work / 'fields.z80'
        output = work / 'fields.asm'
        source.write_text(f'org 100h\nld de,{handle}\nld c,15\ncall 5\n{access}\n'
                          f'jp 0\nwordbuf: dw 0\n{storage}\nend\n')
        output.write_text('preserve')
        result = subprocess.run([str(exe), '--target=msdos', '--dialect=z80', source, output],
                                capture_output=True)
        if safe:
            assert result.returncode == 0, (access, result.stderr)
        else:
            assert result.returncode == 1 and b'FCB analysis' in result.stderr, (access, result.stderr)
            assert output.read_text() == 'preserve'

    for pair in ('bc', 'de', 'sp'):
        for addr in ('67h', '68h', '7fh'):
            z80_access(f'ld ({addr}),{pair}')
            z80_access(f'ld {pair},({addr})')
        for offset in (32,33,34,35):
            inside = offset in (33,34)
            z80_access(f'ld ({0x5c+offset:x}h),{pair}',safe=inside)
            z80_access(f'ld (handle+{offset}),{pair}',private=True,safe=inside)
        z80_access(f'ld {pair},(7eh)', safe=True)
        z80_access(f'ld (66h),{pair}', safe=True)
        z80_access(f'ld (handle-1),{pair}', private=True)
        z80_access(f'ld {pair},(handle-1)', private=True)
    for op in ('rld', 'rrd'):
        for middle in ('cp 0', 'cp b', 'cpl', 'ccf'):
            z80_access(f'ld hl,67h\ninc hl\n{middle}\n{op}')
            z80_access(f'ld hl,67h\ninc hl\n{middle}\ndec hl\n{op}', safe=True)
        z80_access(f'ld hl,67h\ninc hl\n{op}')
        z80_access(f'ld hl,67h\ninc hl\nld bc,(wordbuf)\n{op}')
        z80_access(f'ld hl,66h\n{op}', safe=True)
    z80_access('ld sp,(wordbuf)', private=True)
    z80_access('ld bc,(wordbuf)', private=True, safe=True)
    z80_access('ld de,(handle+33)', private=True, safe=True)

    _, build, execute = runner(work, 'msdos')
    (work / 'input.dat').write_bytes(b'unchanged')
    for flavor in ('nasm', 'asm86', 'masm3', 'drasm86'):
        build('fcbdef', program(' mvi c,15\n adi 5\n lxi h,handle+1\n mov a,m\n'), flavor)
        assert b'DEFAULT OK' in execute('fcbdef', 'input.dat')
        assert b'DEFAULT FAILED' in execute('fcbdef', 'missing.dat')
    assert (work / 'input.dat').read_bytes() == b'unchanged'
    for access in (' lda handle+14\n', ' sta 68h\n', ' lhld handle+11\n',
                   ' lxi h,handle+12\n mov a,m\n',
                   ' lxi h,handle+11\n inx h\n mov a,m\n',
                   ' mvi h,0\n mvi l,68h\n mov a,m\n',
                   ' lxi d,handle+11\n inx d\n ldax d\n',
                   ' lxi h,handle\n lxi b,12\n dad b\n mov a,m\n'):
        for spelling in (access, access.upper()):
            (work / 'unsafe.80').write_text(program(spelling))
            (work / 'keep.asm').write_text('preserve')
            result = subprocess.run([str(exe), '--target=msdos', str(work / 'unsafe.80'),
                                     str(work / 'keep.asm')], capture_output=True)
            assert result.returncode and b'metadata access' in result.stderr, result.stderr
            assert (work / 'keep.asm').read_text() == 'preserve'
    (work / 'unsafe.80').write_text(program().replace('lxi d,handle', 'lxi d,6ch', 1))
    (work / 'keep.asm').write_text('preserve')
    result = subprocess.run([str(exe), '--target=msdos', str(work / 'unsafe.80'),
                             str(work / 'keep.asm')], capture_output=True)
    assert result.returncode and b'mixed with another file object' in result.stderr, result.stderr
    assert (work / 'keep.asm').read_text() == 'preserve'
    # A taken edge can bypass the DE definition without a source label.
    (work / 'unsafe.80').write_text(' jz $+6\n lxi d,5ch\n mvi c,15\n call 5\n jmp 0\n end\n')
    result = subprocess.run([str(exe), '--target=msdos', str(work / 'unsafe.80'),
                             str(work / 'keep.asm')], capture_output=True)
    assert result.returncode and b'proven FCB address' in result.stderr, result.stderr
    assert (work / 'keep.asm').read_text() == 'preserve'
    # A runtime address remains native memory; it is not a CP/M memory view.
    build('rawmem', program(' in 1\n mov l,a\n mvi h,0\n mov a,m\n'), 'nasm')
    print('default FCB: all emitters, names/missing files, explicit field rejection and native-memory boundary passed')
