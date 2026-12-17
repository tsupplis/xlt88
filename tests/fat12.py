"""Checked DOS 1.x disk adapter. The FAT fixtures replace only AH=1Bh."""
from pathlib import Path
import tempfile
from toolrun import runner, env, root, exe

def consumer(clusters, shift, mask):
    text = ' org 100h\n'
    for service, checks in ((31,{2:shift,3:(1<<shift)-1,5:(clusters-1)&255,6:(clusters-1)>>8}),
                            (27,mask)):
        text += f' mvi c,{service}\n call 5\n'
        pos = 0
        for offset, value in checks.items():
            text += ' inx h\n'*(offset-pos)
            text += f' mov a,m\n cpi {value}\n jnz bad\n'
            pos = offset
    return text+""" lxi d,ok
 mvi c,9
 call 5
bad: jmp 0
ok: db 'MAP OK$'
 end
"""


def disk(values, sectors=2, header=0xff):
    # The BIOS data segment differs from DS, so an incorrect segment
    # override or a failure to restore DS is visible to the caller.
    packed = sum(n << (12*i) for i,n in enumerate(values))
    fat = bytes([header,255,255])+packed.to_bytes((12*len(values)+7)//8,'little')
    data = ''.join(' db '+','.join(map(str,fat[i:i+24]))+'\n' for i in range(0,len(fat),24))
    def supply(asm):
        old = 'mov ah, 1bh\n\tint 21h'
        assert asm.count(old) == 1
        response = f"""mov ax,ds
 inc ax
 mov ds,ax
 mov bx,fixture-16
 mov al,{sectors}
 mov cx,512
 mov dx,{len(values)}"""
        return asm.replace(old,response)+'\nfixture:\n'+data
    return supply


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    command, build, execute = runner(work,'msdos')
    opts = ['--dos-fat12']
    src = consumer(10,3,{0:165,1:64})
    (work/'test.80').write_text(src)
    for args in ([],[*opts,'--target=cpm86'],[*opts,'--emit=asm80']):
        (work/'keep.asm').write_text('preserve')
        command([str(exe),*args,'test.80','keep.asm'],codes=(1,))
        assert (work/'keep.asm').read_text() == 'preserve'
    for flavor in ('nasm','asm86','masm3','drasm86'):
        build('fat',src,flavor,options=opts)
        # Later DOS releases return only a media descriptor. Never read
        # adjacent memory as a FAT, even if it happens to contain FFh.
        env['EMU2_DOSVER'] = '3.3'
        try:
            assert execute('fat').strip()==b'DOS FAT12 unavailable'
        finally:
            env['EMU2_DOSVER'] = '1.0'
        print(flavor,'DOS 2+ FAT rejection passed',flush=True)

    for values,shift,mask in (
            ([0xfff,0,3,0,0,0xff7,0,0x100,0,1],3,{0:165,1:64}),
            ([0]*8,4,{0:0}), ([0]*8+[0xfff],5,{0:0,1:128}),
            ([0xfff]*4084,7,{0:255,509:255,510:240})):
        build('map',consumer(len(values),shift,mask),'nasm',options=opts,
              patch=disk(values,1<<(shift-2)))
        assert execute('map').strip()==b'MAP OK'
    for fixture in (disk([1],1),disk([1],3),disk([1],64),disk([1],2,0),disk([1]*4085)):
        build('bad',src,'nasm',options=opts,patch=fixture)
        assert execute('bad').strip()==b'DOS FAT12 unavailable'
    print('FAT12 controlled geometry and bitmap checks passed (4 accepted, 5 rejected)')
    # Verify integration with the existing FCB and search helpers. This
    # assembles the historical input, without assuming its CP/M memory top.
    build('diskfat',(root/'examples/disk7.mac').read_text(),'nasm','mac',sequential=True,options=opts)
