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
 mvi a,10h
 call balanced
 jz failed
 cpi 15
 jnz failed
 mvi b,3
 call countdown
 jnz failed
 mvi a,10h
 call indirect
 cpi 15
 jnz failed
 mvi a,10h
 call dispatch
 push psw
 pop b
 mov a,c
 cpi 6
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
balanced: push b
 sui 1
 pop d
 ret
countdown: dcr b
 jnz countdown
 ret
dispatch: lhld vector
 push h
 ret
indirect: sui 1
 ret
vector: dw indirect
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
failed: xra a
 jmp 0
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
    assert repairs(shared.replace('failed: xra a', 'failed: nop')) == 1
    assert repairs(shared.replace('first: nop', 'first: jmp second')) == 0
    assert repairs(shared.replace('call first', 'cz first')) == 0
    assert repairs(shared.replace('jz failed', 'push psw')) == 1
    assert repairs(shared.replace('cpi 15', 'daa')) == 1
    assert repairs(shared.replace('first: nop', 'first: xthl')) == 1
    assert repairs(shared.replace('first: nop', 'first: mov m,a')) == 1
    assert repairs(shared.replace('first: nop', 'first: push b')) == 1
    def stacked(body):
        return repairs(shared.replace('second: sui 1', 'second: ' + body))

    assert stacked('push b\n sui 1\n pop b') == 0
    assert stacked('push h\n push b\n sui 1\n pop d\n pop h') == 0
    assert stacked('push b\n ' * 32 + 'sui 1' + '\n pop b' * 32) == 0
    assert stacked('push b\n ' * 33 + 'sui 1' + '\n pop b' * 33) == 1
    assert stacked('push b\n sui 1\n rz\n pop b') == 1
    assert stacked('push b\n jz skip\n pop b\nskip: sui 1') == 1
    assert stacked('pop b\n push b\n sui 1') == 1
    assert stacked('push b\n sta 1234h\n sui 1\n pop b') == 1
    assert stacked('sui 1\n push psw\n pop b') == 1
    loop = shared.replace('second: sui 1', 'second: dcr b\n jnz second')
    assert repairs(loop) == 0
    assert repairs(loop.replace('jz failed', 'push psw')) == 1
    assert repairs(loop.replace(' end', 'vector: dw second\n end')) == 1
    tail = loop.replace('jnz second', 'jnz again').replace(' end', 'again: jmp second\n end')
    assert repairs(tail) == 0
    assert repairs(tail.replace(' end', 'vector: dw again\n end')) == 1
    assert repairs(shared.replace(' end', 'other: ret\nvector: dw other\n end')) == 0
    assert repairs(shared.replace(' end', 'other: jmp second\nvector: dw other\n end')) == 1
    assert repairs(shared.replace(' end', 'other: ret\nvector: dw other+1\n end')) == 1
    assert repairs(shared.replace(' end', 'other equ $ and 65535\n ret\n end')) == 0
    assert repairs(shared.replace('first: nop', 'other equ $\nfirst: nop')) == 1
    assert repairs(shared.replace(' end', 'other equ $\n ret\n dw other+1\n end')) == 1
    span = 'chars: db 1,2\nlimit: ds 0\n mvi b,limit-chars\n ret\n end'
    assert repairs(shared.replace(' end', span)) == 0
    assert repairs(shared.replace(' end', span.replace('db 1,2', 'nop'))) == 1
    assert repairs(shared.replace(' end', 'vector: dw first\n end')) == 1
    assert repairs(shared.replace(' end', 'vector equ second+1\n end')) == 1
    assert repairs(shared.replace('first: nop', 'first: lxi h,second')) == 1
    assert repairs(shared.replace('first: nop', 'first: call first')) == 1
    assert repairs(shared.replace(' end', 'other: pchl\n end')) == 1
    assert repairs(''' org 100h
second: sui 1
 ret
other: call second
 xra a
 jmp 0
 end
''') == 1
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
