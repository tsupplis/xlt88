"""Native Z80 extensions. Observe register state and documented F bits."""
from pathlib import Path
import tempfile
from toolrun import runner, source_case

program = """.z80
org 100h
ld ix,stacktop
ld sp,ix
ld bc,0
xor a
ld d,12h
ld e,34h
ld h,d
ld l,e
jp nz,fail
ld a,b
or c
jp nz,fail
ld a,h
cp 12h
jp nz,fail
ld a,l
cp 34h
jp nz,fail
ld bc,1234h
push bc
ld hl,(stacktop-2)
pop bc
ld a,h
cp 12h
jp nz,fail
ld a,l
cp 34h
jp nz,fail
ld bc,0123h
ld de,4567h
ld hl,89abh
exx
ld bc,2345h
ld de,6789h
ld hl,0abcdh
exx
ld a,b
cp 1
jp nz,fail
ld a,e
cp 67h
jp nz,fail
ld a,h
cp 89h
jp nz,fail
exx
ld a,c
cp 45h
jp nz,fail
ld a,l
cp 0cdh
jp nz,fail
ld b,0
ld c,47
ld de,0
xor a
scf
cycle: inc de
djnz cycle
jp nz,fail
jp nc,fail
ld a,d
cp 1
jp nz,fail
ld a,e
or a
jp nz,fail
ld a,c
cp 47
jp nz,fail
ld b,3
ld d,0
count: inc d
djnz count
ld a,d
cp 3
jp nz,fail
ld ix,buf+1
ld iy,buf
ld (iy),81h
ld a,(ix-1)
cp 81h
jp nz,fail
ld (ix+2),a
ld b,(iy+3)
set 2,b
res 7,b
ld a,b
cp 5
jp nz,fail
scf
bit 7,(ix+2)
jp z,fail
jp p,fail
jp pe,fail
jp nc,fail
res 7,(iy+3)
set 3,(ix+2)
inc (iy+3)
dec (iy+3)
ld a,1
add a,(ix+2)
cp 10
jp nz,fail
push ix
pop iy
inc iy
dec iy
ld (iy),b
ld a,(ix)
cp 5
jp nz,fail
ld (saved),ix
ld hl,buf
push hl
ex (sp),ix
pop de
ld a,(ix)
cp 81h
jp nz,fail
ld iy,(saved)
ld de,2
add iy,de
ld a,(iy)
cp 9
jp nz,fail
ld hl,buf
res 0,(hl)
bit 0,(hl)
jp po,fail
jp nz,fail
ld a,7fh
add a,1
jp po,fail
ex af,af'
ld a,10h
sub 1
ex af,af'
jp po,fail
cp 80h
jp nz,fail
ex af,af'
push af
pop bc
ld a,c
and 0d7h
cp 12h
jp nz,fail
ld a,99h
add a,1
daa
jp nc,fail
jp nz,fail
ld a,20h
sub 1
daa
cp 19h
jp nz,fail
ld a,80h
rlc a
jp nc,fail
jp pe,fail
rr (ix+1)
jp nc,fail
ld a,(ix+1)
cp 82h
jp nz,fail
sra a
cp 0c1h
jp nz,fail
ld de,okmsg
jp show
fail: ld de,badmsg
show: ld c,9
ex af,af'
call 5
jp 0
buf: ds 5
okmsg: db 'Z80 EXT OK$'
badmsg: db 'FAILED$'
saved: dw 0
ds 256
stacktop: db 0
end
"""
# Input A/F, operation, expected A and documented S Z H P/V N C bits.
# Include cases where the result's parity disagrees with signed overflow.
vectors = [
    (0x7f,0,'add a,1',0x80,0x94), (0xff,0,'add a,1',0,0x51),
    (0x7f,1,'adc a,0',0x80,0x94), (0,1,'sbc a,0',0xff,0x93),
    (0x80,0,'sub 1',0x7f,0x16), (0x10,0,'cp 1',0x10,0x12),
    (0x7f,1,'inc a',0x80,0x95), (0x80,1,'dec a',0x7f,0x17),
    (0,0,'and 255',0,0x54), (0,0,'xor 3',3,4), (0x80,0,'or a',0x80,0x80),
    (0x99,0,'add a,1\ndaa',0,0x55), (0x20,0,'sub 1\ndaa',0x19,2),
    (0,0,'sub 1\ndaa',0x99,0x87), (0,0,'bit 3,a',0,0x54),
    (0xff,1,'bit 7,a',0xff,0x91), (0xff,0xd7,'res 7,a',0x7f,0xd7),
    (0,0xd7,'set 0,a',1,0xd7), (0,0xc5,'cpl',0xff,0xd7),
    (0,0xd7,'scf',0,0xc5), (0,0xc5,'ccf',0,0xd4),
    (0x80,0x54,'rlca',1,0x45), (0x80,0,'rlc a',1,1),
    (1,0,'rrc a',0x80,0x81), (0x80,1,'rl a',1,1), (1,1,'rr a',0x80,0x81),
    (0x80,0,'sla a',0,0x45), (0x81,0,'sra a',0xc0,0x85),
    (1,0,'srl a',0,0x45), (0,0xd7,'ld hl,4095\nld de,1\nadd hl,de',0,0xd4),
    (0,0x44,'ld iy,32768\nadd iy,iy',0,0x45),
]

