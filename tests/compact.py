"""CP/M-86 compact CMD layout, execution, and rejection before replacement."""
from pathlib import Path
import subprocess
import tempfile
from toolrun import assembler, exe, gencmd, root, runner

explicit = """ name ('TWO')
 public start,text
 dseg
table: dw text,start,other-start
 cseg
start: lhld table
 mov a,h
 cpi 1
 jnz fail
 mov a,l
 cpi 6
 jnz fail
 xchg
 call other
fail: jmp 0
 dseg
text: db 'EXPLICIT$'
 cseg
other: mvi c,9
 call 5
 ret
 dseg
tail: ds 1024
 end start
"""

automatic = """ org 100h
start: jmp main
first:
 db 42
 align 4
ptrs: dw text,first,$
last equ $
main: lda first
 cpi 42
 jnz fail
 lxi h,last-ptrs
 mov a,l
 cpi 6
 jnz fail
 lhld ptrs
 shld saved
 lhld saved
 xchg
 mvi c,9
 call 5
fail: jmp 0
text: db 'INFERRED$'
saved: ds 2
 end start
"""

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    command, build, execute = runner(work, 'cpm86')

    def translate(name, source, dialect='asm80', options=(), fail=None):
        src, out = work/(name+'.80'), work/(name+'.a86')
        src.write_bytes(source if isinstance(source, bytes) else source.encode())
        out.write_bytes(b'preserve')
        args = [str(exe), '--target=cpm86', '--dialect='+dialect, '--model=compact',
                *options, str(src), str(out)]
        result = subprocess.run(args, capture_output=True, timeout=12)
        if fail:
            assert result.returncode == 1 and fail in result.stderr.lower(), (name, result.stderr)
            assert out.read_bytes() == b'preserve', name
        else:
            assert result.returncode == 0, (name, result.stderr)
        return out.read_bytes()

    def compact(name, source, dialect='asm80', options=()):
        asm = translate(name, source, dialect, options)
        assert b'\tdseg' in asm.lower() and asm.endswith(b'\x1a')
        log = command([assembler, name])
        assert b'NUMBER OF ERRORS:   0' in log and b'ERROR NO:' not in log, log
        command([gencmd, name])
        image = (work/(name+'.cmd')).read_bytes()
        assert image[0] == 1 and image[9] == 2 and image[18] == 0, (name, image[:27])
        code, data = [16*int.from_bytes(image[i:i+2], 'little') for i in (1, 10)]
        assert code and data >= 256 and len(image) >= 128+code+data, (name, code, data, len(image))
        assert image[128+code:384+code] == bytes(256)
        return image[128:128+code], image[128+code:128+code+data]

    code, data = compact('explicit', explicit, 'rmac')
    assert data[256:260] == b'\x06\x01\x00\x00' and data[262:271] == b'EXPLICIT$'
    assert 0 < int.from_bytes(data[260:262], 'little') < len(code)
    assert len(data) >= 271+1024 and execute('explicit', timeout=5).strip() == b'EXPLICIT'
    # Explicit code storage must stay in CS even though DB normally
    # identifies data. Multiple switches must resume the same two counters.
    code, data = compact('csdata', """ cseg
start: jmp begin
tag: db 'INCODE'
 dseg
message: db 'INDATA$'
 cseg
begin: lxi d,message
 mvi c,9
 call 5
 jmp 0
pad: ds 128
 dseg
where: dw pad
 end start
""", 'rmac')
    assert b'INCODE' in code and b'INCODE' not in data and data[256:263] == b'INDATA$'
    pad = int.from_bytes(data[263:265], 'little')
    assert pad > 6 and code[pad:pad+128] == bytes(128), (pad, len(code))
    assert execute('csdata', timeout=5).strip() == b'INDATA'
    scoped = """ org 100h
;[CSEG]
 jmp begin
tag: db 'INCODE'
;[DSEG]
msg: db 'INDATA$'
;[AUTO]
begin: lxi d,msg
 mvi c,9
 call 5
 jmp 0
 end
"""
    code, data = compact('scoped',scoped,options=('--directives',))
    assert b'INCODE' in code and b'INCODE' not in data and data[256:263] == b'INDATA$'
    assert execute('scoped',timeout=5).strip() == b'INDATA'
    translate('badseg',scoped.replace('[AUTO]','[DSEG]'),options=('--directives',),fail=b'transfer must target code')
    print('3A: RMAC sections, independent origins, offsets, BSS and execution passed', flush=True)

    code, data = compact('auto', automatic)
    assert data[256:260] == b'*\0\0\0' and data[260:266] == b'\x0a\x01\x00\x01\x08\x01'
    assert data[266:275] == b'INFERRED$' and execute('auto', timeout=5).strip() == b'INFERRED'
    for dialect in ('asm80', 'm80', 'mac'):
        name = 'hi'+dialect
        compact(name, (root/'examples/hello.asm').read_bytes(), dialect)
        assert execute(name, timeout=5).strip() == b'Hello, world from Assembler!'
    compact('copy', (root/'tests/copy.asm').read_bytes())
    payload = bytes(range(251))*67
    (work/'in.dat').write_bytes(payload)
    assert b'COPY OK' in execute('copy', 'in.dat', 'out.dat', timeout=6)
    assert (work/'out.dat').read_bytes() == payload + bytes(-len(payload) % 128)
    compact('empty', ' org 100h\n jmp 0\n end\n')
    assert not execute('empty', timeout=4).strip()
    print('3B: inferred strings, pointer tables, alignment, direct memory and file copy passed', flush=True)

    # Translation expands DAA. The source fits 64 KiB but its native code
    # and data combined do not. Execute through the jump and read high data.
    big = ' org 100h\n jmp begin\n' + ' daa\n'*220 + """begin: lxi d,msg
 mvi c,9
 call 5
 jmp 0
arena: ds 58000
msg: db 'LARGE$'
 end
"""
    code, data = compact('big', big)
    assert len(code)+len(data) > 65536 and data[58256:58262] == b'LARGE$'
    assert execute('big', timeout=5).strip() == b'LARGE'
    print('3B: executed large image, code and data bytes', len(code), len(data), flush=True)

    # Evaluate reservations in DS, including its initial 100h offset. The
    # final initialized byte brings this group to the tested GENCMD limit.
    code, data = compact('limit', """ org 100h
 lxi d,msg
 mvi c,9
 call 5
 jmp 0
buf: db 1
 ds $-buf
msgsize equ 7
 ds 62799-2-msgsize
msg: db 'BOUNDS$'
 end
""")
    assert len(data) == 63056 and data[-8:] == b'BOUNDS$\0'
    assert execute('limit', timeout=5).strip() == b'BOUNDS'

    code, data = compact('page', """ org 100h
 mvi h,buf shr 8
 mvi l,buf and 0ffh
 mov e,m
 mvi c,2
 call 5
 jmp 0
 org 800h
 ds 7
buf: db 'V'
 end
""")
    assert data[0x807] == ord('V') and execute('page', timeout=4).strip() == b'V'
    printer = """show: xthl
loop: mov a,m
 inx h
 ani 7fh
 jz done
 mov e,a
 push h
 mvi c,2
 call 5
 pop h
 jmp loop
done: xthl
 ret
"""
    inline = """ org 100h
 lxi h,1234h
 mvi a,'K'
 sta msg+1
 call show
msg: db 'O?'
 db 0
 mov a,l
 cpi 34h
 jnz exit
 call show
 db '!',0
exit: jmp 0
""" + printer + ' end\n'
    code, data = compact('inline', inline)
    assert b'O?' in data and execute('inline', timeout=4).strip() == b'OK!'
    local = inline.replace(' push h\n mvi c,2\n call 5\n pop h', ' call put').replace(
        ' end\n', 'put: push h\n mov e,a\n mvi c,2\n call 5\n pop h\n ret\n end\n')
    compact('local', local)
    assert execute('local', timeout=4).strip() == b'OK!'
    compact('patch', inline.replace(' sta msg+1', ' lxi d,msg\n inx d\n stax d'))
    assert execute('patch', timeout=4).strip() == b'OK!'
    for bad in (inline.replace(' db 0', ' db 1'), inline.replace(' db 0', ' db 0,1'),
                inline.replace(' inx h', ' dcx h'), inline.replace('exit: jmp 0', 'exit: jmp show'),
                inline.replace(' mov a,m', ' mov m,a'), inline.replace('exit: jmp 0', 'exit: nop'),
                inline.replace(' end\n', 'entry: dw show\n end\n'),
                inline.replace('exit: jmp 0', 'exit: lxi h,show\n pchl\n jmp 0'),
                inline.replace('exit: jmp 0', 'exit: lxi h,loop\n pchl\n jmp 0'),
                inline.replace(' sta msg+1', ' sta msg+2'),
                inline.replace(' sta msg+1', ' shld msg+1'),
                inline.replace(' sta msg+1', ' lxi h,msg+2\n inr m'),
                inline.replace(' db 0', ' db (msg-10bh) and 0ffh'),
                local.replace('pop h\n ret', 'pop h\n inx h\n ret')):
        translate('badmsg', bad, fail=b'compact')
    print('3C: fixed page, pointer bytes, writable inline messages and HL preservation passed')

    dispatch = """ org 100h
 mvi a,'B'
 call select
 jmp 0
select: lxi h,table
 mov b,a
scan: mov a,m
 ora a
 rz
 cmp b
 jz found
 inx h
 inx h
 inx h
 jmp scan
found: inx h
 mov a,m
 inx h
 mov h,m
 mov l,a
 xthl
 ret
print: lxi d,text
 mvi c,9
 call 5
stop: jmp 0
table: db 'A'
 dw stop
 db 'B'
 dw print
 db 0
text: db 'TABLE$'
 end
"""
    compact('dispatch', dispatch)
    assert execute('dispatch', timeout=4).strip() == b'TABLE'
    for bad in (dispatch.replace('dw print', 'dw text'), dispatch.replace('dw print', 'dw 523'),
                dispatch.replace(' call select', ' sta table+2\n call select'),
                dispatch.replace(' call select', ' lxi h,table\n inx h\n mov m,a\n call select'),
                dispatch.replace(' call select', ' lxi h,found\n pchl\n call select'),
                dispatch.replace("table: db 'A'", "table: db table and 0ffh"),
                dispatch.replace('db 0', 'db 2'), dispatch.replace('jmp scan', 'jmp found'),
                dispatch.replace('jmp 0', 'jmp found', 1)):
        translate('badtable', bad, fail=b'compact')
    print('3C: validated key and code-offset dispatch passed')

    jump = """ org 100h
 lxi sp,stack
 lxi h,first
 pchl
first: lhld dest
 pchl
print: lxi d,text
 mvi c,9
 call 5
 jmp 0
dest: dw print
text: db 'JUMP$'
 ds 128
stack:
 end
"""
    compact('jump', jump)
    assert execute('jump', timeout=4).strip() == b'JUMP'
    for bad in (jump.replace('dw print', 'dw text'), jump.replace('dw print', 'dw 0'),
                jump.replace(' lxi sp,stack', ' shld dest\n lxi sp,stack'),
                # The intervening code moves away. The store now hits dest.
                jump.replace(' lxi sp,stack', ' sta base+1\n jmp ok\nbase: db 0\nok: lxi sp,stack'),
                jump.replace(' lxi sp,stack', ' sta dest+65535+1\n lxi sp,stack'),
                jump.replace(' lxi sp,stack', ' lxi h,dest\n mvi m,0\n lxi sp,stack'),
                jump.replace(' lxi sp,stack', ' lxi d,dest\n inx d\n stax d\n lxi sp,stack'),
                jump.replace(' lxi sp,stack', ' lxi sp,dest+2\n push h'),
                jump.replace('lxi h,first', 'lxi h,text'), jump.replace(' pchl', ' inx h\n pchl'),
                jump.replace(' lxi h,first', ' jz extra\n lxi h,first').replace(' pchl', 'extra: pchl', 1)):
        translate('badjump', bad, fail=b'compact')
    print('3C: direct and DW-loaded PCHL with a local stack passed')

    for i, (src, reason) in enumerate((
        (' nop\nmsg: db 1\n jmp 0', b'fall'),
        (' call show\n db 1\nshow: ret', b'inline'),
        ('again: lda again\n jmp 0', b'code'),
        ('again: lxi h,again\n mov a,m\n jmp 0', b'code'),
        ('again: lhld ptr\n mov a,m\n jmp 0\nptr: dw again', b'code'),
        (' jmp ok\nbase: db 0\nok: lhld base+1\n mov a,m\n jmp 0\nptr: dw ok', b'code'),
        (' lxi h,1234h\n mov a,m\n jmp 0', b'address'),
        ('again: jmp 0\nsize: dw size-again', b'segment'),
        (' lda 345h\n jmp 0', b'address'),
        (' jmp 0\n org 200h\n nop', b'org'),
        (' jmp 0\nbase: db 0\n org base+100h\nnext: db 1', b'org'),
        (' nop\n jmp 0\nbuf: db 65\n align buf and 0ffh\n db 1', b'align'),
        (' jmp 0\n ds 62721\n align 256\n db 42', b'segment'),
        (' jmp 0\n ds 500\n org 200h\nbytes: db 1', b'org'),
        (' mvi c,13\n call 5\n jmp 0\n org 140h\nbytes: db 1', b'org'),
        (' jmp 0\nbytes: ds 65281', b'segment'),
        (' jmp 0\nbytes: ds 65280', b'segment'),
        (' jmp 0\nbytes: ds 62800', b'segment'),
        (' jmp 0\nbytes: ds 62847', b'segment'),
        # A DAA now takes 37-39 bytes. Keep the emitted code above 64 KiB.
        (' jmp 0\n'+' daa\n'*1900, b'segment'),
        (' xthl\n ret', b'xthl'),
        (' pchl', b'pchl'),
    )):
        translate('bad'+str(i), ' org 100h\n'+src+'\n end\n', fail=reason)
    translate('wrong', ' dseg\nbad: ret\n end\n', 'rmac', fail=b'dseg')
    for opt in ('--target=msdos', '--emit=nasm', '--emit=masm3', '--emit=drasm86',
                '--emit=asm80', '--dialect=com'):
        translate('badopt', automatic, options=(opt,), fail=b'compact')
    build('same', explicit, 'asm86', dialect='rmac')
    default = (work/'same.a86').read_bytes()
    assert translate('same', explicit, 'rmac', ('--model=8080',)) == default
    print('Compact rejection, atomic outputs and flat compatibility passed')
