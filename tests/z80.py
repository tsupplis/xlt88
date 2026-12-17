"""Zilog syntax, original branch layout, and native execution on both targets."""
import os
from pathlib import Path
import subprocess
import tempfile
from toolrun import hex_image, root, runner, source_case


def encodings():
    """Check normalized instructions against original opcode bytes via CP/M ASM."""
    forms = {}
    def add(code, text, size=1):
        assert code not in forms
        forms[code] = (text, bytes([code]) + bytes([0x34, 0x12][:size-1]))
    for i, rr in enumerate(('bc','de','hl','sp')):
        add(0x01+i*16, f'ld {rr},1234h', 3)
        add(0x03+i*16, f'inc {rr}')
        add(0x09+i*16, f'add hl,{rr}')
        add(0x0b+i*16, f'dec {rr}')
        if i < 3:
            add(0xc1+i*16, f'pop {rr}')
            add(0xc5+i*16, f'push {rr}')
    regs = ('b','c','d','e','h','l','(hl)','a')
    for i, reg in enumerate(regs):
        add(0x04+i*8, f'inc {reg}')
        add(0x05+i*8, f'dec {reg}')
        add(0x06+i*8, f'ld {reg},34h', 2)
        add(0xc7+i*8, f'rst {i*8}')
        for j, src in enumerate(regs):
            if i != 6 or j != 6:
                add(0x40+i*8+j, f'ld {reg},{src}')
    for i, op in enumerate(('add a,','adc a,','sub ','sbc a,','and ','xor ','or ','cp ')):
        for j, reg in enumerate(regs):
            add(0x80+i*8+j, op+reg)
        add(0xc6+i*8, op+'34h', 2)
    for i, cond in enumerate(('nz','z','nc','c','po','pe','p','m')):
        if cond in ('po','pe'):
            continue
        add(0xc0+i*8, 'ret '+cond)
        add(0xc2+i*8, f'jp {cond},1234h', 3)
        add(0xc4+i*8, f'call {cond},1234h', 3)
    for code, text in {
        0x00:'nop', 0x02:'ld (bc),a', 0x07:'rlca', 0x0a:'ld a,(bc)', 0x0f:'rrca',
        0x12:'ld (de),a', 0x17:'rla', 0x1a:'ld a,(de)', 0x1f:'rra', 0x2f:'cpl',
        0x37:'scf', 0x3f:'ccf', 0x76:'halt', 0xc9:'ret', 0xe3:'ex (sp),hl',
        0xe9:'jp (hl)', 0xeb:'ex de,hl', 0xf3:'di', 0xf9:'ld sp,hl', 0xfb:'ei',
    }.items():
        add(code, text)
    add(0xd3, 'out (34h),a', 2)
    add(0xdb, 'in a,(34h)', 2)
    for code, text in {
        0x22:'ld (1234h),hl', 0x2a:'ld hl,(1234h)', 0x32:'ld (1234h),a',
        0x3a:'ld a,(1234h)', 0xc3:'jp 1234h', 0xcd:'call 1234h',
    }.items():
        add(code, text, 3)
    assert len(forms) == 235
    return zip(*forms.values())


