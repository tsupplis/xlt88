"""Execute dead-flag optimisations and paths where auxiliary carry stays live."""
from pathlib import Path
import re
import tempfile
from arith import reference
from toolrun import runner
source = ''' org 100h
 lxi h,100h
 lxi d,101h
 mov c,l
 mov b,h
 mov a,c
 sub e
 mov c,a
 mov a,b
 sbb d
 mov b,a
 jnc wordfail
 cpi 0ffh
 jnz failed
 mov a,c
 ana b
 cpi 0ffh
 jnz failed
 mvi l,0ffh
 mov a,l
 add e
 mov l,a
 mov a,h
 adc d
 mov h,a
 jc wordfail
 cpi 3
 jnz failed
 mov a,l
 cpi 0
 jnz failed
 lxi d,1000h
 lxi h,100h
 call cmpfull
 push psw
 pop b
 mov a,b
 cpi 10h
 jnz failed
 mov a,c
 cpi 6
 jnz failed
 lxi d,1200h
 lxi h,1201h
 call cmpfull
 push psw
 pop b
 mov a,b
 cpi 0
 jnz failed
 mov a,c
 cpi 87h
 jnz failed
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
; Only carry matters on the word arithmetic failure edges. Discard
; the remaining flags before BDOS without changing the other paths.
wordfail: xra a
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
cmpfull: mov a,d
 cmp h
 rnz
 mov a,e
 cmp l
 ret
vector: dw indirect
good: db 'FLAGS OK$'
bad: db 'FLAGS FAILED$'
 end
'''
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    _, build, _ = runner(work, 'cpm86')
    def emitted(body):
        build('words', ' org 100h\n' + body + '\n end\n', 'nasm')
        return (work/'words.asm').read_text().lower()

    service = ' sui 1\n mvi c,2\n call 5\n'
    assert 'xor ah' not in emitted(service + ' xra a\n ret')
    assert 'xor ah' in emitted(service + ' push psw\n ret')
    assert 'xor ah' in emitted(' sui 1\n call 5\n xra a\n ret')
    assert 'xor ah' not in emitted(' sui 1\n call finish\n push psw\n ret\nfinish: jmp 0')
    assert 'xor ah' in emitted(' sui 1\n call finish\n push psw\n ret\nfinish: jz 0\n ret')
    exit_call = ' mov d,b\n call finish\n ret\nfinish: jmp 0'
    assert 'mov dh, ch' not in emitted(exit_call)
    assert 'mov dh, ch' in emitted(exit_call.replace('jmp 0','jz 0\n ret'))
    assert 'mov dh, ch' in emitted(exit_call.replace('jmp 0','mov a,d\n sta byte1\n jmp 0\nbyte1: db 0'))
    restore_service = ' mvi c,2\n call 5\n pop h\n pop psw\n ret'
    other = restore_service.replace('c,2', 'c,5')
    shared = emitted(restore_service + '\n' + other)
    assert shared.count('push es') == shared.count('pop es') == 1 and 'jmp l@spw' in shared, shared
    for changed in (other.replace('pop h', 'pop d'), other.replace('c,5', 'c,6'),
                    other.replace(' pop h', 'entry: pop h'), ' org 300h\n' + other):
        assert 'jmp l@spw' not in emitted(restore_service + '\n' + changed)

    for pair, reg in [('b','cx'), ('d','dx')]:
        code = emitted(f' lxi {pair},0\n dad {pair}\n ret')
        assert 'add bx,' not in code and 'clc' in code and f'mov {reg}, 0' in code, code
        assert 'add bx,' in emitted(f' lxi {pair},0\nother: dad {pair}\n ret')
    for body in (' mvi b,12h\n mvi c,34h', ' mvi c,34h\n mvi b,12h'):
        assert 'mov cx, ' in emitted(body+'\n ret')
        assert 'mov cx, ' not in emitted(body.replace('\n','\nentry:')+'\n ret')
    for pair, reg in [('sp','sp'), ('b','cx'), ('d','dx')]:
        code = emitted(f' lxi h,0\n dad {pair}\n ret')
        assert f'mov bx, {reg}' in code and 'clc' in code and 'lahf' not in code, code
    for body in (' lxi h,1\n dad sp', ' lxi h,0\ninner: dad sp', ' lxi h,0\n dad h'):
        assert 'add bx,' in emitted(body+'\n ret')
    for pair, reg in [('h','bx'), ('d','dx'), ('b','cx')]:
        clear = f' xor {reg}, {reg}'
        assert clear.strip() in emitted(f' lxi {pair},0\n xra a\n ret')
        assert clear.strip() not in emitted(f' lxi {pair},0\n push psw\n ret')
    copy_flags = ''' org 100h
 lxi d,0abcdh
 lxi h,55d7h
 push h
 pop psw
 lxi h,0
 dad d
 stc
 lxi b,0
 dad b
 push psw
 pop b
 mov a,c
 cpi 0d6h
 jnz fail
 mov a,b
 cpi 55h
 jnz fail
 mov a,h
 cpi 0abh
 jnz fail
 mov a,l
 cpi 0cdh
 jnz fail
 mvi e,89
 mvi c,2
 call 5
fail: jmp 0
 end
'''
    pair = ' mov a,l\n sub e\n mov l,a\n mov a,h\n sbb d\n mov h,a\n'
    assert 'sub bx, dx' in emitted(pair + ' cpi 1\n ret')
    assert 'add bx, dx' in emitted(pair.replace('sub', 'add').replace('sbb', 'adc') + ' cpi 1\n ret')
    for observe in (' push psw', ' jz clear', ' jpe clear', ' daa'):
        assert 'sub bx, dx' not in emitted(pair + observe + '\nclear: xra a\n ret')
    assert 'sub bx, dx' in emitted(pair + ' jm clear\nclear: xra a\n ret')
    assert 'sub bx, dx' not in emitted(pair.replace(' sub e', 'inner: sub e') + ' cpi 1')
    assert 'sub bx, dx' not in emitted(' jz 104h\n' + pair + ' cpi 1')
    assert 'mov cx, bx' in emitted(' mov b,h\n mov c,l\n ret')
    assert 'mov cx, bx' not in emitted(' mov b,h\nother: mov c,l\n ret')
    assert 'mov cx, bx' not in emitted(' mov b,l\n mov c,h\n ret')
    chain = ' mov b,d\n mov c,b\n mov d,c\n push b\n push d\n pop h\n pop b\n ret'
    assert 'mov dh, cl' not in emitted(chain)
    assert 'mov dh, cl' in emitted(chain.replace(' mov d,c', ' inr c\n mov d,c'))
    assert 'mov dh, cl' in emitted(' jz other\n'+chain.replace(' mov d,c','other: mov d,c'))
    compare = 'compare: mov a,d\n cmp h\n rnz\n mov a,e\n cmp l\n ret'
    def comparison(use, routine=compare):
        return emitted(' call compare\n' + use + '\nclear: xra a\n jmp 0\n' + routine)

    assert 'cmp dx, bx' in comparison(' jc clear')
    # A dead copy into B is removable. An observable use of A is not.
    assert 'cmp dx, bx' in comparison(' mov b,a')
    assert 'cmp dx, bx' not in comparison(' mov b,a\n push b')
    assert 'cmp dx, bx' not in comparison(' jpe clear')
    low = 'compare: mov a,e\n cmp l\n rnz\n mov a,d\n cmp h\n ret'
    assert 'cmp dx, bx' not in comparison(' jc clear', low)
    assert 'cmp dx, bx' in comparison(' jz clear', low)
    assert 'cmp dx, bx' not in comparison(' jc clear\n call compare\n push psw')
    observed = comparison(' push psw')
    assert 'cmp dx, bx' not in observed and observed.count('xor ah, 10h') == 1
    split = compare.replace(' mov a,e', 'inner: mov a,e')
    # The second entry must remain callable. Only the repair and RET
    # may be shared between the two independent byte comparisons.
    code = comparison(' push psw', split)
    repair = re.search(r'(l@ac\d+):\s+lahf\s+xor ah, 10h\s+sahf\s+ret', code)
    assert repair and code.count('xor ah, 10h') == 1, code
    assert 'cmp al, bh' in code.split(repair[0])[0]
    assert 'cmp al, bl' in code.split('$inner:')[1] and 'jmp '+repair[1] in code.split('$inner:')[1]
    assert 'cmp dh, bh' in emitted(' mov a,d\n cmp h\n mvi a,1\n ret')
    assert 'cmp dh, bh' not in emitted(' mov a,d\n cmp h\n ret')
    assert 'cmp dh, 0' in emitted(' mov a,d\n ora a\n mvi a,1\n ret')
    assert 'cmp dh, dh' not in emitted(' mov a,d\n cmp a\n ret')
    saved = ' sui 1\n push psw\n'
    assert 'sahf' not in emitted(saved + ' xra a\n ret')
    assert 'sahf' in emitted(saved + ' aci 0\n ret')
    assert 'sahf' in emitted(saved.replace(' push', 'save: push') + ' xra a\n ret')
    code = emitted('loop1: dcr b\n jnz loop1\n ret')
    assert code.index('jnz $loop1') < code.index('xor ah, 10h'), code
    code = emitted(' sui 1\n jz save\n xra a\nsave: push psw\n ret')
    assert code.index('xor ah, 10h') < code.index('jz $save'), code
    assert 'xor ah' not in emitted(' sui 1\n mov d,a\n daa\n ret')
    assert 'xor ah' in emitted(' sui 1\nother: daa\n ret')
    assert 'xor ah' in emitted(' sui 1\n call leaf\n daa\n ret\nleaf: ret')
    # Only inverted callers enter the shared correction. A skipped call
    # with a subsequent PSW consumer still needs its own inline correction.
    ac_calls = ''' mvi a,9
 sui 1
 cnz capture
 mov a,c
 ani 10h
 jz failed
 mvi a,10h
 sui 1
 call capture
 mov a,c
 ani 10h
 jnz failed
 mvi a,8
 adi 0
 call capture
 mov a,c
 ani 10h
 jnz failed
 mvi a,9
 sui 1
 cz capture
 push psw
 pop b
 mov a,c
 ani 10h
 jz failed
 mvi c,2
 mvi e,89
 call 5
failed: jmp 0
capture: push psw
 pop b
 ret'''
    code = emitted(ac_calls)
    assert code.count('call l@acall') == 2 and code.count('call $capture') == 2, code
    assert code.count('xor ah, 10h') == 2, code
    for boundary in ('nop', 'ret\nalias:', 'ret\n org 300h'):
        assert 'l@acall' not in emitted(ac_calls.replace('failed: jmp 0', 'failed: ' + boundary))
    ac_branches = ''' mvi a,10h
 call probe
 mov a,c
 cpi 56h
 jnz fail
 mvi a,0
 call probe
 mov a,c
 cpi 87h
 jnz fail
 mvi a,2
 call probe
 mov a,c
 cpi 2
 jnz fail
 mvi c,2
 mvi e,89
 call 5
fail: jmp 0
probe: cpi 10h
 jz capture
 cpi 1
 jc capture
 adi 0
 jmp capture
capture: push psw
 pop b
 ret'''
    code = emitted('probe:' + ac_branches.split('probe:')[1])
    assert code.count('xor ah, 10h') == 1 and 'jmp $capture' in code, code
    backward = ac_branches.replace(' cpi 1\n jc capture\n adi 0\n jmp capture',
                                   ' jmp again') + '''
again: cpi 1
 push d
 pop d
 jc capture
 adi 0
 jmp capture'''
    code = emitted(backward).split('$probe:')[1]
    assert code.count('xor ah, 10h') == 1, code
    mixed_calls = ' cpi 1\n call cap\n ret\ncap: push psw\n pop b\n ret\nback: cpi 2\n call cap\n ret'
    calls = emitted(mixed_calls)
    assert calls.count('call l@acall') == 2, calls
    assert 'l@acall' not in emitted(mixed_calls.replace(' cpi 1',' adi 1'))
    # No END directive and no fall-through instruction to inspect.
    final_branch = mixed_calls.rsplit(' call cap', 1)[0] + ' jz cap\n'
    build('lastjump', ' org 100h\n'+final_branch, 'nasm')
    assert 'jz $cap' in (work/'lastjump.asm').read_text().lower()
    mixed = ' cpi 1\n jz capture\n cpi 2\n call capture\n ret\ncapture: push psw\n pop b\n ret'
    assert emitted(mixed).count('xor ah, 10h') == 1
    # A skipped branch with a live AC cannot defer the correction to capture.
    live_skip = mixed.replace(' cpi 2', ' push psw\n pop d\n cpi 2')
    code = emitted(live_skip)
    assert code.count('xor ah, 10h') == 2 and 'jz $capture' in code, code
    for boundary in ('nop', 'ret\nalias:', 'ret\n org 300h'):
        assert 'l@acall' not in emitted(mixed.replace(' ret\ncapture:', ' '+boundary+'\ncapture:'))
    code = emitted(' inx h\n mov c,l\n dcx d\n ret')
    assert code.count('lahf') == code.count('sahf') == 1 and 'mov cl, bl' in code
    for action in ('push', 'pop'):
        copy = f' {action} psw\n mov d,a\n xra a\n ret'
        assert 'mov dh, ah' in emitted(copy)
        assert 'mov dh, ah' not in emitted(copy.replace(' mov', 'other: mov'))
        assert 'mov dh, ah' not in emitted(copy.replace(' xra a', ' adi 1'))
    assert 'mov dh, ah' not in emitted(' pop psw\n mov d,a\n mvi a,0\n aci 0\n ret')
    load = ' lhld cell\n xchg\n lxi h,0\n ret\ncell: dw 1234h'
    assert 'mov dx, [' in emitted(load)
    assert 'xchg bx, dx' in emitted(load.replace(' lxi h,0', ' mov a,l'))
    assert 'xchg bx, dx' in emitted(load.replace(' xchg', 'entry: xchg'))
    for middle, op in (('dad h', 'add dx, dx'), ('dad d', 'add dx, bx'),
                       ('dad b', 'add dx, cx'), ('dad sp', 'add dx, sp'),
                       ('lhld cell', 'mov dx, ['), ('shld cell', '], dx'),
                       ('lxi h,5', 'mov dx, 5')):
        body = ' xchg\n '+middle+'\n xchg\n ret\ncell: dw 1234h'
        code = emitted(body)
        assert op in code and 'xchg bx, dx' not in code, code
        assert 'xchg bx, dx' in emitted(body.replace('\n '+middle, '\nentry: '+middle))
        assert 'xchg bx, dx' in emitted(body.replace('\n xchg', '\nentry: xchg'))
    assert 'xchg bx, dx' not in emitted(' xchg\n xchg\n ret')
    assert 'xchg bx, dx' in emitted(' xchg\n lhld $\n xchg\n ret')
    assert 'shr al' not in emitted(' pop psw\n aci 0\n ret')
    assert 'shr al' not in emitted(' pop psw\n mvi a,0\n daa\n ret')
    restore = ' pop h\n pop d\n pop b\n pop psw\n ret'
    assert 'jmp l@psw' in emitted(restore + '\n' + restore)
    assert 'jmp l@psw' not in emitted(restore + '\n org 300h\n' + restore)
    labeled = emitted(restore + '\n' + restore.replace(' pop psw', 'entry: pop psw'))
    assert 'pop cx' in labeled.split('$entry:')[0].split('ret')[1]
    # A copy is redundant only when both sides agree at the join and the
    # called routine cannot change either side. Discarding the second copy
    # must keep the original destination live through the call.
    join = ''' mov b,d
 jz joined
 nop
joined: call outer
 mov d,b
 mvi b,0
 ret
outer: call leaf
 ret
leaf: inr h
 ret'''
    assert 'mov dh, ch' not in emitted(join)
    assert 'mov ch, dh' in emitted(join.replace(' mvi b,0', ' nop'))
    for changed in (join.replace(' nop', ' inr d'), join.replace('inr h', 'inr b'),
                    join.replace('inr h', 'lxi d,3'), join.replace('inr h', 'xchg'),
                    join.replace('inr h', 'sta 1234h'), join + '\nvector: dw joined',
                    join.replace(' mov d,b', ' mov d,b\n inr b\n jnz joined')):
        assert 'mov dh, ch' in emitted(changed), changed
    overwritten = ' mov d,b\n jc next\n nop\nnext: call put\n ret\nput: mvi d,7\n ret'
    assert 'mov dh, ch' not in emitted(overwritten)
    assert 'mov dh, ch' in emitted(overwritten.replace('call put', 'cz put'))
    assert 'mov dh, ch' in emitted(overwritten.replace(' nop', ' mov a,d'))
    assert 'mov dh, ch' not in emitted(' mov d,b\n mov h,d\n mvi h,3\n mvi d,4\n ret')
    assert 'mov al,' in emitted(' lda cell\n mov h,a\n ret\ncell: db 5')
    assert 'mov al, dh' in emitted(' mov a,d\n stax b\n ret')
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
    # Exiting does not consume flags. An actual observer still needs AC.
    assert repairs(shared.replace('failed: xra a', 'failed: nop')) == 0
    assert repairs(shared.replace('failed: xra a', 'failed: push psw')) == 1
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
    # Every continuation kills A and all flags except the tested C/Z.
    # Distinguish high-byte ordering, a low-byte borrow and equality.
    short = ' org 100h\n'
    for lhs, rhs, reject in ((0x100, 0xff, 'jc'), (0x1200, 0x1201, 'jnc'),
                             (0xffff, 0xffff, 'jnz'), (0x100, 0, 'jz')):
        short += f' lxi d,{lhs}\n lxi h,{rhs}\n call compare\n {reject} failed\n xra a\n'
    short += ''' lxi d,good
 jmp report
failed: xra a
 lxi d,bad
report: mvi c,9
 call 5
 jmp 0
''' + compare + '''
good: db 'WORDS OK$'
bad: db 'WORDS FAILED$'
 end
'''
    # Capture both A and the complete PSW before checking the result.
    delayed = [' org 100h']
    def observe(value, flags):
        delayed.extend([' push psw', ' pop b', f' cpi {value}', ' jnz failed',
                        ' mov a,c', f' cpi {flags}', ' jnz failed'])

    for lhs, rhs, entry in ((0x1000, 0x0100, 'compare'), (0x1200, 0x1201, 'compare'),
                            (0x127f, 0x347e, 'inner')):
        delayed += [f' lxi d,{lhs}', f' lxi h,{rhs}', ' call '+entry]
        shift = 8 if entry == 'compare' and lhs >> 8 != rhs >> 8 else 0
        observe(*reference('cmp', (lhs >> shift) & 255, (rhs >> shift) & 255, 2))
    for a, b in ((0, 1), (0x11, 1), (0x10, 0x0f), (0x9a, 0), (0xff, 0x60)):
        delayed += [f' mvi a,{a}', f' sui {b}', ' mov d,a', ' daa']
        result, flags = reference('sub', a, b, 2)
        observe(*reference('daa', result, 0, flags))
    delayed += [' mvi a,17', ' mvi b,3', ' stc', 'again: dcr b', ' jnz again',
                ' inx h', ' mov d,l', ' dcx h']
    observe(17, reference('dcr', 1, 0, 3)[1])
    # Keep HL and all non-carry flags live. Check both carry outcomes
    # and distinguish the exchanged source from the destination.
    for pair, result in (('b', 0x8002), ('d', 0x9235), ('h', 0x10002)):
        delayed += [' lxi h,55d7h', ' push h', ' pop psw', ' lxi h,1234h',
                    ' lxi d,8001h', ' lxi b,1', ' xchg', ' dad '+pair, ' xchg']
        observe(0x55, 0xd6 | (result >> 16))
        for reg, expected in (('d', result >> 8 & 255), ('e', result & 255),
                              ('h', 0x12), ('l', 0x34)):
            delayed += [' mov a,'+reg, f' cpi {expected}', ' jnz failed']
    delayed += [' xchg', ' lhld srcword', ' xchg', ' xchg', ' shld dstword', ' xchg',
                ' mov a,h', ' cpi 12h', ' jnz failed', ' mov a,l', ' cpi 34h', ' jnz failed',
                ' lhld dstword', ' xchg', ' lxi h,0', ' mov a,d', ' cpi 0abh', ' jnz failed',
                ' mov a,e', ' cpi 0cdh', ' jnz failed', ' lda guard', ' cpi 42', ' jnz failed']
    delayed += [' lxi d,good', ' jmp report', 'failed: lxi d,bad', 'report: mvi c,9',
                ' call 5', ' jmp 0', split, 'srcword: dw 0abcdh', 'dstword: dw 0', 'guard: db 42',
                "good: db 'AC OK$'", "bad: db 'AC FAILED$'", ' end']
    # A carry-only return must never become the shared full PSW restore.
    # Change the pop order in the last routine so only its suffix matches.
    saves = ' push d\n push b\n push d\n push h\n'
    transfers = ''' org 100h
 lxi b,1235h
 lxi d,55d7h
 lxi h,789ah
 call first
 mvi a,0
 aci 0
 cpi 1
 jnz failed
 call second
 push psw
 pop b
 cpi 55h
 jnz failed
 mov a,c
 cpi 0d7h
 jnz failed
 call third
 push psw
 mov e,a
 mvi a,0
 aci 0
 cpi 1
 jnz failed
 pop psw
 mov d,a
 xra a
 mov a,d
 cpi 55h
 jnz failed
 cmp e
 jnz failed
 lxi d,55d7h
 call fourth
 jnc failed
 cpi 55h
 jnz failed
 mov a,d
 cpi 78h
 jnz failed
 mov a,l
 cpi 0d7h
 jnz failed
 lxi d,good
 jmp report
failed: lxi d,bad
report: mvi c,9
 call 5
 jmp 0
first: push b
 pop psw
 ret
second:''' + saves + restore + '\nthird:' + saves + restore + '\nfourth:' + saves + \
        restore.replace('pop h\n pop d', 'pop d\n pop h') + """
good: db 'PSW OK$'
bad: db 'FAILED$'
 end
"""
    # DS 0 emits no bytes. Only the jump path has already copied D to B.
    zero_gap = """ org 100h
 mvi b,'X'
 mvi d,'Y'
 xra a
 jz other
 mov b,d
 jmp join
other: nop
 ds 0
join: mov b,d
 mov e,b
 mvi c,2
 call 5
 jmp 0
 end
"""
    for target in ('msdos', 'cpm86'):
        _, build, execute = runner(work, target)
        for flavor in ('nasm', 'asm86', 'masm3', 'drasm86'):
            build('copyzero', copy_flags, flavor)
            assert execute('copyzero', timeout=4).strip() == b'Y', (target, flavor)
            build('acentry', ' org 100h\n' + ac_calls + '\n end\n', flavor)
            build('acbranch', ' org 100h\n' + ac_branches + '\n end\n', flavor)
            build('acback', ' org 100h\n' + backward + '\n end\n', flavor)
            assert execute('acback', timeout=4).strip() == b'Y', (target, flavor)
            assert execute('acbranch', timeout=4).strip() == b'Y', (target, flavor)
            assert execute('acentry', timeout=4).strip() == b'Y', (target, flavor)
            build('zerogap', zero_gap, flavor)
            output = execute('zerogap', timeout=4).strip()
            assert output == b'Y', (target, flavor, output)
            build('psw', transfers, flavor)
            if flavor == 'nasm':
                code = (work/'psw.asm').read_text().lower()
                assert 'shr al' in code and 'mov dl, ah' in code and 'mov dh, ah' in code, code
                assert 'jmp l@psw' in code.split('$third:')[1].split('$fourth:')[0], code
            assert execute('psw').strip() == b'PSW OK', (target, flavor)
            build('defer', '\n'.join(delayed), flavor)
            output = execute('defer')
            assert b'AC OK' in output and b'FAILED' not in output, (target, flavor, output)
            build('words', short, flavor)
            if flavor == 'nasm':
                assert 'cmp dx, bx' in (work/'words.asm').read_text().lower()
            output = execute('words')
            assert b'WORDS OK' in output and b'FAILED' not in output, output
            build('flags', source, flavor)
            suffix = '.a86' if flavor in ('asm86', 'drasm86') else '.asm'
            instructions = {''.join(line.split(';', 1)[0].lower().split())
                            for line in (work/('flags'+suffix)).read_text().splitlines()}
            for operation in ('sub cx,dx', 'add bx,dx'):
                assert operation.replace(' ', '') in instructions, (target, flavor, operation)
            output = execute('flags')
            assert b'FLAGS OK' in output and b'FAILED' not in output, output
            print(target, flavor, 'dead flags and branch-to-PSW preservation passed', flush=True)
