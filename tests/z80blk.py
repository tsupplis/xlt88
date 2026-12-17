"""Z80 block instructions, word arithmetic, named offsets and indexed jumps."""
from pathlib import Path
import re
import tempfile
from toolrun import runner, source_case

memory = 'ldi ldd ldir lddr cpi cpd cpir cpdr'.split()
ports = 'ini ind inir indr outi outd otir otdr'.split()


def check(reg, value):
    return f'ld a,{reg}\ncp {value}\njp nz,fail\n'


def flags(value):
    return f'push af\npop de\nld a,e\nand 215\ncp {value}\njp nz,fail\n'


def program(body, data=''):
    return f"""org 100h
{body}
ld de,good
jr show
fail: ld de,bad
show: ld c,9
call 5
jp 0
good: db 'PASS$'
bad: db 'FAIL$'
{data}
end
"""


def extended():
    body = 'ld sp,stacktop\nld (saved),sp\nld sp,(saved)\n'
    body += 'ld bc,1234h\nld (saved),bc\nld de,(saved)\n' + check('d',18) + check('e',52)
    body += 'ld de,5678h\nld (saved),de\nld bc,(saved)\n' + check('b',86) + check('c',120)
    for a, result, f in ((0,0,66),(1,255,147),(128,128,135),(16,240,131)):
        body += f'ld a,{a}\nneg\n' + flags(f) + check('d',result)
    for op, a, mem, result, stored, f in (
            ('rld',0x12,0x34,0x13,0x42,1), ('rrd',0x12,0x34,0x14,0x23,5),
            ('rrd',0x80,0,0x80,0,129), ('rld',0,0,0,0,69)):
        body += f'ld hl,saved\nld (hl),{mem}\nld a,{a}\nscf\n{op}\n'
        body += flags(f) + check('d',result) + check('(hl)',stored)
    return program(body, 'saved: dw 0\nds 256\nstacktop: db 0')


def register_ports():
    body = ''
    for reg in 'abcdehl':
        body += f'ld bc,1234h\nld de,5678h\nld a,37\nscf\nin {reg},(c)\n'
        body += f'out (c),{reg}\n' + flags(0x85) + check('d',129 if reg == 'a' else 37)
    return program(body)


def stub_register_ports(asm):
    # Verify BC at input and the actual output byte. The port can change
    # between operations when the input destination is B or C.
    asm, ins = re.subn(r'(?im)^\s*in\s+al,\s*dx\s*$',
                       '\tcmp dx,1234h\n\tje $+3\n\thlt\n\tmov al,129', asm)
    asm, outs = re.subn(r'(?im)^\s*out\s+dx,\s*al\s*$',
                        '\tpushf\n\tcmp al,129\n\tje $+3\n\thlt\n\tpopf', asm)
    assert ins == outs == 7
    return asm


# ADD HL,SP must use the value before the shared helper's CALL.
shared_add = """ org 100h
 ld sp,top
 ld hl,0
 add hl,sp
 ld de,top
 or a
 sbc hl,de
 jp nz,fail
 ld hl,0fffh
 ld bc,1
 xor a
 add hl,bc
 push af
 pop de
 ld a,e
 and 215
 cp 84
 jp nz,fail
 ld a,h
 cp 16
 jp nz,fail
 add hl,hl
 ld a,h
 cp 32
 jp nz,fail
 ld de,good
 jr show
fail: ld de,bad
show: ld c,9
 call 5
 jp 0
good: db 'PASS$'
bad: db 'FAIL$'
 ds 256
top: db 0
 end
"""


def words():
    body = ''
    # Explicit S Z H P/V N C expectations, including carry and signed overflow.
    for op, pair, lhs, rhs, carry, result, f in (
        ('adc','bc',0,0,1,1,0), ('adc','de',32767,0,1,32768,0x94),
        ('adc','hl',32768,32768,0,0,0x45), ('adc','bc',65535,0,1,0,0x51),
        ('sbc','de',32768,1,0,32767,0x16), ('sbc','bc',0,0,1,65535,0x93),
        ('sbc','hl',1,1,0,0,0x42), ('sbc','sp',4096,1,0,4095,0x12)):
        body += f'ld hl,{lhs}\nld {pair},{rhs}\nxor a\n'
        if carry:
            body += 'scf\n'
        body += f'{op} hl,{pair}\n'
        if pair == 'sp':
            body += 'ld sp,stacktop\n'
        body += flags(f) + check('h',result >> 8) + check('l',result & 255)
    return program(body, 'ds 256\nstacktop: db 0')