def flag_cases():
    lines = ['org 100h']
    for i, (a, f, op, result, flags) in enumerate(vectors):
        lines += [f'ld hl,{256*a+f}', 'push hl', 'pop af', op, 'push af', 'pop de',
                  f'ld bc,{i}', f'cp {result}', 'jp nz,bad', 'ld a,e', 'and 215',
                  f'cp {flags}', 'jp nz,bad']
    lines += ['ld de,success', 'jr report', 'bad: ld a,c', 'add a,65', 'ld (error),a',
              'ld de,error', 'report: ld c,9', 'call 5','jp 0',
              "error: db '?$'", "success: db 'FLAGS OK$'", 'end']
    return '\n'.join(lines)


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    run, _ = source_case(work/'case.z80',work/'case.asm','z80')
    pairs = '''ld ix,1
ld bc,0
xor a
ld d,12h
ld e,34h
ld h,d
ld l,e
push af
pop bc
ret
'''
    run(pairs, '--emit=nasm')
    code = (work/'case.asm').read_text().lower()
    assert 'xor cx, cx' in code and 'mov dx, ' in code and 'mov bx, dx' in code, code
    run(pairs.replace('xor a','push af\npop hl'), '--emit=nasm')
    assert 'xor cx, cx' not in (work/'case.asm').read_text().lower()
    for op in ('djnz top', 'ld ix,100h', 'ld b,(iy-128)', 'ld (ix+127),7',
               'exx', "ex af,af'", 'bit 7,b', 'res 1,(hl)', 'set 3,(ix)',
               'daa', 'push af', 'pop af', 'ret po','jp pe,top'):
        run('top: nop\n'+op+'\nret\n')
        run('top: nop\n'+op+'\nret\n','--emit=asm80',ok=False)
    for op in ('ld a,(ix+128)','ld b,(iy-129)','ld (iy+1),(hl)','ld ix,iy',
               'ld (hl),ix','ld (ix+),1','ld ix,(iy)','bit 8,a','set -1,c',
               'bit 3,ix','res 0,1','bit (1),a','ex af,af','exx a','djnz c,top',
               'djnz $+1','djnz $+130','djnz $-127','jr pe,top','jp (ix+1)'):
        assert 'xlt88:2:' in run('top: nop\n'+op+'\nret\n',ok=False), op
    for op in ('ld ix,entry', 'ld iy,(entry)', 'ld (entry),ix', 'ld ix,(ptr)'):
        message = run('entry: '+op+'\nld a,(ix)\njp 0\nptr: dw entry\n',
                      '--target=cpm86', '--emit=asm86', '--model=compact', ok=False)
        assert 'compact layout' in message, (op, message)
    for target in ('msdos','cpm86'):
        _, build, execute = runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            build('zext',program,flavor,'z80')
            result = execute('zext')
            assert b'Z80 EXT OK' in result and b'FAILED' not in result, (target,flavor,result)
            build('zshared',program,flavor,'z80',options=['--opt-size'])
            assert b'Z80 EXT OK' in execute('zshared')
            if flavor == 'nasm':
                plain = (work/'zext.asm').read_text()
                shared = (work/'zshared.asm').read_text()
                assert 'call L@zhelp' not in plain
                assert shared.count('call L@zhelp2') >= 2 and shared.count('call L@zhelp3') >= 2
            build('zflag',flag_cases(),flavor,'z80')
            result = execute('zflag')
            assert b'FLAGS OK' in result, (target,flavor,result,ord(result[:1])-65)
            print(target,flavor,'Z80 extensions and',len(vectors),'flag checks passed',flush=True)

    build('zsplit',program,'asm86','z80',compact=True)
    assert b'Z80 EXT OK' in execute('zsplit')
