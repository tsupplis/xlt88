"""LINK-80 bit records, explicit module order and reviewed native execution."""
from hashlib import sha256
from pathlib import Path
import tempfile
from toolrun import exe, root, runner

def word(value):
    return f'{value&255:08b}{value>>8:08b}'


def special(op, name='', value=0, kind=0):
    bits = f'100{op:04b}'
    if 5 <= op <= 14:
        bits += f'{kind:02b}' + word(value)
    if op <= 7:
        bits += f'{len(name):03b}' + ''.join(f'{ord(c):08b}' for c in name)
    return bits


def literal(*values):
    return ''.join(f'0{v:08b}' for v in values)


def pack(bits):
    bits += '0' * (-len(bits)%8)
    return int(bits,2).to_bytes(len(bits)//8,'big')


def module(name, size, body, data=0, start=0):
    return pack(special(2,name)+special(10,value=data)+special(13,value=size,kind=1)+
                special(11,kind=1)+body+special(14,kind=start))


def field(n):
    return bytes((n>>14,(n>>7)&127,n&127))


def indexed(image, entries):
    image += b'\x1a' * (-len(image)%128)
    table = b''.join(field(offset)+name+b'\xfe' for offset,name in entries)
    table += field(len(image))+b'\xfe'
    table += b'\x1a' * (-len(table)%128)
    return field(128+len(table))+bytes(125)+table+image


eof = pack(special(15))
# Two calls to the external function. The second operand points back to
# the first, which holds the absolute chain terminator.
calls = literal(0xcd,0,0,0xcd)+'101'+word(1)+literal(0xc3,0,0)
main = module('MAIN',9,calls+special(6,'PRINT',4,1),start=1)
body = special(0,'PRINT')+special(7,'PRINT',0,1)+literal(0x11)+'110'+word(0)
body += literal(0x0e,9,0xcd,5,0,0xc9)+special(11,kind=2)+literal(79,75,36)
library = module('IO',9,body,3)
expected = bytes.fromhex('cd0901cd0901c300001112010e09cd0500c9')+b'OK$'

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    command, _, _ = runner(work,'msdos')
    output = work/'link.com'
    def link(*files, ok=True, search=()):
        output.write_bytes(b'preserve')
        paths = []
        for i, data in enumerate(files):
            path = work/f'm{i}.rel'
            path.write_bytes(data)
            paths.append('--library='+str(path) if i in search else path)
        command([str(exe),'--link',output,*paths], codes=(0 if ok else 1,))
        if not ok:
            assert output.read_bytes() == b'preserve'
        return output.read_bytes()

    assert link(main+eof,library+eof)==expected
    irl = indexed(library+eof,[(0,b'PRINT')])
    assert link(main+eof,irl,search=(1,)) == expected
    link(main+eof,irl,ok=False)
    for broken in (irl[:128],irl[:-1],irl+b'\x1a',bytes([0,2,1])+irl[3:],
                   irl[:128]+b'\x80'+irl[129:],irl.replace(b'PRINT',b'WRONG',1),
                   irl[:135]+b'\x00'+irl[136:],indexed(library+eof,[]),
                   indexed(library+eof,[(1,b'PRINT')]),
                   indexed(library+eof,[(0,b'PRINT')]*2)):
        link(main+eof,broken,search=(1,),ok=False)
    assert link(main+library+eof+bytes(80))==expected
    for files in ((main+eof,), (main+eof,library+library+eof), (main+library,),
                  (main+library[:-2],), (library+main+eof,), (main+library+eof+b'X',),
                  (module('BIG',65535,'')+eof,), (module('OVER',1,literal(0,0))+eof,),
                  (module('CYCLE',2,'101'+word(0)+special(12,kind=1))+eof,),
                  (module('HOLE',4,special(12,kind=1))+eof,),
                  (module('DUP',3,literal(0)+special(9,value=1)*2+literal(0,0)+special(12,value=1,kind=1))+eof,),
                  (module('CROSS',1,literal(0)+special(11,kind=2)+literal(0,0)+special(12,value=1,kind=1),2)+eof,),
                  (module('BAD',2,'110'+word(1))+eof,),
                  (module('COMM',1,special(1,'BLOCK'))+eof,)):
        link(*files,ok=False)
    assert link(module('FIX',3,literal(0,0)+special(12,kind=1)+literal(201))+eof)==b'\x02\x01\xc9'
    add = literal(0x21)+special(9,value=2)+literal(0,0)+special(6,'PRINT',1,1)
    assert link(module('ADD',3,add)+library+eof)[:3] == b'\x21\x05\x01'
    path = work/'m0.rel'
    saved = path.read_bytes()
    command([str(exe),'--link',path,path],codes=(1,))
    assert path.read_bytes()==saved
    # Unmodified RMAC 1.1 objects. LINK 1.31 pads its final CP/M record
    # with Ctrl-Z. Compare against the digest of that independent build.
    examples = root/'examples'
    image = link((examples/'main.rel').read_bytes(),(examples/'show.rel').read_bytes())
    assert image == expected
    assert sha256(image.ljust(128,b'\x1a')).hexdigest() == '304dbb86b3e57ba5c0748e37cd0ad12ae62844d728c812b9dbfe3245aa4872b0'
    command([str(exe),'--dialect=com','--emit=asm80',output,'link.asm'],codes=(2,))
    layout = work/'link.map'
    assert [r for r in layout.read_text().splitlines() if r and not r.startswith('#')] == [
        'code 0100 0112','data 0112 0115','ptr 0109']
    for target in ('msdos','cpm86'):
        _, build, execute = runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            build('linked',image,flavor,'com',com_map=layout,options=['--asm-map='+str(examples/'pair.sym')])
            if flavor == 'nasm':
                assert (work/'linked.asm').read_text().count('call $PUTMSG') == 2
            assert execute('linked',timeout=5).strip()==b'OKOK'
    print('LINK-80 external chains, program and data relocation and 8 native builds passed')

    # LINK 1.31 searches an unindexed LIB file once, in file order.
    # A selected member can pull in a later member, never an earlier one.
    relay = module('RELAY',3,special(0,'RELAY')+special(7,'RELAY',0,1)+
                   literal(0xc3,0,0)+special(6,'PRINT',1,1))
    caller = module('CALLER',3,literal(0xc3,0,0)+special(6,'RELAY',1,1))
    assert link(caller+eof,relay+library+eof,search=(1,))[:6] == bytes.fromhex('c30301c30601')
    link(caller+eof,library+relay+eof,search=(1,),ok=False)
    assert link(main+library+eof,library+eof,search=(1,)) == expected
    assert link(main+eof,library+library+eof,search=(1,)) == expected
    table = [(len(relay),b'PRINT'), (0,b'RELAY')]
    assert link(caller+eof,indexed(relay+library+eof,table),search=(1,)) == link(caller+relay+library+eof)
    libpath = work/'m1.rel'
    saved = libpath.read_bytes()
    command([str(exe),'--link',libpath,work/'m0.rel','--library='+str(libpath)],codes=(1,))
    assert libpath.read_bytes() == saved

    def block(n):
        return special(5,'AREA',n)+special(1,'AREA')
    shared = module('FIRST',3,block(4)+literal(0x21)+'111'+word(1))
    tail = module('SECOND',3,block(2)+literal(0x11)+'111'+word(0))
    assert link(shared+tail+eof) == bytes.fromhex('210701110601')+bytes(4)
    for body in (block(5), block(2)+'111'+word(3), block(1)+special(11,kind=3)+literal(0),
                 special(1,'AREA'), '111'+word(0), block(2)+special(12,kind=3)):
        link(shared+module('BAD',2,body)+eof,ok=False)
    multi = special(5,'ZED',8)+special(5,'AC',4)+literal(0x21)+special(1,'ZED')+'111'+word(0)
    multi += literal(0x11)+special(1,'AC')+'111'+word(0)+literal(0xc3,0,0)
    assert link(module('MULTI',9,multi)+eof) == bytes.fromhex('210901111101c30000')+bytes(12)

    # Real RMAC 1.1 + LIB 1.1. UNUSED refers to ABSENT, so explicit
    # inclusion must fail. FILL and WRITE share and validate a full page.
    drive = (examples/'drive.rel').read_bytes()
    blocks = (examples/'blocks.rel').read_bytes()
    link(drive,blocks,ok=False)
    image = link(drive,blocks,search=(1,))
    # Offsets are measured from the first module of the LIB payload.
    # Write symbol order deliberately different from member order.
    wrapped = indexed(blocks,[(413,b'WRITE'), (0,b'UNUSED'), (50,b'FILL')])
    assert link(drive,wrapped,search=(1,)) == image
    assert len(image) == 560 and image[48:304] == bytes(256)
    assert sha256(image.ljust(640,b'\x1a')).hexdigest() == '944a1dca966a0e1d697c8d92b48ed9bb1347795863d0c8066183267c33f751f8'
    layout.write_text('code 0100 0130\ndata 0130 0330\nptr 0109\nptr 010c\nptr 011a\nptr 0127\n')
    for target in ('msdos','cpm86'):
        _, build, execute = runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            build('blocks',image,flavor,'com',com_map=layout,options=['--asm-map='+str(examples/'blocks.sym')])
            assert execute('blocks',timeout=5).strip() == b'SHARED BLOCK OK'
    print('LINK-80 REL and IRL search, COMMON and 8 native builds passed')
