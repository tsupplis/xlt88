"""Z80 COM discovery, reviewed relocation and native SCALC results."""
from pathlib import Path
import tempfile
from toolrun import exe, runner, root

image = root/'examples/scalc.com'
review = root/'examples/scalc.map'
# Expected command-line results from the locally assembled Z80 original.
cases = {'2+8': b'10 #000A', '2+3*4': b'14 #000E', '(2+3)*4': b'20 #0014',
         '100/4': b'25 #0019', '17%5': b'2 #0002', '3-8': b'-5 #FFFB',
         '#FF+1': b'256 #0100', '-3*7': b'-21 #FFEB', '1/0': b'Division by zero'}

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    command, _, _ = runner(work, 'msdos')
    read = [str(exe), '--dialect=z80com']
    command(read+['--emit=z80', image, 'draft.z80'], codes=(2,))
    generated = work/'draft.map'

    def annotations(path):
        return [s for s in path.read_text().splitlines() if s and not s.startswith('#')]

    assert annotations(generated) == annotations(review), generated.read_text()
    assert 'overlaps decoded code' not in generated.read_text()
    command(read+['--emit=z80', '--com-map='+str(review), image, 'full.z80'])
    full = (work/'full.z80').read_text()
    for ins in ('ld hl,l0401', 'sbc hl,de', 'jr nz,', 'djnz ', 'cpir', 'srl b', 'rr c'):
        assert ins in full, ins
    command(read+[image, 'blocked.asm'], codes=(1,))
    assert not (work/'blocked.asm').exists()
    command(read+['--emit=z80','--com-map=draft.map',image,'replay.z80'])
    assert (work/'replay.z80').read_text() == full

    def discover(data):
        (work/'probe.com').write_bytes(data)
        with tempfile.TemporaryDirectory(dir=work) as tmp:
            dest = Path(tmp)/'probe.z80'
            command(read+['--emit=z80','probe.com',dest], codes=(2,))
            return annotations(dest.with_suffix('.map'))

    # A branch to CALL 5 bypasses LD C,0. Discover the continuation
    # even when the branch itself is reached after decoding the exit.
    for data in ('0e0220020e00cd0500c9', '20060e00cd0500c90e0218f8'):
        assert discover(bytes.fromhex(data)) == [f'code 0100 {256+len(data)//2:04x}']
    assert discover(bytes.fromhex('0e00cd0500c9')) == ['code 0100 0105','unknown 0105 0106']

    # The same entry bytes jump to different bodies on Z80 and DOS.
    stub = bytes.fromhex('eb04ebc31201b409ba0f01cd21cd20')+b'OK$\xc9'
    assert discover(stub) == ['code 0100 0106','data 0106 0112','code 0112 0113']
    for pos in (1,7,9,12,14,17):
        broken = bytearray(stub)
        broken[pos] ^= 1
        assert 'data 0106 0112' not in discover(broken)

    fcb = b'\0TEST    TXT'+bytes(24)
    assert discover(bytes.fromhex('0e0f110801c30500')+fcb) == [
        'code 0100 0108', 'data 0108 012c', 'ptr 0102']
    assert discover(bytes.fromhex('110c01cd0701c90e09c30500')+b'Hi$') == [
        'code 0100 010c', 'data 010c 010f', 'ptr 0100']
    for data in (bytes.fromhex('1109010e0fcd0500c9')+fcb[:-1],
                 bytes.fromhex('1109010e0fcd0500c9')+fcb[:-1]+b'X',
                 bytes.fromhex('1109010e09cd0500c9')+b'Hi',
                 bytes.fromhex('2003110b010e09cd0500c9')+b'Hi$',
                 bytes.fromhex('1109010e02cd0500c9')+b'Hi$',
                 bytes.fromhex('1100010e09cd0500c9')+b'Hi$'):
        assert not any(row.startswith('ptr ') for row in discover(data)), data

    for prefix in ('', 'dd', 'fd'):
        start = 0x104 + len(prefix)
        load = prefix+'21'+f'{start-256:02x}01'+prefix+'e9'
        assert discover(bytes.fromhex(load+'c9')) == [f'code 0100 {start+1:04x}', 'ptr 0100']
        slot = load.replace('21','2a',1)
        assert discover(bytes.fromhex(slot+f'{start-254:02x}01c9')) == [
            f'code 0100 {start:04x}', f'word {start:04x} {start+2:04x}', f'code {start+2:04x} {start+3:04x}']
    for bad in ('210101e9c9', 'dd210601fde9c9', '21050123e9c9', '2a0401e906',
                '2207012a0701e90901c9'):
        assert not any(s.startswith(('ptr ', 'word ')) for s in discover(bytes.fromhex(bad))), bad

    # Read a byte from the same pointer used by JP (HL). The generated
    # map must preserve both the relocated word and the byte's offset.
    for offset in (0, 1):
        data = bytes.fromhex('3a07012a0701e90901c9')
        data = data[:1]+bytes([7+offset])+data[2:]
        (work/'byte.com').write_bytes(data)
        name = 'byte'+str(offset)
        command(read+['--emit=z80','byte.com',name+'.z80'], codes=(2,))
        assert annotations(work/(name+'.map')) == [
            'code 0100 0107','word 0107 0109','code 0109 010a']
        command(read+['--com-map='+name+'.map','byte.com',name+'.asm'])
        command(['nasm','-Werror','-f','bin',name+'.asm','-o',name+'.bin'])
        binary = (work/(name+'.bin')).read_bytes()
        # RET is the last byte. Read the actual address encoded in MOV AL,[addr].
        assert binary[0] == 0xa0 and binary[-1] == 0xc3
        assert int.from_bytes(binary[1:3],'little') == 256+len(binary)-3+offset
        assert int.from_bytes(binary[-3:-1],'little') == 256+len(binary)-1

    # Mask an index, double it, then fetch a little-endian destination.
    dispatch = 'e601876f2600110f01195e2356ebe9'
    assert discover(bytes.fromhex(dispatch+'13011401c9c9')) == [
        'code 0100 010f', 'word 010f 0113', 'code 0113 0115', 'ptr 0106']
    for bad in (dispatch+'13011401c9', dispatch+'10011401c9c9', dispatch+'13011401dd21c9c9',
                dispatch.replace('e601','e602')+'13011401c9c9',
                dispatch.replace('2356','2b56')+'13011401c9c9'):
        assert not any(s.startswith(('ptr ', 'word ')) for s in discover(bytes.fromhex(bad))), bad

    # A switch helper pops its return address and walks inline (address,
    # key) pairs. The zero address ends the table before the default code.
    switches = []
    for helper, key in [('ebe14e23462378b1280c7e23bb7e2320f1ba20ee6069e9', '3412'),
                        ('4d44e17e23b623281c7e23b920187e23b820147e23bb20107e23ba20e601fbff097e2b6e67e923232318d8',
                         '34127856')]:
        target = 0x108 + len(key)//2
        inline = bytes([0xcd,target-255,1,target-256,1])+bytes.fromhex(key+'0000c9c9'+helper)
        assert discover(inline) == ['code 0100 0103', 'word 0103 0105',
                                    f'data 0105 {target-1:04x}', f'code {target-1:04x} {256+len(inline):04x}']
        for offset in (3, target-259, len(inline)-1):
            bad = bytearray(inline)
            bad[offset] = 4
            assert 'word 0103 0105' not in discover(bad)
        # A match jumps through a relocated word. A miss must skip the
        # terminator and execute the default arm immediately following it.
        size = len(key)//2
        setup = bytes.fromhex('113412217856cd')
        yes = 0x100 + len(setup) + 2 + 2 + size + 2 + 10
        data = (setup + (yes+10).to_bytes(2,'little') + yes.to_bytes(2,'little') +
                bytes.fromhex('78563412')[:size] + bytes.fromhex('0000' +
                    '1e4e0e02cd0500c30000' + '1e590e02cd0500c30000' + helper))
        (work/'switch.com').write_bytes(data)
        command(read+['--emit=z80','switch.com',f'sw{size}.z80'], codes=(2,))
        miss = bytearray(data)
        miss[1 if size == 4 else 4] ^= 1
        switches.append((work/f'sw{size}.map',data,bytes(miss)))

    # Keyed format handlers reached via PUSH BC / RET. Keys, pointers
    # and the terminating zero must keep separate boundaries.
    for lookup in ('2140014f7ea7280fb92007234e2346e1c5c923232318ede179c9',
                   '114001eb7ea7280fb9280523232318f4234e2346ebc5c9ebc9'):
        start = bytes.fromhex(lookup).ljust(64,b'\0')
        table = bytes.fromhex('64470173480100c9c9')
        layout = discover(start+table)
        assert 'ptr 0100' in layout and 'word 0141 0143' in layout and 'word 0144 0146' in layout, layout
        assert 'code 0147 0149' in layout
        for bad in (start+table[:6], start+table.replace(b'\x48',b'\x42'),
                    start.replace(b'\xc5\xc9',b'\xd5\xc9')+table):
            assert not any(line.startswith('word ') for line in discover(bad))
    callback = bytes.fromhex('010b01c5dd6e08dd6609e9c9')
    assert discover(callback) == ['code 0100 010c','ptr 0100']
    assert 'ptr 0100' not in discover(callback.replace(b'\x09',b'\x0a'))

    # A bounded LDIR propagates a zero to the rest of the reserved bytes.
    # BC is a count, even when it happens to be an in-image address.
    clear = bytes.fromhex('af21150101070111160177edb0211201e5c9')+b'Hi\0'+bytes(264)
    layout = discover(clear)
    assert layout == ['code 0100 0112','data 0112 021d','ptr 0101','ptr 0107','ptr 010d'], layout
    for bad in (clear[:-1],clear.replace(b'\x11\x16',b'\x11\x17'),clear[:-1]+b'X',
                clear.replace(b'\xed\xb0',b'\xed\xb8')):
        assert 'ptr 0107' not in discover(bad)

    # Move the same HL reader and its string. A matching integer, a
    # replaced pointer or a loop with a different sentinel is insufficient.
    def string_case(setup=b'', test=b'\xb7', payload=b'OK\0', stride=b'\x23'):
        start = 0x107 + len(setup)
        reader = b'\xe5\x7e'+test+b'\x28\x03'+stride+b'\x18\xf9\xe1\xc9'
        return (b'\x21'+(start+len(reader)).to_bytes(2,'little')+setup+b'\xcd'+
                start.to_bytes(2,'little')+b'\xc9'+reader+payload)

    assert discover(string_case()) == ['code 0100 0111','data 0111 0114','ptr 0100']
    assert 'ptr 0100' in discover(string_case(b'\x3e\x01'))
    for data in (string_case(b'\x21\x00\x00'), string_case(test=b'\xaf'),
                 string_case(payload=b'OK'), string_case(stride=b'\x2b')):
        assert 'ptr 0100' not in discover(data)
    # A formatter that replaces the saved pointer cannot prove that
    # the subsequent reader receives the original HL.
    changed = bytes.fromhex('211d01cd0a01cd1301c9e577e1210000e5e1c9e57eb728032318f9e1c94f4b00')
    assert 'ptr 0100' not in discover(changed)

    # The skipped routine must call known code, balance its stack and
    # branch only to instruction boundaries. Never consume a bad prefix.
    def island(body):
        dest = (0x104+len(body)).to_bytes(2,'little')
        return b'\xcd'+dest+b'\xc9'+body+b'\xc9'

    assert discover(island(bytes.fromhex('f5cd0301f1c9'))) == ['code 0100 010b']
    for body in ('f5cd0301c9', 'f5cd0301f1', 'cd030128fcc9', 'cd0301c9dd',
                 'f50000f1c9', 'cd0201c9', 'cd03012801f5f1c9'):
        assert any(line.startswith('unknown 0104 ') for line in discover(island(bytes.fromhex(body)))), body
    # A direct byte load references the middle of the speculative CALL.
    assert 'unknown 0107 010d' in discover(bytes.fromhex('3a0901cd0d01c9f5cd0601f1c9c9'))
    assert discover(bytes.fromhex('ed430501c90000')) == ['code 0100 0105','data 0105 0107']
    assert discover(bytes.fromhex('220401c900')) == ['code 0100 0104','unknown 0104 0105']
    # Unresolved ranges still block native translation.
    (work/'unknown.map').write_text('code 100 101\nunknown 101 6d1\n')
    command(read+['--com-map=unknown.map',image,'unknown.asm'], codes=(1,))
    assert not (work/'unknown.asm').exists()

    def decode(hexdata, layout=None, ok=True):
        data = bytes.fromhex(hexdata)
        (work/'one.com').write_bytes(data)
        (work/'one.map').write_text(layout or f'code 0100 {256+len(data):04x}\n')
        output = work/'one.z80'
        output.write_text('preserve')
        command(read+['--emit=z80','--com-map=one.map','one.com',output], codes=(0 if ok else 1,))
        if not ok:
            assert output.read_text() == 'preserve', hexdata
        return output.read_text()

    for bad in ('18', 'cb', 'ed', 'dd', 'fdcb80', 'dd3600', 'ed4300', 'ddcb0000',
                'cb30', 'ed4d', 'ed47', 'dd00', '18ff', '1801c9', 'fd2a0301'):
        decode(bad, ok=False)
    decode('180000', 'code 100 102\ndata 102 103\n', ok=False)
    decode('dd210000', 'code 100 103\ndata 103 104\n', ok=False)
    decode('ed430001', 'code 100 104\nptr 100\n', ok=False)
    for opcode in ('c3','cd','32','2a','22'):
        decode(opcode+'0501c90301', 'code 100 104\nword 104 106\n', ok=False)
    decode('c900', 'code 100 101\ngap 101 102\n', ok=False)
    assert 'jr l0100' in decode('18fe')
    assert 'djnz l0100' in decode('10fe')
    assert 'ld ix,l0104' in decode('dd21040100','code 100 104\ndata 104 105\nptr 100\n')
    assert 'ld ix,260' in decode('dd21040100')
    assert 'ld (l0104),bc' in decode('ed4304010000','code 100 104\ndata 104 106\n')
    assert 'bit 7,(iy-128)' in decode('fdcb807e')
    assert 'ld (ix+127),255' in decode('dd367fff')
    assert 'jp (ix)' in decode('dde9')
    assert 'ex af,af' in decode('08')
    # Both relocated words must still point at the right code after expansion.
    jump = bytes.fromhex('3e01'+dispatch.replace('0f01','1101')+'15011f01'+
                         '1e4e0e02cd0500c30000'+'1e590e02cd0500c30000')
    (work/'jump.com').write_bytes(jump)
    command(read+['--emit=z80','jump.com','jump.z80'], codes=(2,))
    for target in ('msdos','cpm86'):
        _, build, execute = runner(work, target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            for layout, hit, miss in switches:
                for program, expected in ((hit,b'Y'), (miss,b'N')):
                    build('inline',program,flavor,'z80com',com_map=layout)
                    assert execute('inline',timeout=5).strip() == expected, (target,flavor,layout,expected)
            for index in (0,1):
                build('table',jump[:1]+bytes([index])+jump[2:],flavor,'z80com',com_map=work/'jump.map')
                assert execute('table',timeout=5).strip() == (b'N',b'Y')[index], (target,flavor,index)
            build('calc', image.read_bytes(), flavor, 'z80com', com_map=generated)
            for arg, expected in cases.items():
                actual = execute('calc',arg,timeout=5).strip()
                assert actual == expected, (target, flavor, arg, actual, expected)
            error = execute('calc','1+',timeout=5).strip().splitlines()
            assert [line.strip() for line in error] == [b'Syntax error',b'1+',b'^'], error
            # BDOS 10 reads buffered stdin. An empty line returns to CP/M.
            session = execute('calc', input=b'2+8\r@*3\r\r', timeout=5)
            prompts = session.split(b'scalc> ')
            assert len(prompts) == 4 and b'scalc v0.1b' in prompts[0], session
            assert [part.strip() for part in prompts[1:]] == [b'10 #000A', b'30 #001E', b''], session
            print(target, flavor, 'SCALC 10/10 command-line results and interactive recall passed', flush=True)