program = (root/'examples/sum.z80').read_text()
# Check label references, spacing, case and quoted separators separately.
pairs = [
    ('LD BC,1234h','lxi b,1234h'), ('ld de,item','lxi d,item'),
    ('ld ( BC ),A','stax b'), ('LD (item),HL','shld item'),
    ('LD HL,(item)','lhld item'), ("ld (hl),','","mvi m,','"),
    ('jp cont','jmp cont'), ('jp p,cont','jp cont'), ('call m,cont','cm cont'),
    ('cont: nop','cont: nop'), ("item: defb 'a,b;!',0","item: db 'a,b;!',0"),
    ('defw item,cont','dw item,cont'), ('end','end')
]
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    source, out = work/'case.asm', work/'out.asm'
    run, assemble = source_case(source, out, 'z80')
    intel, _ = source_case(source, out, 'asm80')
    code, values = encodings()
    run('org 100h\n'+'\n'.join(code)+'\nend\n', '--emit=asm80')
    result = subprocess.run([os.environ.get('ASM80','cpm_asm80'), 'out'], cwd=work,
                            capture_output=True, timeout=45, check=True)
    assert hex_image(work/'out.hex') == b''.join(values), result.stdout

    def normalize(index):
        text = '\n'.join(' '*index + pair[index] for pair in pairs)
        (run if index == 0 else intel)(text, '--emit=asm80')
        return out.read_bytes()
    assert normalize(0) == normalize(1)
    for op in ('LD A,(IX+128)', 'ld hl,(iy)', 'ld ix,bc', 'ld a,i', 'ld (hl),(hl)',
               'ld bc,(de)', 'ld a,(bc+1)', 'ld a,b,c', 'ld a,', 'ret z,',
               'ld ,a', 'exx b', 'djnz', 'rlc af', 'bit 9,a', 'push sp',
               'pop af,hl', 'daa b', 'jp pe,', 'ret po,z', 'jr m,loop', 'cp',
               'ldir a', 'in (hl),(c)', 'out (c),(hl)', 'mov a,b', 'jp nz,(hl)',
               'jp (ix+1)', 'add hl,a', 'call (hl)', 'call z,', 'add a,sp',
               'nop 1', 'rst 7', 'jp nz,loop,other', 'db 1 ! nop'):
        for options in ((), ('--emit=asm80',)):
            message = run('loop: nop\n'+op+'\nend\n', *options, ok=False)
            assert 'xlt88:2:' in message, (op, message)
    # $+2 must be the following instruction, and $+1 is inside JR.
    for cond, jump in (('', 'jmp'), ('nz,', 'jnz'), ('z,', 'jz'), ('c,', 'jc'), ('nc,', 'jnc')):
        run(f'jr {cond}$+2\nret\n')
        direct = assemble()
        intel(f' {jump} done\ndone: ret\n')
        assert direct == assemble()
    run('jr $+1\nret\n', ok=False)
    for gap in (127,128):
        run(f'jr done\nds {gap}\ndone: ret\n', ok=gap == 127)
    for gap in (125,126):
        run(f'top: nop\nds {gap}\njr top\n', ok=gap == 125)
    run('jr done\ndone: ret\n', '--emit=asm80', ok=False)
    state = work/'case.sym'
    run('jr done\ndone: ret\n', '--state-out='+str(state))
    run('jp done\ndone: ret\n', '--state-in='+str(state), ok=False)
    # Changing only JR to JP moves the next instruction by one byte.
    run('jp 105h\njr nz,done\ndone: ret\n')
    run('jp 105h\njp nz,done\ndone: ret\n', ok=False)
    macros = """org 100h
say macro arg,bitno
 local ok
 ld e,arg
 set bitno,e
 jr ok
 ld e,'?'
ok: ld c,2
 call 5
 endm
 if 1
 rept 2
 say 'A',1
 endm
 else
 bad
 endif
 jp 0
 end
"""
    for bad in (macros.replace('say \'A\',1','say \'A\',9'), macros.replace(' endm','',1),
                'foo macro\n foo\n endm\n foo\n', 'rept 1\n ld a,b,c\n endm\n'):
        run(bad,ok=False)
    for target in ('cpm86', 'msdos'):
        _, build, execute = runner(work, target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            build('zmacro', macros, flavor, 'z80')
            assert execute('zmacro',timeout=5).strip() == b'CC'
            build('ztest', program.replace('\n','\r\n')+'\x1aignored', flavor, 'z80')
            result = execute('ztest')
            assert b'Z80 OK' in result and b'FAILED' not in result, (target, flavor, result)
    _, build, execute = runner(work, 'cpm86')
    build('zsplit', program, 'asm86', 'z80', compact=True)
    assert b'Z80 OK' in execute('zsplit')
print('Z80: 235 opcode encodings, diagnostics, JR layout and 17 native executions passed')
