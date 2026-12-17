"""Execute near/far conditional branches on each emitter and OS."""
from pathlib import Path
import subprocess
import tempfile
from toolrun import runner, exe
source = ''' org 100h
 mvi b,5
again: dcr b
 jnz again
 jz forward
 jmp failed
forward: mvi a,7
 cpi 7
 jnz failed
 jz faraway
failed: jmp 0
 ds 300
faraway: cpi 7
 jnz failed
 mvi c,9
 lxi d,message
 call 5
 jmp 0
message: db 'BRANCH OK$'
 end
'''
# The backward displacement includes the two-byte DEC and JNZ itself.
# The forward gap includes neither the JZ nor its removed long transfer.
limits = ''' org 100h
 mvi b,2
again: dcr b
''' + ' nop\n' * 124 + ''' jnz again
 xra a
 jz forward
''' + ' nop\n' * 127 + '''forward: mvi c,9
 lxi d,message
 call 5
 jmp 0
message: db 'LIMITS OK$'
 end
'''
inline = limits.replace(' nop\n' * 127 + 'forward:',
                        " db '" + 'x'*60 + "',0\n db '" + 'y'*60 + "',1,2\n dw 0,1\nforward:")
counted = ''' org 100h
 lxi d,bytes
 lxi h,0
 lxi b,3
again: ldax d
 inx d
 mov l,a
 dcx b
 mov a,b
 ora c
 jnz again
 mov a,l
 cpi 33h
 jnz failed
 mov a,c
 ora b
 jnz failed
 lxi h,0
 stc
 mvi c,0
bytecnt: inx h
 dcr c
 jnz bytecnt
 mvi b,0
 jnc nocarry
 mov a,h
 cpi 1
 jnz failed
 mov a,l
 ora c
 jnz failed
 lda bytes
 mov b,a
 mvi a,0
 lxi d,slot
 mov a,b
 stax d
 xra a
 lda slot
 cpi 11h
 jnz failed
 mov d,b
 jz joined
 nop
joined: call leaf
 mov b,d
 mov a,b
 cpi 11h
 jnz failed
 lxi d,good
 jmp report
nocarry: xra a
failed: lxi d,bad
report: mvi c,9
 call 5
 jmp 0
leaf: inr h
 ret
slot: db 0
bytes: db 11h,22h,33h,44h
good: db 'LOOP OK$'
bad: db 'FAILED$'
 end
'''
shared = ''' org 100h
 xra a
 jnz distant
 jz distant
 jmp 0
''' + ' nop\n'*140 + '''distant: jnz fail
 lxi d,ok
 mvi c,9
 call 5
fail: jmp 0
ok: db 'SHARED OK$'
 end
'''