def blocks():
    body = ''
    for op in memory:
        inc = 'd' not in op[2:]
        start = 0 if inc else 2
        step = 1 if inc else -1
        repeat = op.endswith('r')
        copy = op.startswith('ld')
        count = (3 if copy else 2) if repeat else 1
        pos = start + step*count
        body += f'ld hl,src+{start}\nld de,dst+{start}\nld bc,3\nxor a\nscf\nld a,16\n{op}\n'
        # Save AF before comparing the two relocated pointers.
        body += 'push af\npush hl\npop ix\n'
        body += f'ld hl,dst{pos if copy else start:+d}\nor a\nsbc hl,de\njp nz,fail\n'
        body += f'push ix\npop de\nld hl,src{pos:+d}\nor a\nsbc hl,de\njp nz,fail\n'
        body += check('b',0) + check('c',3-count)
        f = (0x41 if repeat else 0x45) if copy else (0x47 if repeat else (0x17 if inc else 0x97))
        body += 'pop af\n' + flags(f) + check('d',16)
        if copy:
            for i in range(count):
                at = start + i*step
                body += check(f'(dst+{at})', (1,16,17)[at])
                body += f'xor a\nld (dst+{at}),a\n'
    body += 'ld hl,src\nld bc,3\nld a,0\nor a\ncpir\n' + flags(0x92) + check('c',0)
    body += 'ld hl,src\nld bc,0\nld a,1\nor a\ncpdr\n' + flags(0x46) + check('b',255) + check('c',255)
    body += 'ld hl,src\nld de,src+1\nld bc,2\nldir\n' + check('(src+2)',1)
    return program(body, 'src: db 1,16,17\ndst: ds 3')


indexed = program("""ld ix,buf+1
ld iy,buf
ld (ix-delta),2
ld a,(iy+delta-1)
ld (iy+delta),a
inc (ix+delta)
set 2,(iy+delta)
sla (iy+delta)
add a,(ix+delta)
cp 5
jp nz,fail
bit 3,(iy+delta)
jp z,fail""", 'delta equ one+0\none equ 1\nbuf: db 0,0,2')
jumps = program("""ld ix,next
jp (ix)
jp fail
next: ld iy,(ptr)
jp (iy)
jp fail
done: nop""", 'ptr: dw done')


def port_cases():
    body = ''
    for op in ports:
        # Synthetic IN returns the high port byte. OUT receives 0x80.
        inc = 'd' not in op
        count = 2 if op.endswith('r') else 1
        start = 0 if inc else 1
        body += f'ld hl,buf+{start}\nld bc,766\nld de,1234h\nld a,37\n{op}\n'
        body += 'push af\n' + check('b',2-count) + check('c',254)
        body += check('d',18) + check('e',52)
        body += f'ld de,buf{start + (count if inc else -count):+d}\nor a\nsbc hl,de\njp nz,fail\npop af\n'
        if op.startswith('i'):
            body += flags({'ini':0x15, 'ind':4, 'inir':0x55, 'indr':0x44}[op]) + check('d',37)
            for i in range(count):
                at = start + (i if inc else -i)
                body += check(f'(buf+{at})',2-i) + f'ld a,128\nld (buf+{at}),a\n'
        else:
            # At the aligned buffer, updated L is 1, 0, 2 or 255 respectively.
            body += flags({'outi':6, 'outd':2, 'otir':0x42, 'otdr':0x53}[op])
            body += check('d',37)
    body += 'ld hl,buf\nld bc,254\ninir\n' + flags(0x55)
    body += check('(buf)',0) + check('(buf+255)',1) + check('b',0)
    return program(body, 'align 256\nbuf: db 128,128\nds 254')


