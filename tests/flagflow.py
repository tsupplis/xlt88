"""Execute dead-flag optimisations and paths where auxiliary carry stays live."""
from pathlib import Path
import tempfile
from toolrun import runner
source = ''' org 100h
 lxi h,55d7h
 push h
 pop psw
 push psw
 jnc failed
 mvi a,0
 pop b
 mov a,b
 cpi 55h
 jnz failed
 mov a,c
 cpi 0d7h
 jnz failed
 push h
 pop psw
 cpi 55h
 jnz failed
 push h
 pop psw
 mvi a,0
 aci 0
 cpi 1
 jnz failed
 mvi a,8
 mvi e,0
 ana e
 push psw
 pop d
 mov a,e
 cpi 56h
 jnz failed
 lxi d,0a53ch
 mvi a,9
 adi 1
 daa
 cpi 10h
 jnz failed
 ani 1
 push psw
 pop b
 mov a,c
 cpi 46h
 jnz failed
 mov a,d
 cpi 0a5h
 jnz failed
 mov a,e
 cpi 3ch
 jnz failed
 mvi a,10h
 sui 1
 call middle
 cpi 15
 jnz failed
 mvi a,10h
 sui 1
 call middle
 push psw
 pop b
 mov a,c
 cpi 6
 jnz failed
 lxi h,1234h
 mvi a,10h
 sui 1
 call pure
 cpi 15
 jnz failed
 mvi a,10h
 sui 1
 call pure
 push psw
 pop b
 mov a,c
 cpi 6
 jnz failed
 mov a,b
 cpi 15
 jnz failed
 mov a,l
 cpi 36h
 jnz failed
 mvi a,10h
 call inner
 cpi 15
 jnz failed
 call outer
 push psw
 pop b
 mov a,c
 cpi 6
 jnz failed
 mov a,b
 cpi 15
 jnz failed
 lxi h,8000h
 mvi a,10h
 sui 1
 dcx h
 push psw
 pop b
 mov a,c
 cpi 6
 jnz failed
 mov a,b
 cpi 15
 jnz failed
 mov a,h
 cpi 7fh
 jnz failed
 mov a,l
 cpi 0ffh
 jnz failed
 mvi a,10h
 sui 1
 jz failed
 cpi 15
 jnz failed
 mvi a,10h
 sui 1
 jnz observe
 ora a
observe: push psw
 pop b
 mov a,c
 ani 10h
 jnz failed
 lxi h,1234h
 mvi a,0
 cpi 0
 stc
 inx h
 dcx h
 push psw
 pop b
 mov a,c
 cpi 87
 jnz failed
 mov a,l
 cpi 34h
 jnz failed
 mvi a,0ffh
 ani 15
 cpi 15
 jnz failed
 lxi d,good
 mvi c,9
 call 5
 jmp 0
failed: lxi d,bad
 mvi c,9
 call 5
 jmp 0
middle: cnz neutral
 ret
neutral: nop
 ret
pure: inx h
 jmp pureend
pureend: rz
 ret
outer: mvi a,10h
inner: sui 1
 rnz
 ret
good: db 'FLAGS OK$'
bad: db 'FLAGS FAILED$'
 end
'''
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    _, build, _ = runner(work, 'cpm86')
    # Two distinct entries share a conditional return. The first caller
    # observes Z, the second replaces every flag before any observation.
    shared = ''' org 100h
 mvi a,10h
 call first
 jz failed
 mvi a,10h
 call second
 cpi 15
 jnz failed
 jmp 0
failed: jmp 0
first: nop
second: sui 1
 rnz
 ret
 end
'''
    def repairs(text):
        build('shared', text, 'nasm')
        return (work/'shared.asm').read_text().lower().split('$second:')[1].count('xor ah, 10h')

    assert repairs(shared) == 0
    assert repairs(shared.replace('first: nop', 'first: jmp second')) == 0
    assert repairs(shared.replace('call first', 'cz first')) == 0
    assert repairs(shared.replace('jz failed', 'push psw')) == 1
    assert repairs(shared.replace('cpi 15', 'daa')) == 1
    assert repairs(shared.replace('first: nop', 'first: xthl')) == 1
    assert repairs(shared.replace('first: nop', 'first: mov m,a')) == 1
    assert repairs(shared.replace('first: nop', 'first: push b')) == 1
    assert repairs(shared.replace(' end', 'vector: dw first\n end')) == 1
    assert repairs(shared.replace(' end', 'other: pchl\n end')) == 1
    build('dead', ''' org 100h
 push psw
 jnz skip
 mvi a,1
skip: pop psw
 cpi 1
 pop psw
 xra a
 ana e
 push psw
 pop d
 mvi a,2
 ret
 end
''', 'nasm')
    code = (work/'dead.asm').read_text().lower()
    assert code.count('xchg al, ah') == 3, code
    assert 'push dx' not in code and 'pop dx' in code, code
    assert code.count('sahf') == 1, code
    for target in ('msdos', 'cpm86'):
        _, build, execute = runner(work, target)
        for flavor in ('nasm', 'asm86', 'masm3', 'drasm86'):
            build('flags', source, flavor)
            output = execute('flags')
            assert b'FLAGS OK' in output and b'FAILED' not in output, output
            print(target, flavor, 'dead flags and branch-to-PSW preservation passed', flush=True)