with tempfile.TemporaryDirectory() as directory:
    work=Path(directory)
    command,_,_=runner(work,'msdos')

    def trace(body):
        (work/'test.80').write_text(' org 100h\n'+body+'\n end\n')
        report = command([str(exe), '--opt-report', 'test.80', 'test.asm']).decode()
        return (work/'test.asm').read_text(), report

    (work/'exit.80').write_text(' org 100h\n mvi c,0\n jmp 5\n end\n')
    report = command([str(exe),'--opt-report','--target=cpm86','exit.80','exit.asm'])
    assert b'\tapplied\tduplicate-byte\t2\t' in report
    assert (work/'exit.asm').read_text().count('mov cl,') == 1
    repeated = ' org 100h\n'+(' mvi c,12\n call 5\n ora a\n jz fail\n'*6)+""" lxi d,good
 mvi c,9
 call 5
fail: jmp 0
good: db 'NONZERO$'
 end
"""
    setup = ' lxi h,msg+1\n call print\n'*3 + """ lxi h,msg+2
 call print
 jmp 0
unused: ret
print: mov e,m
 mvi c,2
 call 5
 ret
msg: db 'XAB'
"""
    code, report = trace(setup)
    assert code.count('call L@arg') == 3 and code.count('call $print') == 1, code
    assert '\tapplied\tshare-argument\t6\t' in report
    for changed in (setup.replace('unused: ret','unused: nop'), setup.replace('msg+1','$+1'),
                    setup.replace('lxi h,msg+1','lhld msg'), setup.replace('unused: ret',' align 8\n ret')):
        assert 'call L@arg' not in trace(changed)[0]
    for gap, expected in ((123,True),(124,False)):
        code, report = trace(' jmp distant\n' + ' nop\n'*gap +
                             ' jmp distant\n' + ' nop\n'*140 + 'distant: ret')
        assert ('\tapplied\tshare-jump\t' in report) == expected, report
    code, report = trace('entry: jmp distant\n jmp distant\n'+' nop\n'*140+'distant: ret')
    assert '\tapplied\tshare-jump\t' in report and '$entry:L@' not in code, code[:150]
    for barrier in (' align 256\n',' ds 300\n'):
        _, report = trace(' jmp distant\n'+barrier+' jmp distant\n'+' nop\n'*140+'distant: ret')
        assert '\tapplied\tshare-jump\t' not in report
    for gap, expected in ((125,True),(126,False)):
        code, report = trace(' ret\n'+' nop\n'*gap+' rz\n jmp 0')
        assert ('\tapplied\tshare-ret\t' in report) == expected, report
    tail = ' dcx b\n mov a,c\n ora b\n jnz top\n'
    for gap in (126, 127):
        code, report = trace('top:\n' + ' nop\n'*gap + tail + ' xra a\n ret')
        assert ('loop $top' in code) == (gap == 126), code
        assert ('\tapplied\tloop\t' if gap == 126 else '\tskipped\tloop\t') in report
    for use in (' push psw', ' mov d,a', ' jc observe\nobserve: nop'):
        code, report = trace('top: nop\n' + tail + use + '\n xra a\n ret')
        assert 'loop $top' not in code and '\tskipped\tword-counter\t' in report
    code, report = trace('top: nop\n' + tail.replace(' mov a,c', 'entry: mov a,c') + ' xra a\n ret')
    assert 'loop $top' not in code and 'another entry' in report
    byte = ' mvi b,3\ntop: inx h\n dcr b\n jnz top\n'
    code, report = trace(byte+' mvi c,1\n xra a\n ret')
    assert 'loop $top' in code and 'mov cx, 03h' in code
    for body, reason in ((byte+' xra a\n ret', 'other half'),
                         (byte+' mvi c,1\n push psw\n ret', 'decrement flags'),
                         (' jz top\n'+byte+' mvi c,1\n xra a\n ret', 'another entry')):
        code, report = trace(body)
        assert 'loop $top' not in code and reason in report, report
    original = (work/'test.asm').read_bytes()
    rejected = subprocess.run(
        [str(exe), '--opt-report', '--emit=asm80', 'test.80', 'test.asm'],
        cwd=work, capture_output=True, timeout=5)
    assert rejected.returncode == 1 and b'requires native' in rejected.stderr
    assert (work/'test.asm').read_bytes() == original
    for target in ('msdos','cpm86'):
        command,build,execute=runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            build('count',counted,flavor)
            suffix = '.a86' if flavor in ('asm86','drasm86') else '.asm'
            plain = (work/('count'+suffix)).read_bytes()
            options = [str(exe),'--target='+target,'--emit='+flavor,'--opt-report']
            trace_text = command(options+['count.80','traced'+suffix]).decode()
            assert plain == (work/('traced'+suffix)).read_bytes()
            rows = trace_text.splitlines()
            assert all(len(row.split('\t')) == 8 for row in rows[:-1])
            assert 'registers already equal' in trace_text, trace_text
            for rule in ('direct-load', 'direct-store', 'word-counter', 'byte-counter'):
                assert '\tapplied\t'+rule+'\t' in trace_text, trace_text
            assert sum('\tapplied\tloop\t' in row for row in rows) == 2, trace_text
            assert '5\tapplied\tlodsb\t1\t' in trace_text, trace_text
            estimates = [row.split('\t')[3] for row in rows[1:-1] if '\tapplied\t' in row]
            assert 'applied='+str(len(estimates)) in rows[-1]
            total = sum(int(n) for n in estimates if n != '?')
            assert 'estimated_bytes_saved='+str(total)+'\t' in rows[-1]
            assert b'LOOP OK' in execute('count'), (target,flavor)
            build('branch',source,flavor)
            assert b'BRANCH OK' in execute('branch'), (target,flavor)
            build('shared',shared,flavor)
            assert b'SHARED OK' in execute('shared'), (target,flavor)
            if target == 'cpm86':
                build('status',repeated,flavor,options=['--opt-size'])
                assert b'NONZERO' in execute('status')
                if flavor == 'nasm':
                    assert (work/'status.asm').read_text().count('or al, al') == 1
            build('args',' org 100h\n'+setup+' end\n',flavor)
            assert execute('args',timeout=5).strip() == b'AAAB', (target,flavor)
            returns = shared.replace(' jnz distant\n jz distant', ' call testret\n jz distant').replace(
                'fail: jmp 0', 'fail: jmp 0\n ret\ntestret: rnz\n rz\n jmp fail')
            build('retcase',returns,flavor)
            assert b'SHARED OK' in execute('retcase'), (target,flavor)
            if flavor == 'nasm':
                assert (work/'shared.asm').read_text().count('jmp $distant') == 1
                build('shared',shared,flavor,options=('--no-short-jumps',))
                assert (work/'shared.asm').read_text().count('jmp $distant') == 2
            build('limits',limits,flavor)
            image = ((work/'limits.com').read_bytes() if target == 'msdos'
                     else (work/'limits.cmd').read_bytes()[384:])
            assert b'\x75\x80' in image and b'\x74\x7f' in image, (target,flavor)
            assert b'LIMITS OK' in execute('limits'), (target,flavor)
            for gap, expected in ((127, True), (128, False)):
                text = inline.replace('dw 0,1', 'dw 0,1' + ('\n db 0' if gap == 128 else ''))
                build('inline',text,flavor)
                image = ((work/'inline.com').read_bytes() if target == 'msdos'
                         else (work/'inline.cmd').read_bytes()[384:])
                assert (b'\x74\x7fxxxx' in image) == expected, (target, flavor, gap)
                assert b'LIMITS OK' in execute('inline'), (target,flavor,gap)
            print(target,flavor,'near/backward/far branches and flags passed',flush=True)
