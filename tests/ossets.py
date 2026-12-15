"""Finite service sets, register copies and conservative rejection."""
from pathlib import Path
import subprocess
import tempfile
from toolrun import runner, exe
source = ''' org 100h
 mvi a,CHOICE
 ora a
 jz string
 mvi a,2
 mvi e,'X'
 jmp joined
string: mvi a,9
 lxi d,msg
joined: mov c,a
 call 5
 jmp 0
msg: db 'STRING$'
 end
'''
mixed = source.replace(' mvi a,2', ''' cpi 1
 jnz direct
 mvi a,2''').replace('string: mvi', '''direct: mvi a,6
 mvi e,'Y'
 jmp joined
string: mvi''')
# The only direct edge carries C=0. The vector enters with C=2 and
# leaves the return address of CALL disp on the stack for JMP 5.
vector = """ org 100h
 mvi c,2
 mvi e,'X'
 xra a
 jz ind
 mvi c,0
 jmp showc
ind: call disp
 jmp 0
disp: lhld vec
 push h
 ret
showc: jmp 5
vec: dw showc
 end
"""
vectors = (vector, vector.replace('lhld vec', 'lhld vec+2').replace('dw showc', 'dw disp,showc'),
           vector.replace('dw showc', 'dw alias\nalias equ showc'),
           vector.replace('dw showc', 'dw showc+0'),
           vector.replace('dw showc', 'dw alias\nalias equ showc+0'))
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    for target in ('msdos','cpm86'):
        _, build, execute = runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            if target == 'msdos':
                version = """ org 100h
 lxi h,0ffffh
 mvi b,255
 mvi c,12
 call 5
 cpi 22h
 jnz fail
 mov a,l
 cpi 22h
 jnz fail
 mov a,h
 ora a
 jnz fail
 mov a,b
 ora a
 jnz fail
 lxi d,ok
 mvi c,9
 call 5
fail: jmp 0
ok: db 'VERSION OK$'
 end
"""
                build('version',version,flavor)
                assert b'VERSION OK' in execute('version'), flavor
            if target == 'cpm86':
                for text in vectors:
                    build('vector', text, flavor)
                    assert execute('vector', timeout=4).strip() == b'X', flavor
            # A local assignment makes the selector known on both paths.
            build('vecset', vector.replace('showc: jmp', 'showc: mvi c,2\n jmp'), flavor)
            assert execute('vecset', timeout=4).strip() == b'X', (target, flavor)
            for choice, expected in ((0,b'STRING'),(1,b'X')):
                build('ossets',source.replace('CHOICE',str(choice)),flavor)
                output = execute('ossets')
                assert expected in output, (target,flavor,output)
            for choice, expected in ((0,b'STRING'),(1,b'X'),(2,b'Y')):
                build('mixed',mixed.replace('CHOICE',str(choice)),flavor)
                output = execute('mixed').strip()
                assert output == expected, (target,flavor,output)
                if flavor == 'nasm':
                    code = (work/'mixed.asm').read_text().lower()
                    assert code.count('pushf') == 1 and code.count('popf') == 3, code
            build('ossets'," org 100h\n mvi a,8\n inr a\n mov c,a\n lxi d,msg\n call 5\n jmp 0\nmsg: db 'COPY$'\n end\n",flavor)
            assert b'COPY' in execute('ossets')
            shared = " org 100h\n mvi a,2\n mvi e,'X'\n call helper\n mvi a,9\n lxi d,msg\n call helper\n jmp 0\nhelper: mov c,a\n jmp 5\nmsg: db 'SHARED$'\n end\n"
            build('ossets',shared,flavor)
            assert b'XSHARED' in execute('ossets')
            print(target,flavor,'both service-set paths and register-copy execution passed',flush=True)
    # A loop grows beyond the bounded set; no guessed dispatcher is emitted.
    overflow = " org 100h\n mvi c,1\nloop: inr c\n jnz loop\n call 5\n end\n"
    for text in (source.replace('mvi a,2','lda msg'), source.replace('mvi a,2','mvi a,38'), overflow, *vectors):
        (work/'bad.80').write_text(text.replace('CHOICE','1'))
        (work/'out.asm').write_text('preserve')
        result = subprocess.run([str(exe),'--target=msdos',str(work/'bad.80'),str(work/'out.asm')],capture_output=True)
        assert result.returncode and (work/'out.asm').read_text() == 'preserve', result.stderr
        if text in vectors:
            assert b'statically proven' in result.stderr, result.stderr
print('DOS unknown and unsupported alternatives rejected atomically')
