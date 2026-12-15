"""DOS directory names and first-extent counts with private continuation state."""
from pathlib import Path
import tempfile
from toolrun import runner


def search(function, expected=0, pattern='pattern'):
    setup = f' lxi d,{pattern}\n' if function == 17 else ' lxi d,0\n'
    return setup + f''' mvi c,{function}
 call 5
 cmp l
 jnz failed
 cpi {expected}
 jnz failed
'''


def verify(buffer):
    text = ''
    for offset, byte in enumerate(b'\0S?      DAT'+bytes(3)+b'\x01'+bytes(16)):
        if byte != 63:
            text += f' lda {buffer}+{offset}\n cpi {byte}\n jnz failed\n'
    return text + f''' lda {buffer}+2
 cpi '1'
 jz ok{buffer}
 cpi '2'
 jnz failed
ok{buffer}: nop
'''


program = ' org 100h\n' + search(18, 255)
program += ' lxi d,first\n mvi c,26\n call 5\n' + search(17) + verify('first')
program += ''' mvi a,0
 sta first+1
 sta pattern+1
 lxi d,second
 mvi c,26
 call 5
''' + search(18) + verify('second')
program += ''' lda second+2
 mov b,a
 lda first+2
 cmp b
 jz failed
 lda first+1
 ora a
 jnz failed
''' + search(18, 255) + search(18, 255) + search(17, 255, 'absent') + search(18, 255)
program += ''' lda guard
 cpi 85
 jnz failed
 lda middle
 cpi 170
 jnz failed
 lda after
 cpi 85
 jnz failed
 lda original
 cpi 83
 jnz failed
''' + search(17, 0, 'single') + ''' mvi c,13
 call 5
''' + search(18, 255) + search(17, 0, 'single') + ''' lda 81h
 cpi 'S'
 jnz failed
 lda 82h
 cpi '1'
 jnz failed
 lxi d,good
 jmp print
failed: lxi d,bad
print: mvi c,9
 call 5
 jmp 0
pattern: db 0,'S?      DAT'
original: db 83
absent: db 0,'MISS    DAT'
single: db 0,'S1      DAT'
guard: db 85
first: ds 128
middle: db 170
second: ds 128
after: db 85
good: db 'FIND OK$'
bad: db 'FIND FAILED$'
 end
'''

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    _, build, execute = runner(work, 'msdos')
    contents = {'s1.dat': b'one', 's2.dat': b'two', 's3.txt': b'three'}
    for name, data in contents.items():
        (work/name).write_bytes(data)
    counts = ' org 100h\n'
    patterns = ''
    for i, size in enumerate((0, 1, 128, 129, 16383, 16384, 16385, 65536, 65549)):
        (work/f'f{i}.bin').write_bytes(bytes(size))
        patterns += f"p{i}: db 0,'F{i}      BIN'\n"
        counts += search(17, 0, f'p{i}')
        counts += f' lda 8fh\n cpi {min(128, (size+127)//128)}\n jnz failed\n'
    counts += " lxi d,ok\n mvi c,9\n call 5\nfailed: jmp 0\nok: db 'COUNTS OK$'\n" + patterns + ' end\n'
    for flavor in ('nasm', 'asm86', 'masm3', 'drasm86'):
        build('records', counts, flavor)
        assert execute('records') == b'COUNTS OK', flavor
        build('dosfind', program, flavor)
        result = execute('dosfind')
        assert result == b'FIND OK', (flavor, result)
        assert all((work/name).read_bytes() == data for name, data in contents.items())
        print(flavor, 'wildcard, filename slot, DMA change, missing, exhausted and reset passed', flush=True)
