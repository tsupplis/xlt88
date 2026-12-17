"""DOS sequential and random I/O and file size with CP/M record fields."""
import os
from pathlib import Path
import subprocess
import tempfile
from toolrun import runner, exe


def call(function, status=None):
    text = f' lxi d,file\n mvi c,{function}\n call 5\n'
    if status is not None:
        text += f' cmp l\n jnz failed\n cpi {status}\n jnz failed\n'
    return text


def fixture(body, default):
    setup = '' if default else ' lxi h,5ch\n lxi d,file\n call name\n'
    storage = 'file equ 5ch\n' if default else 'file: ds 36\n'
    return ' org 100h\n' + setup + body + ''' lxi d,good
 jmp print
failed: lxi d,bad
print: mvi c,9
 call 5
 jmp 0
name: mvi b,12
next: mov a,m
 stax d
 inx h
 inx d
 dcr b
 jnz next
 ret
good: db 'FILE OK$'
bad: db 'FILE FAILED$'
''' + storage + 'buffer: ds 128\n end\n'


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    _, build, execute = runner(work, 'msdos')
    for flavor in ('nasm', 'asm86', 'masm3', 'drasm86'):
        for default in (False, True):
            # Read a nonzero record into the DMA. Write it beyond EOF and
            # verify the entire file, then overwrite without clearing data.
            for position in (0, 1, 4, 129):
                path = work/'gap.dat'
                original = b'X'*128 + b'Y'*128
                path.write_bytes(original)
                body = call(15, 0) + ' lxi d,buffer\n mvi c,26\n call 5\n' + call(20, 0)
                body += f' mvi a,{position}\n sta file+33\n xra a\n sta file+34\n sta file+35\n'
                body += call(40, 0) + f' lda file+33\n cpi {position}\n jnz failed\n'
                body += call(33, 0) + ' lda buffer\n cpi 88\n jnz failed\n' + call(16, 0)
                build('gap', fixture(body, default), flavor)
                assert b'FILE OK' in execute('gap','gap.dat'), (flavor, default, position)
                start = position*128
                expected = original[:start].ljust(start,b'\0') + b'X'*128 + original[start+128:]
                assert path.read_bytes() == expected, (flavor, default, position, path.stat().st_size)
            body = call(15, 0) + ' lxi h,3\n shld file+33\n mvi a,1\n sta file+35\n'
            body += call(40, 6) + call(16, 0)
            build('limit', fixture(body, default), flavor)
            assert b'FILE OK' in execute('limit', 'gap.dat') and path.read_bytes() == expected
            for length in (None, 0, 1, 127, 128, 129, 129 * 128, 65536 * 128 + 1):
                path = work / 'size.dat'
                path.unlink(missing_ok=True)
                if length is not None:
                    with path.open('wb') as stream:
                        stream.truncate(length)
                count = 0 if length is None else (length + 127) // 128
                body = call(35)
                for offset in range(3):
                    body += f' lda file+{33 + offset}\n cpi {(count >> (8 * offset)) & 255}\n jnz failed\n'
                body += f' lhld file+33\n mov a,l\n cpi {count & 255}\n jnz failed\n'
                build('size', fixture(body, default), flavor)
                output = execute('size', 'size.dat')
                assert b'FILE OK' in output, (flavor, default, length, output)
                assert (path.stat().st_size == length) if length is not None else not path.exists()
            if default:
                # A failed size lookup must clear a previously nonzero count.
                path = work / 'vanish.dat'
                path.write_bytes(b'one record')
                body = call(35) + ' lda file+33\n cpi 1\n jnz failed\n'
                body += call(19, 0) + call(35)
                for offset in range(33, 36):
                    body += f' lda file+{offset}\n ora a\n jnz failed\n'
                build('vanish', fixture(body, default), flavor)
                assert b'FILE OK' in execute('vanish', 'vanish.dat')
                assert not path.exists()
            for position in (0, 129):
                data = b''.join(bytes([i % 251]) * 128 for i in range(position + 3))
                path = work / 'write.dat'
                path.write_bytes(data)
                body = call(15, 0) + ' lxi d,buffer\n mvi c,26\n call 5\n'
                body += call(20, 0) * position + call(36)
                body += call(20, 0) * 2 + call(34, 0) * 2
                if os.environ.get('DOS_RSEQ') == '1':
                    body += call(20, 0)
                    body += f' lda buffer\n cpi {(position + 1) % 251}\n jnz failed\n'
                body += call(16, 0)
                build('random', fixture(body, default), flavor)
                output = execute('random', 'write.dat')
                assert b'FILE OK' in output, (flavor, default, position, output)
                start = position * 128
                expected = data[:start] + data[start + 128:start + 256] + data[start + 128:]
                assert path.read_bytes() == expected, (flavor, default, position)
        print(flavor, 'private/default FCB: random overwrite/bookmark/extent and size/missing/24-bit count passed', flush=True)
        # A size query must leave the open handle and current position intact.
        # Check both directions across a 16 KiB extent and rewind explicitly.
        path = work / 'seq.dat'
        data = bytes(i % 251 for i in range(128 * 129 + 1))
        path.write_bytes(data)
        body = call(15, 0) + ' lxi d,buffer\n mvi c,26\n call 5\n'
        body += ' mvi a,127\n sta file+32\n' + call(20, 0)
        body += ' lda file+12\n cpi 1\n jnz failed\n lda file+32\n ora a\n jnz failed\n'
        body += call(35) + ' lhld file+33\n mov a,l\n cpi 130\n jnz failed\n mov a,h\n ora a\n jnz failed\n'
        body += ' lda file+35\n ora a\n jnz failed\n' + call(20, 0)
        body += f' lda buffer\n cpi {data[16384]}\n jnz failed\n' + call(20, 0) + call(20, 1)
        body += ' lda file+32\n cpi 2\n jnz failed\n xra a\n sta file+12\n sta file+32\n'
        body += call(20, 0) + ' lda buffer\n ora a\n jnz failed\n' + call(16, 0)
        build('seq', fixture(body, False), flavor, sequential=True)
        assert b'FILE OK' in execute('seq', 'seq.dat') and path.read_bytes() == data
        print(flavor, 'separate DOS FCB: extent, size during read, partial record, EOF and rewind passed', flush=True)

        # Cross 32 extents so BDOS advances S2. A size query must preserve
        # that position, but reopening with EX=CR=0 must return to record 0.
        path = work / 'reopen.dat'
        data = b'A'*128 + bytes(4095*128) + b'Z'*128
        path.write_bytes(data)
        dma = ' lxi d,buffer\n mvi c,26\n call 5\n'
        body = call(15, 0) + dma + ' lxi b,4096\nmore: push b\n' + call(20, 0)
        body += ' pop b\n dcx b\n mov a,b\n ora c\n jnz more\n'
        body += call(35) + call(20, 0) + " lda buffer\n cpi 'Z'\n jnz failed\n" + call(16, 0)
        body += ' xra a\n sta file+12\n sta file+32\n' + call(15, 0) + call(20, 0)
        body += " lda buffer\n cpi 'A'\n jnz failed\n" + call(16, 0)
        build('reopen', fixture(body, False), flavor, sequential=True)
        output = execute('reopen', path.name, timeout=6)
        assert b'FILE OK' in output and path.read_bytes() == data, (flavor, output)

        # MAKE also owns S2. A stale high extent must not create a hole.
        path = work / 'create.dat'
        path.unlink(missing_ok=True)
        body = ' mvi a,1\n sta file+14\n' + call(22, 0) + dma
        body += " lxi h,buffer\n mvi b,128\nfill: mvi m,'Z'\n inx h\n dcr b\n jnz fill\n"
        body += call(21, 0) + call(16, 0)
        build('create', fixture(body, False), flavor, sequential=True)
        output = execute('create', path.name, timeout=6)
        assert b'FILE OK' in output and path.read_bytes() == b'Z'*128, (flavor, output, path.stat().st_size)
        print(flavor, 'separate DOS FCB: reopen after 4097 records and single-record create passed', flush=True)

    for text in (fixture(call(35), False).replace('ds 36', 'ds 33'),
                 fixture(call(15), False).replace('ds 36', 'ds 32'),
                 fixture(call(15), True), fixture(call(33), False),
                 fixture(call(15), False).replace('mvi c,15', 'mvi c,15\n inx d')):
        (work / 'bad.80').write_text(text)
        (work / 'keep.asm').write_text('preserve')
        result = subprocess.run([str(exe), '--dos-sequential', str(work/'bad.80'),
                                 str(work/'keep.asm')], capture_output=True)
        assert result.returncode and b'FCB' in result.stderr, result.stderr
        assert (work / 'keep.asm').read_text() == 'preserve'
    # Reading across the random-field boundary or writing incompatible fields
    # must remain an atomic rejection on either storage path.
    for default in (False, True):
        for access in (' lhld file+35\n', ' lda file+32\n', ' sta file+14\n',
                       ' shld file+35\n', ' shld file+32\n', ' sta file+32\n'):
            text = fixture(call(35) + access, default)
            (work / 'bad.80').write_text(text)
            (work / 'keep.asm').write_text('preserve')
            result = subprocess.run([str(exe), '--target=msdos', str(work / 'bad.80'),
                                     str(work / 'keep.asm')], capture_output=True)
            assert result.returncode and b'FCB' in result.stderr, result.stderr
            assert (work / 'keep.asm').read_text() == 'preserve'

    for default in (True,False):
        setup = 'file equ 5ch\n' if default else ' ld hl,5ch\n ld de,file\n call name\n'
        program = ' org 100h\n'+setup+""" ld de,file
 ld c,15
 call 5
 ld bc,1
 ld (file+33),bc
 ld de,0
 ld (file+34),de
 ld de,dma
 ld c,26
 call 5
 ld de,file
 ld c,33
 call 5
 or a
 jp nz,0
 ld a,(dma)
 ld e,a
 ld c,2
 call 5
 jp 0
"""
        if not default:
            program += """name: ld b,12
again: ld a,(hl)
 ld (de),a
 inc hl
 inc de
 dec b
 jp nz,again
 ret
file: ds 36
"""
        program += 'dma: ds 128\n end\n'
        (work/'pair.dat').write_bytes(b'A'*128+b'B'*128)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            build('zpair',program,flavor,'z80')
            assert execute('zpair','pair.dat',timeout=5).strip() == b'B'
        for field in (32,35):
            (work/'bad.z80').write_text(program.replace('file+33','file+'+str(field)))
            result = subprocess.run([exe,'--dialect=z80','--target=msdos',work/'bad.z80',
                                     work/'keep.asm'],capture_output=True,timeout=5)
            assert result.returncode and b'FCB' in result.stderr, result.stderr
            assert (work/'keep.asm').read_text() == 'preserve'
