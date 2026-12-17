"""Memory-loaded service candidates: valid arms and target-specific unmatched behavior."""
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
 jmp save
string: mvi a,9
 lxi d,msg
save: sta selector
 call disturb
 MUTATE
 lda selector
 mov c,a
 call 5
 lxi d,done
 mvi c,9
 call 5
 jmp 0
disturb: mvi a,255
 ret
selector:
 ds 1
msg: db 'STRING$'
done: db 'DONE$'
 end
'''
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    for target in ('cpm86', 'msdos'):
        _, build, execute = runner(work, target)
        for flavor in ('nasm', 'asm86', 'masm3', 'drasm86'):
            for choice, expected in ((0, b'STRINGDONE'), (1, b'XDONE')):
                build('memsvc', source.replace('CHOICE', str(choice)).replace('MUTATE', ''), flavor)
                output = execute('memsvc')
                assert expected in output, (target, flavor, choice, output)
            guarded = source.replace('CHOICE', '0').replace('MUTATE', '').replace(
                ' mov c,a\n call 5', ' mov c,a\n xra a\n cz 5')
            build('guarded', guarded, flavor)
            assert b'STRINGDONE' in execute('guarded')
            renamed = source.replace('selector', 'routebyte').replace('save:', 'storeit:').replace('jmp save', 'jmp storeit')
            build('renamed', renamed.replace('CHOICE', '0').replace('MUTATE', ''), flavor)
            assert b'STRINGDONE' in execute('renamed')
            # An indirect write is native memory, not a proof of a stored value.
            # It must never fall through to the final supported service arm.
            mutation = 'lxi h,selector\n mvi m,255'
            build('memsvc', source.replace('CHOICE', '0').replace('MUTATE', mutation), flavor)
            output = execute('memsvc')
            assert b'STRING' not in output, output
            assert (b'DONE' in output) == (target == 'cpm86'), output
            # A singleton candidate still needs a check.
            singleton = source.replace('mvi a,2\n', 'mvi a,9\n')
            build('memsvc', singleton.replace('CHOICE', '1').replace('MUTATE', mutation), flavor)
            assert (b'DONE' in execute('memsvc')) == (target == 'cpm86')
            print(target, flavor, 'stored selectors: both arms, alias mutation and singleton guard passed', flush=True)
    for bad in (source.replace('mvi a,2\n', 'in 1\n'), source.replace('mvi a,2\n', 'mvi a,38\n')):
        (work / 'bad.80').write_text(bad.replace('CHOICE', '1').replace('MUTATE', ''))
        (work / 'keep.asm').write_text('preserve')
        result = subprocess.run([str(exe), '--target=msdos', str(work / 'bad.80'), str(work / 'keep.asm')], capture_output=True)
        assert result.returncode and (work / 'keep.asm').read_text() == 'preserve', result.stderr

    loop = ''' org 100h
 mvi a,2
 sta route
 lda route
 mov c,a
 mvi e,'X'
again: push b
 push d
 call 5
 pop d
 pop b
 call count
 ani 1
 jnz again
 jmp 0
count: lda visits
 inr a
 sta visits
 ret
route: ds 1
visits: db 0
 end
'''
    _, build, execute = runner(work,'msdos')
    build('saved',loop,'nasm')
    assert execute('saved').strip() == b'XX'
    build('guard',loop.replace(' lda route',' lxi h,route\n mvi m,9\n lda route'),'nasm')
    assert not execute('guard').strip()
    for bad in (loop.replace('pop d','pop h'), loop.replace('inr a','inr c'),
                loop.replace('mvi a,2','jz again\n mvi a,2')):
        (work/'bad.80').write_text(bad)
        result = subprocess.run([str(exe),'--target=msdos',str(work/'bad.80'),
                                 str(work/'keep.asm')],capture_output=True)
        assert result.returncode and b'statically proven' in result.stderr, result.stderr
