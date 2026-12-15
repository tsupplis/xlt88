"""Check automatic far reads and compare native results with a raw INT E0h."""
from pathlib import Path
import re
import subprocess
import tempfile
from toolrun import runner, exe

source = ''' org 100h
prepare: mvi c,FUNCTION
 call 5
probe: nop
 lxi d,good
 mvi c,9
 call 5
 jmp 0
failed: lxi d,bad
 mvi c,9
 call 5
 jmp 0
good: db 'POINTER OK$'
bad: db 'POINTER FAILED$'
 end
'''
# The direct edge has a far result, but the DW entry supplies a DS pointer.
# Put a different byte one paragraph later to catch an erroneous ES prefix.
vector = """ org 100h
 xra a
 jz ind
 mvi c,31
 call 5
 jmp rd
ind: lhld vec
 push h
 lxi h,msg
 ret
rd: mov e,m
 mvi c,2
 call 5
 jmp 0
vec: dw rd
msg: db 'Y000000000000000X'
 end
"""


def distinct_es(assembly):
    result, count = re.subn(r'(?im)^(\$ind:|sind:)', r'\1\n mov ax,ds\n inc ax\n mov es,ax\n', assembly)
    assert count == 1
    return result


def z80_pointer(assembly):
    # Give BDOS 31 a deterministic ES:BX result one paragraph past DS:BX.
    result, count = re.subn(r'(?im)^([ \t]*int[ \t]+.*)$',
                            r'\1\n mov ax,ds\n inc ax\n mov es,ax\n mov bx,$buf',
                            assembly, count=1)
    assert count == 1
    return result


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    _, build, execute = runner(work, 'cpm86')
    for middle, expected in (
            ('nop', b'E'), ('bit 0,(hl)', b'E'), ('bit 0,b', b'E'), ('ld ix,1234', b'E'),
            ('exx\nexx', b'E'), ('exx\nld hl,buf\nexx', b'E'),
            ('exx\nld hl,buf\nexx\nexx', b'D'),
            ('ex de,hl\nexx\nld de,buf\nexx\nex de,hl', b'E'),
            ('push hl\npop ix\npush ix\npop hl', b'E'),
            ('push hl\npop iy\ninc iy\ndec iy\npush iy\npop hl', b'E'),
            ('push hl\npop ix\nld ix,buf\npush ix\npop hl', b'D'),
            ('push hl\npop ix\nld hl,buf\npush ix\npop hl', b'E'),
            ('push hl\npop iy\nld iy,(word)\npush iy\npop hl', b'D'),
            ('push hl\npop ix\nld hl,buf\npush hl\nex (sp),ix\npop hl', b'E'),
            ('push hl\npop iy\nld ix,buf\npush ix\npop hl', b'D'),
            ('ld ix,buf\npush hl\nex (sp),ix\npop hl', b'D'),
            ('ld ix,buf\npush hl\nex (sp),ix\npop hl\npush ix\npop hl', b'E'),
            ('rlc a', b'E'), ('set 0,c', b'E'), ('ld iy,buf\nld a,(iy)', b'E'),
            ('push hl\npush af\npop af\npop hl', b'E'), ('ld hl,buf', b'D'),
            ('ld ix,buf\nld l,(ix+1)', b'D'), ('exx\nld hl,buf', b'D')):
        text = f"""org 100h
ld c,31
call 5
{middle}
ld e,(hl)
ld c,2
call 5
jp 0
align 256
buf: db 'D',0,'00000000000000E'
word: dw buf
end
"""
        build('zfar', text, 'nasm', 'z80', patch=z80_pointer)
        result = execute('zfar').strip()
        assert result == expected, (middle, result, expected)
    for index in ('ix','iy'):
        for setup, expected in (('ld hl,buf', b'E'), (f'ld {index},buf', b'D')):
            text = f"""org 100h
ld c,31
call 5
push hl
pop {index}
{setup}
dec {index}
ld e,({index}+1)
ld c,2
call 5
jp 0
buf: db 'D000000000000000E'
end
"""
            build('zindex', text, 'nasm', 'z80', patch=z80_pointer)
            result = execute('zindex').strip()
            assert result == expected, (index, setup, result, expected)
    setup = ' xra a\n adi 1\n mov e,a\n xchg\n inx h\n'
    for middle, saves in (('', 1), (setup, 1), ('entry: nop\n', 2), (' push h\n', 2),
                          (' mov b,m\n', 2), (' sphl\n', 2), ('entry:\n', 2),
                          (' inx sp\n', 2), (' dad sp\n', 2), (' cmp m\n', 2)):
        build('saves', ' org 100h\n mvi c,26\n call 5\n' + middle +
              ' lxi d,80h\n mvi c,20\n call 5\n ret\n end\n', 'nasm')
        code = (work/'saves.asm').read_text().lower()
        assert code.count('push es') == code.count('pop es') == saves, code
    tails = """ org 100h
 mvi e,'X'
 call put
 lxi d,msg
 call print
 jmp 0
put: mvi c,2
 jmp 5
print: mvi c,9
 jmp 5
msg: db 'TAIL$'
 end
"""
    for changed in (tails.replace('c,9', 'c,6'), tails.replace('c,9', 'c,31'),
                    tails.replace('print:', ' org 300h\nprint:')):
        build('tails', changed, 'nasm')
        assert 'jmp l@svr' not in (work/'tails.asm').read_text().lower()
    for flavor in ('nasm', 'asm86', 'masm3', 'drasm86'):
        suffix = '.a86' if flavor in ('asm86', 'drasm86') else '.asm'
        for text in (vector, vector.replace('dw rd', 'dw rd,ind'),
                     vector.replace('dw rd', 'dw rd+0'),
                     vector.replace('dw rd', 'dw ptr\nptr equ rd+0')):
            build('vecptr', text, flavor, patch=distinct_es)
            output = execute('vecptr', timeout=4).strip()
            assert output == b'Y', (flavor, output)
        build('tails', tails, flavor)
        code = (work/('tails'+suffix)).read_text().lower()
        assert code.count('push es') == code.count('pop es') == 1, code
        assert execute('tails').strip() == b'XTAIL', flavor
        build('chain', ' org 100h\n mvi c,11\n call 5\n mvi c,25\n jmp 5\n end\n', flavor)
        code = (work/('chain'+suffix)).read_text().lower()
        assert code.count('push es') == code.count('pop es') == 1, code
        # Console status and current drive need no input files or keystrokes.
        # Force both services to clobber ES even if the emulator preserves it.
        def check_shared_save(assembly):
            prefix = '$' if flavor == 'nasm' else 's'
            prepare, probe = prefix+'prepare:', prefix+'probe:'
            before, rest = assembly.split(prepare)
            calls, after = rest.split(probe)
            assert calls.count('push es') == calls.count('pop es') == 1, (flavor, calls)
            calls, count = re.subn(r'(?m)^([ \t]*int[ \t]+.*)$',
                                   r'\1\n mov ax,2222h\n mov es,ax', calls)
            assert count == 2, (flavor, calls)
            return before + prepare + '''
 push es
 mov ax,1111h
 mov es,ax
''' + calls + probe + f'''
 mov ax,es
 pop es
 cmp ax,1111h
 jne {prefix}failed
''' + after

        for middle in ('', setup):
            build('saves', source.replace('FUNCTION', '11\n call 5\n'+middle+' mvi c,25'),
                  flavor, patch=check_shared_save)
            output = execute('saves')
            assert b'POINTER OK' in output and b'FAILED' not in output, (flavor, output)

        # A join with an ordinary pointer, a half overwrite and a later
        # service all invalidate automatic segment selection.
        for change, count in ((' inx h\n', 1), (' mvi l,0\n', 0),
                              (' jz join\n lxi h,80h\njoin: nop\n', 0),
                              (' jz join\n lxi h,80h\nval equ 42\njoin: nop\n', 0),
                              ('val equ 42\n', 1),
                              (' jmp join\n; comment\njoin: nop\n', 1),
                              (' jmp join\njoin:\n align 4\n', 1),
                              (' jmp $+3\n\nval equ 42\n', 1),
                              (' jmp join\n; separate block\n lxi h,80h\njoin: nop\n', 0),
                              (' jz join\n lxi h,80h\n ds 0\njoin: nop\n', 0),
                              (' jz join\n lxi h,80h\n align 1\njoin: nop\n', 0),
                              (' mvi c,11\n call 5\n', 0), (' push h\n pop h\n', 1)):
            build('faruse', ' mvi c,31\n call 5\n'+change+' mov a,m\n jmp 0\n end\n', flavor)
            path = work / ('faruse.a86' if flavor in ('asm86', 'drasm86') else 'faruse.asm')
            memory = {'nasm': '[es:bx]', 'masm3': 'byte ptr es:[bx]'}.get(flavor, 'es:byte ptr [bx]')
            assert path.read_text().count(memory) == count, (flavor, change)
        for function, dynamic in ((27, False), (31, False), (27, True), (31, True)):
            text = source.replace('FUNCTION', str(function))
            if dynamic:
                text = text.replace(f'prepare: mvi c,{function}', 'prepare: lda selector\n mov c,a')
                text = text.replace(' end\n', f'selector: db {function}\n end\n')
            (work / 'pointer.80').write_text(text)
            result = subprocess.run([str(exe), '--target=cpm86', '--emit='+flavor,
                                     str(work/'pointer.80'), str(work/'check.asm')], capture_output=True)
            warning = b'native BDOS pass-through' if dynamic else b'manual port review required'
            assert result.returncode == 0 and warning in result.stderr, result.stderr

            def patch(assembly):
                # Poison incoming ES: restoring it would destroy the result.
                prefix = '$' if flavor == 'nasm' else 's'
                prepare, probe, failed = (prefix + name for name in ('prepare', 'probe', 'failed'))
                assert assembly.count(prepare + ':') == assembly.count(probe + ':') == 1
                assembly = assembly.replace(prepare + ':', prepare + ':\n\txor ax,ax\n\tmov es,ax\n')
                memory = '[es:bx]' if flavor == 'nasm' else 'es:[bx]'
                check = f'''{probe}:
 mov ax,es
 or ax,ax
 jz {failed}
 mov si,ax
 mov di,bx
 mov dl,{memory}
 push dx
 mov cl,{function}
 int 224
 pop dx
 mov ax,es
 cmp ax,si
 jne {failed}
 cmp bx,di
 jne {failed}
 mov al,{memory}
 cmp al,dl
 jne {failed}
 push bx
 mov cl,11
 int 224
 pop bx
 mov ax,es
 cmp ax,si
 jne {failed}
'''
                return assembly.replace(probe + ':', check)

            build('pointer', text, flavor, patch=patch)
            output = execute('pointer')
            assert b'POINTER OK' in output and b'FAILED' not in output, (flavor, function, output)
        print(flavor, 'shared ES save, 27/31 native ES:BX, far reads and later ES preservation passed', flush=True)
    # DOS must keep these CP/M system-data interfaces unsupported.
    (work/'pointer.80').write_text(source.replace('FUNCTION', '31'))
    result = subprocess.run([str(exe), '--target=msdos', str(work/'pointer.80'),
                             str(work/'dos.asm')], capture_output=True)
    assert result.returncode and b'needs a native port' in result.stderr
