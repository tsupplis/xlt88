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
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    _, build, execute = runner(work, 'cpm86')
    for middle, saves in (('', 1), ('entry: nop\n', 2), (' push h\n', 2),
                          (' mov b,m\n', 2), (' sphl\n', 2), ('entry:\n', 2)):
        build('saves', ' org 100h\n mvi c,26\n call 5\n' + middle +
              ' lxi d,80h\n mvi c,20\n call 5\n ret\n end\n', 'nasm')
        code = (work/'saves.asm').read_text().lower()
        assert code.count('push es') == code.count('pop es') == saves, code
    for flavor in ('nasm', 'asm86', 'masm3', 'drasm86'):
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

        build('saves', source.replace('FUNCTION', '11\n call 5\n mvi c,25'),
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
