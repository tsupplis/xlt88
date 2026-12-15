"""Execute near/far conditional branches on each emitter and OS."""
from pathlib import Path
import tempfile
from toolrun import runner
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
with tempfile.TemporaryDirectory() as directory:
    work=Path(directory)
    for target in ('msdos','cpm86'):
        _,build,execute=runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            build('branch',source,flavor)
            assert b'BRANCH OK' in execute('branch'), (target,flavor)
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
