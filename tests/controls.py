"""Translation controls, liveness and source/assembly correspondence."""
from pathlib import Path
import subprocess
import tempfile
from toolrun import exe, runner, root

sample = """ org 100h
 mvi a,10h
 call leaf
 jnz failed
 mvi c,9
 lxi d,msg
 call 5
failed: jmp 0
leaf: sui 10h
 rz
 stc
 ret
msg: db 'OK$'
 end
"""
# The caller discards flags on both calls. The routine still reads Z for
# RZ and, for 10h - 1, requires the 8080 AC bit clear in the saved PSW.
split = """ org 100h
 mvi a,10h
 call split
 cpi 0fh
 jnz fail
 mvi a,1
 call split
 cpi 0
 jnz fail
 lxi d,ok
 mvi c,9
 call 5
fail: jmp 0
;[R]
split: sui 1
 rz
 push psw
 pop b
 mov a,c
 ani 10h
 jnz fail
 mov a,b
 ret
;[NOR]
ok: db 'OK$'
 end
"""

# Exercise the shared setup on changing data, plus a separate entry
# that bypasses a load. The helper must leave the return stack intact.
shared = ' org 100h\n' + ''.join(
    f' lxi h,{n}\n shld cell\n lhld cell\n call check\n cpi {n}\n jnz bad\n'
    for n in range(1,8)) + """ lxi h,42
 jmp direct
 lhld cell
direct: call check
 cpi 42
 jnz bad
 lxi d,ok
 mvi c,9
 call 5
bad: jmp 0
check: mov a,l
 ret
cell: dw 0
ok: db 'OK$'
 end
"""

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    source = work/'test.80'
    output = work/'test.asm'

    def translate(body, *options, reject=False):
        source.write_text(body)
        output.write_bytes(b'unchanged')
        result = subprocess.run([str(exe), *options, source, output], cwd=work,
                                capture_output=True, timeout=5)
        assert result.returncode == int(reject), (options, result.stderr)
        if reject:
            assert output.read_bytes() == b'unchanged'
        return output.read_text().rstrip('\x1a'), result.stdout.decode(), result.stderr.decode()

    plain, _, _ = translate(sample)
    assert translate(sample,'--opt-size')[0] == plain
    translate(sample,'--opt-size','--emit=asm80',reject=True)
    translate(sample,'--opt-size','--target=cpm86','--emit=asm86','--model=compact',reject=True)
    diagnostic = (root/'examples/tst8080.asm').read_text().rstrip('\x1a')
    sized, decisions, _ = translate(diagnostic,'--opt-size','--opt-report')
    assert '\tapplied\topt-size\t' in decisions and 'call L@size' in sized
    assert translate(diagnostic,'--opt-size')[0] == sized
    assert 'call L@setup' in translate(shared,'--opt-size','--return-flags=all')[0]
    def setup_group(n):
        return ' org 100h\n' + ' mvi e,42\n call useit\n'*n + ' jmp 0\nuseit: mov a,e\n ret\n end\n'
    assert 'call L@setup' in translate(setup_group(6),'--opt-size')[0]
    assert 'call L@setup' not in translate(setup_group(4),'--opt-size')[0]
    scoped_setup = setup_group(6).replace(' org 100h', ' org 100h\n;[NOSIZE]\n mvi e,42\n call useit\n;[SIZE]')
    code = translate(scoped_setup,'--opt-size','--directives')[0]
    assert code.count('call L@setup') == 6 and code.count('call $useit') == 1, code
    for bad in (';[SIZE]', ';[NOSIZE]', ';[CSEG]', ';[DSEG]', ';[AUTO]'):
        translate(bad+'\n'+sample,'--directives',reject=True)
    code, trace, _ = translate(sample, '--trace-blocks', '--list-80', '--list-86')
    assert plain == code
    assert 'block\t9\t10\t' in trace and 'next=11' in trace
    assert 'pred=3' in next(row for row in trace.splitlines() if row.startswith('block\t9\t'))
    assert 'live\t10\trz\tuse=Z' in trace
    assert '80\t2\t0100\t' in trace and 'mvi a,10h' in trace
    assert 'jnz $failed' in plain
    long, decisions, _ = translate(sample, '--no-short-jumps', '--opt-report')
    assert 'jnz $failed' not in long and 'jmp $failed' in long
    assert 'disabled by' in decisions
    assert plain == translate(sample, '--no-short-jumps', '--short-jumps')[0]
    leaf = ' org 100h\n sui 1\n ret\n end\n'
    assert 'xor ah' in translate(leaf)[0]
    code, _, warning = translate(leaf, '--return-flags=unused')
    assert 'xor ah' not in code and 'ignore' in warning
    caller = ' org 100h\n sui 1\n call leaf\n xra a\n ret\nleaf: ret\n end\n'
    assert 'xor ah' not in translate(caller)[0]
    assert 'xor ah' in translate(caller, '--return-flags=all')[0]
    scoped = ' org 100h\n[R B 80 86]\n sui 1\n ret\n[NOR NOB NO80 NO86]\n sui 2\n ret\n end\n'
    code, trace, warning = translate(scoped, '--directives')
    assert code.count('xor ah') == 1 and 'ignore' in warning
    for prefix in ('80', '86', 'live'):
        assert prefix+'\t3\t' in trace and prefix+'\t6\t' not in trace, trace
    for invalid in ('[]', '[NOJ BAD]', '[R', '[R] nop'):
        translate(invalid+'\n'+leaf, '--directives', reject=True)
    translate(sample, '--trace-blocks', '--emit=asm80', reject=True)
    translate(sample, '--opt-report', '--list-86', reject=True)
    translate(sample, '--return-flags=maybe', reject=True)
    # A conditional return reads its condition. Its untaken path still uses AC.
    conditional = ' org 100h\n sui 1\n rz\n push psw\n pop b\n ret\n end\n'
    assert 'xor ah' in translate(conditional, '--return-flags=unused')[0]
    for dialect in ('asm80', 'm80', 'mac', 'rmac'):
        text = ';[NOJ]\n jz one\none: nop\n;[J]\n jz two\ntwo: ret\n end\n'
        assert 'jz $one' in translate(text, '--dialect='+dialect)[0]
        code = translate(text, '--dialect='+dialect, '--directives')[0]
        assert 'jmp $one' in code and 'jz $two' in code, code
    # After section grouping, the NOJ still applies at the original position.
    sections = """ dseg
;[NOJ]
msg: db 0
 cseg
 jz one
one: ret
 end
"""
    code, _, _ = translate(sections, '--dialect=rmac', '--directives')
    assert 'jmp $one' in code, code
    # The branch, not just the preceding decrement, must permit LOOP.
    counted = """ org 100h
top: nop
 dcx b
 mov a,c
 ora b
;[NOJ]
 jnz top
 xra a
 ret
 end
"""
    assert 'loop $top' in translate(counted)[0]
    assert 'loop $top' not in translate(counted, '--directives')[0]
    for os in ('msdos', 'cpm86'):
        command, build, execute = runner(work, os)
        for flavor in ('nasm', 'asm86', 'masm3', 'drasm86'):
            options = ['--target='+os, '--emit='+flavor]
            baseline = translate(sample, *options)[0]
            args = [*options, '--trace-blocks', '--list-80', '--list-86']
            code, trace, _ = translate(sample, *args)
            assert baseline == code
            rows = [r.split('\t', 3) for r in trace.splitlines() if r.startswith('86\t')]
            if flavor == 'nasm':
                assert all(int(r[1]) for r in rows[4:]), rows
            assert [int(r[2]) for r in rows] == list(range(1, len(rows)+1))
            assert [r[3] for r in rows] == code.splitlines(), (flavor, trace)
            # Exercise long conditional branches, preserving live Z across a return.
            build('ctrl', sample, flavor, options=('--no-short-jumps', '--return-flags=all'))
            assert execute('ctrl').strip() == b'OK'
            build('share', shared, flavor, options=('--opt-size','--return-flags=all'))
            assert execute('share',timeout=5).strip() == b'OK'
            build('sized', diagnostic, flavor, options=('--opt-size',))
            assert b'CPU IS OPERATIONAL' in execute('sized',timeout=10)
            build('unused', split, flavor, options=('--directives',))
            assert execute('unused').strip() == b'OK'
print('Translation controls and listings passed on both targets and four emitters')
