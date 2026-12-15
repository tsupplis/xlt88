"""Fixed source regions reorder without moving addresses or record identities."""
import os
from pathlib import Path
import subprocess
import tempfile
from toolrun import runner
root = Path(__file__).resolve().parents[1]
exe = Path(os.environ.get('XLT88',root/'xlt88'))
source = ''' org 500h
message: db 'REGIONS OK$'
 org 100h
 jmp next+1
next: inr b
 lxi h,message
 mov a,h
 cpi 5
 jnz failed
 mov a,l
 ora a
 jnz failed
 lda marker
 cpi 85
 jnz failed
 lhld pointer
 mov a,h
 cpi 5
 jnz failed
 mov a,l
 ora a
 jnz failed
 mvi c,9
 lxi d,message
 call 5
 jmp 0
failed: jmp 0
 org 400h
marker: db 85
pointer: dw message
 end
 org 50h
'''
# Use a disposable base page and an unaligned first byte. Five records
# fit before the upper limit. The sixth addition wraps to 0003h.
sizing = """ org 100h
 lhld 6
 shld saved
 lxi h,0fff0h
 shld 6
 lxi b,0
 lhld 6
 dcx h
 xchg
 lhld base
again: inx b
 push d
 lxi d,128
 dad d
 pop d
 call check
 jnc again
 dcx b
 lhld saved
 shld 6
 mov a,c
 cpi 5
 jnz fail
 mov a,b
 ora a
 jnz fail
 lxi h,0ff83h
 lxi d,128
 dad d
 mov a,l
 cpi 3
 jnz fail
 lxi d,ok
 mvi c,9
 call 5
fail: jmp 0
check: mov a,d
 cmp h
 rnz
 mov a,e
 cmp l
 ret
base: dw 0fd03h
saved: ds 2
ok: db 'COUNT OK$'
 end
"""
# The same loop can count down through 1 and 0 before wrapping to FFFFh.
# Carry on the first subtraction must not terminate it.
countdown = sizing.replace('0fff0h', '300h').replace('0fd03h', '2')
countdown = countdown.replace('lxi d,128', 'lxi d,0ffffh', 1).replace('cpi 5', 'cpi 2')
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    for target in ('msdos','cpm86'):
        _, build, execute = runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            if target == 'cpm86':
                build('count', sizing, flavor)
                assert b'COUNT OK' in execute('count', timeout=4), flavor
                build('down', countdown, flavor)
                assert b'COUNT OK' in execute('down', timeout=4), flavor
            build('regions',source,flavor)
            assert b'REGIONS OK' in execute('regions'), (target,flavor)
            print(target,flavor,'fixed regions, pointer data and source boundary passed',flush=True)
    for text, message in [
        (' org 400h\n db 1\n org 100h\n ds 800\n end\n','overlapping'),
        (' org 400h\n dw \'ab\'\n org 100h\n jmp 0\n end\n','known source sizes'),
        (' org 400h\n db 1\n end\n','initial ORG'),
        (' org 100h\n nop\n org 100h\n end\n','overlap'),
        (' org 500h\n db 1\n org 400h\n db 2\n end\n','initial ORG'),
    ]:
        (work/'bad.80').write_text(text)
        (work/'bad.asm').write_text('preserve')
        result = subprocess.run([str(exe),str(work/'bad.80'),str(work/'bad.asm')],capture_output=True,text=True)
        assert result.returncode and message in result.stderr, result.stderr
        assert (work/'bad.asm').read_text() == 'preserve'
print('Region overlap, unknown size, missing entry and atomic rejection passed')