def stub_ports(asm):
    asm, inputs = re.subn(r'(?im)^\s*in\s+al,\s*dx\s*$', '\tmov al,dh', asm)
    asm, outputs = re.subn(r'(?im)^\s*out\s+dx,\s*al\s*$',
                           '\tcmp al,128\n\tje $+3\n\thlt\n\tcmp dx,cx\n\tje $+3\n\thlt', asm)
    assert inputs == 5 and outputs == 4
    return asm


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    run, assemble = source_case(work/'case.z80',work/'case.asm','z80')
    for op in ('im 0','im 1','im 2','reti','retn','ld i,a','ld r,a','ld a,i','ld a,r'):
        assert 'hardware port' in run(op+'\n',ok=False)
    for op in ('neg','rld','rrd','in d,(c)','out (c),e','ld (1234h),bc','ld sp,(1234h)'):
        width = 4 if '1234h' in op else 2
        run(f'jr $+{width+2}\n{op}\nret\n')
        run(f'{op}\nret\n','--emit=asm80',ok=False)
    compact = ('--target=cpm86','--emit=asm86','--model=compact')
    protected = 'org 100h\nld hl,{}\n{}\nld ix,(ptr)\njp (ix)\nnext: jp 0\nptr: dw next\nbuf: db 0\n'
    for op in ('rrd','rld','ld (ptr),bc','ld (ptr+1),de','ld (ptr),sp','ld sp,(ptr)'):
        assert 'compact layout' in run(protected.format('ptr',op),*compact,ok=False)
    writes = ['set 7,(hl)', 'res 0,(hl)'] + [op+' (hl)' for op in 'rlc rrc rl rr sla sra srl'.split()]
    for op in ('inc (hl)', 'dec (hl)', 'ld (hl),a', 'ld (hl),0'):
        for prefix in ('bit 0,(hl)', 'bit 7,b\nld a,1', 'ld a,(hl)'):
            sequence = prefix+'\n'+op
            run(protected.format('buf',sequence),*compact)
            for address in ('ptr','ptr+1'):
                error = run(protected.format(address,sequence),*compact,ok=False)
                assert 'compact layout' in error, (sequence,error)
    for op in writes:
        run(protected.format('buf',op),*compact)
        for address in ('ptr','ptr+1'):
            error = run(protected.format(address,op),*compact,ok=False)
            assert 'compact layout' in error, (op,error)
    run(protected.format('ptr','bit 0,(hl)\nset 0,b\nrlc a'),*compact)
    run(protected.format('ptr','m: nop\ndjnz m'),*compact)
    run(protected.format('ptr','bit 0,(hl)\nres 0,(hl)'),*compact,ok=False)
    run(protected.format('buf','dec hl\nsrl (hl)'),*compact,ok=False)
    for op in memory + ports + ['adc hl,de','sbc hl,sp','jp (ix)','jp (iy)']:
        run(op+'\nret\n')
        run(op+'\nret\n','--emit=asm80',ok=False)
    for op in ['cpi 0','adc ix,bc','sbc hl,a','jp (iy+0)','jp z,(ix)','ld b,(ix+de)',
               'ld a,(ix+missing)','ld (iy+top),b','inc (ix+big)','bit 1,(iy-big-1)']:
        run('top: nop\n'+op+'\nbig equ 128\n',ok=False)
    run('ld b,(ix+big-1)\nld (iy-big),b\nbig equ 128\n')
    run('ld b,(ix+count)\ncount equ other\nother equ count\n',ok=False)
    for op in memory + ports + ['adc hl,hl','sbc hl,bc','jp (ix)','jp (iy)']:
        run(f'jr $+4\n{op}\nret\n')
        run(f'jr $+3\n{op}\nret\n',ok=False)
    for op in ('ld ix,next\njp (iy)', 'ld hl,next\njp (ix)', 'ld ix,next\njp (hl)',
               'ldir\nld ix,(ptr)\njp (ix)', 'inir\nld iy,(ptr)\njp (iy)'):
        run(op+'\nnext: jp 0\nptr: dw next\n','--target=cpm86','--emit=asm86','--model=compact',ok=False)
    for target in ('msdos','cpm86'):
        _, build, execute = runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            for name, text in [('zed',extended()),('zword',words()),('zblock',blocks()),('zoffset',indexed),('zjump',jumps)]:
                build(name,text,flavor,'z80')
                result = execute(name)
                assert b'PASS' in result and b'FAIL' not in result, (target,flavor,name,result)
            build('zadds',shared_add,flavor,'z80',options=['--opt-size'])
            assert b'PASS' in execute('zadds')
            if flavor == 'nasm':
                assert (work/'zadds.asm').read_text().count('call L@zhelp1') == 3
            build('zports',port_cases(),flavor,'z80')
            build('zregio',register_ports(),flavor,'z80')
            if flavor == 'nasm':
                build('zregio',register_ports(),flavor,'z80',patch=stub_register_ports)
                assert b'PASS' in execute('zregio')
                build('zstub',port_cases(),flavor,'z80',patch=stub_ports)
                assert b'PASS' in execute('zstub')
            print(target,flavor,'Z80 blocks, words, offsets and jumps passed',flush=True)
    for name, text in [('zed',extended()),('zblock',blocks()),('zoffset',indexed),('zjump',jumps)]:
        build(name,text,'asm86','z80',compact=True)
        assert b'PASS' in execute(name), name
