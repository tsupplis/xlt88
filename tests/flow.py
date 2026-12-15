"""Source-boundary, ORG, C propagation and native console acceptance tests."""
import os
from pathlib import Path
import subprocess
import tempfile
from toolrun import runner
root = Path(__file__).resolve().parents[1]
exe = Path(os.environ.get('XLT88',root/'xlt88'))
source = ''' org 100h
 jmp base+1
base: inr b
 jmp $+3
 mvi a,7
 cpi 7
 jnz failed
 lxi h,message
 mov a,h
 cpi 4
 jnz failed
 mov a,l
 ora a
 jnz failed
 call routine+1
 cpi 8
 jnz failed
 lxi b,9
 lxi d,message
 push h
 pop h
 call 5
 jmp 0
failed: jmp 0
routine: inr c
 mvi a,8
 ret
 org 400h
message: db 'FLOW OK$'
 end
'''
status = ''' mvi c,11
 nop
 call 5
 cpi 0
 jnz failed
 mov a,l
 cpi 0
 jnz failed
 mvi c,1
 call 5
 cpi 90
 jnz failed
 mvi c,9
 lxi d,message
 call 5
 jmp 0
failed: jmp 0
message: db 'STATUS OK$'
 end
'''
buffer = ''' mvi c,10
 lxi d,buffer
 call 5
 lda buffer+1
 cpi 3
 jnz failed
 lda buffer+2
 cpi 65
 jnz failed
 lda buffer+4
 cpi 67
 jnz failed
 lda guard
 cpi 85
 jnz failed
 mvi c,9
 lxi d,message
 call 5
 jmp 0
failed: jmp 0
buffer: db 3,0,0,0,0
guard: db 85
message: db 'BUFFER OK$'
 end
'''
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    for target in ('msdos','cpm86'):
        _, build, execute = runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            # Both paths reach the same unlabelled call with different C.
            for op, expected in (('jz', b'A'), ('jnz', b'')):
                build('edges', f" mvi c,2\n mvi e,'A'\n xra a\n {op} $+5\n mvi c,0\n call 5\n jmp 0\n end\n", flavor)
                assert execute('edges').rstrip(b'\r\n') == expected, (target, flavor, op)
            build('bare', " mvi e,'G'\n inr a\n inr a\n jmp 109h\n mvi e,'N'\n mvi c,2\n call 5\n jmp 0\n end\n", flavor)
            assert execute('bare').rstrip(b'\r\n') == b'G', (target, flavor)
            # Empty records between a jump and its target are not new entries.
            build('spaced', " mvi c,2\n mvi e,'S'\n jmp $+3\n; comment\n\n call 5\n jmp 0\n end\n", flavor)
            assert execute('spaced').rstrip(b'\r\n') == b'S', (target, flavor)
            # At 0104h the source ALIGN inserts nothing. Native instruction
            # lengths differ, but every route must reach the aligned code.
            for entry in (' jmp entry\n nop', ' jmp 104h\n nop', ' jmp entry+0\n nop',
                          ' lxi h,entry\n pchl', ' lxi h,0\n inx h'):
                code = f''' org 100h
{entry}
entry:
 align 4
 mvi e,65
 lxi h,entry
 mov a,l
 ani 3
 jnz failed
 mvi c,2
 call 5
failed: jmp 0
 end
'''
                build('aligned', code, flavor)
                assert execute('aligned', timeout=4).rstrip(b'\r\n') == b'A', (target, flavor, entry)
            build('alcall', " mvi c,2\n mvi e,65\n nop\n jmp entry\nentry:\n align 4\n call 5\n jmp 0\n end\n", flavor)
            assert execute('alcall', timeout=4).rstrip(b'\r\n') == b'A', (target, flavor)
            # Alignment at an already aligned origin must consume no space.
            build('alorg', " org 100h\n align 4\n nop\n org 101h\n jmp 0\n end\n", flavor)
            # A zero-byte reservation may also name the following instruction.
            build('alzero', " jmp first\n nop\nfirst: ds 0+0\n align 4\nsecond: lxi h,first\n"
                            " lxi d,second\n mov a,l\n cmp e\n jnz fail\n mov a,h\n cmp d\n"
                            " jnz fail\n mvi e,65\n mvi c,2\n call 5\nfail: jmp 0\n end\n", flavor)
            assert execute('alzero', timeout=4).rstrip(b'\r\n') == b'A', (target, flavor)
            # Dispatch allocates its own labels inside the conditional.
            for op, expected in (('cz', b'Q'), ('cnz', b''), ('jz', b'Q')):
                build('cond', f" mvi c,2\n mvi e,'Q'\n xra a\n jz test\n mvi c,9\n lxi d,msg\ntest: {op} 5\n jmp 0\nmsg: db 'other$'\n end\n", flavor)
                assert execute('cond').rstrip(b'\r\n') == expected, (target, flavor, op)
            # Assemble every inverse branch around a nested service dispatch.
            forms = [' mvi c,2\n jz t'+str(n)+'\n mvi c,9\nt'+str(n)+': '+op+' 5\n'
                     for n, op in enumerate(prefix+condition for prefix in ('c', 'j')
                                            for condition in ('z','nz','c','nc','p','m','pe','po'))]
            build('conds', ''.join(forms)+' jmp 0\n end\n', flavor)
            build('flow',source,flavor)
            assert b'FLOW OK' in execute('flow'), (target,flavor)
            aliases = 'base0 equ 0\nbdos equ 5+base0\nwboot equ base0+0\n' + source.replace('call 5','call bdos').replace('jmp 0','jmp wboot')
            build('alias',aliases,flavor)
            assert b'FLOW OK' in execute('alias'), (target,flavor)
            build('status',status,flavor)
            # emu2 reports redirected stdin as not-ready; verify A=L=0.
            assert b'STATUS OK' in execute('status',input=b'Z\r'), (target,flavor)
            # A fixed ORG must fail assembly when translated code outgrows it.
            try:
                build('overlap',' org 100h\n inr b\n org 101h\n jmp 0\n end\n',flavor)
            except AssertionError:
                pass
            else:
                raise AssertionError((target,flavor,'accepted target overlap'))
            if target == 'cpm86':
                build('buffer',buffer,flavor)
                result = execute('buffer',input=b'ABC\r')
                assert b'BUFFER OK' in result, (target,flavor,result)
                empty = buffer.replace('cpi 3','cpi 0')
                begin, end = empty.index(' lda buffer+2'), empty.index(' lda guard')
                empty = empty[:begin] + empty[end:]
                build('empty',empty,flavor)
                assert b'BUFFER OK' in execute('empty',input=b'\r')
            print(target,flavor,'flow/layout/console passed',flush=True)
    for text, message in [
        (' jmp base+1\nbase: lxi h,1234h\n end\n','transfer target'),
        (' jmp data+1\ndata: db 0,0,0\n end\n','transfer target'),
        (' mvi c,9\nsite: call 5\n end\n','statically proven'),
        (' mvi c,2\n mvi e,65\n jmp entry\n nop\nentry:\n align 4\n call 5\n end\n','statically proven'),
        (' mvi c,9\n inx b\n call 5\n end\n','statically proven'),
        (' mvi c,9\n pop b\n call 5\n end\n','statically proven'),
        (' mvi c,9\n mov c,a\n call 5\n end\n','statically proven'),
        (' mvi c,9\n call helper\n call 5\nhelper: ret\n end\n','statically proven'),
        (' org 100h\n nop\n org 100h\n end\n','overlap'),
    ]:
        (work/'bad.asm').write_text(text)
        (work/'out.asm').write_text('preserve')
        result=subprocess.run([str(exe),'--target='+('msdos' if message == 'statically proven' else 'cpm86'),str(work/'bad.asm'),str(work/'out.asm')],capture_output=True,text=True)
        assert result.returncode and message in result.stderr, result.stderr
        assert (work/'out.asm').read_text() == 'preserve'
print('Boundary/control-flow rejections and atomic output preservation passed')
