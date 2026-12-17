"""Compare native console transcripts with locally compiled Z80 originals."""
from pathlib import Path
import tempfile
from sccport import images, port
import hashlib
from toolrun import exe, root, runner

# Captured under tnylpo in line mode. Keep the calculator's cursor erasure,
# spaces, echoed input, division error and final exit command observable.
def echo(line):
    return b'_\x08 \x08' + b'_\x08 \x08'.join(bytes([c]) for c in line+b'\n')


def numbers(seq):
    return b''.join(b'%d ' % n for n in seq) + b'\n'


sort = b'Before:\n'+numbers(range(100,0,-1))+b'After:\n'+numbers(range(1,101))
roman = {'0':'', '4':'IV', '944':'CMXLIV', '1984':'MCMLXXXIV', '3999':'MMMCMXCIX'}
steps = [(b'2 3 +', b'5'), (b'4 *', b'20'), (b'6 -', b'14'), (b'2 /', b'7'),
         (b'0 /', b'7')]
keys = b''.join(line+b'\r' for line, _ in steps) + b'.\r'
calc = b'RPN Calculator\nNabbed from GBDK archive\n'
for line, value in steps:
    calc += echo(line)
    if line == b'0 /':
        calc += b'Divide by 0\n'
    calc += b'==> '+value+b'\n'
calc += echo(b'.')


def verify(work, name):
    # Independent reviewed maps preserve unused library entry points as
    # code. Check draft predictions byte by byte before applying the port.
    image = root/'examples'/(name+'.com')
    assert hashlib.sha256(image.read_bytes()).hexdigest() == images[name]
    command, _, _ = runner(work, 'msdos')
    command([str(exe), '--dialect=z80com', '--emit=z80', image, name+'.z80'], codes=(2,))

    def layout(path):
        regions, pointers = {}, set()
        for row in path.read_text().splitlines():
            if not row or row.startswith('#'):
                continue
            kind, start, *end = row.split()
            if kind == 'ptr':
                pointers.add(int(start,16))
            else:
                for at in range(int(start,16), int(end[0],16)):
                    assert at not in regions
                    regions[at] = kind
        return regions, pointers

    draft, inferred = layout(work/(name+'.map'))
    reviewed, pointers = layout(image.with_suffix('.map'))
    assert draft.keys() == reviewed.keys() == set(range(256,256+image.stat().st_size))
    assert inferred == pointers, (name, inferred ^ pointers)
    assert sum(v == 'unknown' for v in draft.values()) == {'sorter':8,'roman':3,'rpn':6}[name]
    for at, kind in draft.items():
        if kind != 'unknown':
            assert kind == ('code' if 0x206 <= at < 0x224 else reviewed[at]), (name, hex(at), kind)
    # No per-program startup annotations or source patching.
    runtime = {'ptr 0184','ptr 01a8','ptr 01eb'}
    review = work/(name+'.rev')
    review.write_text('\n'.join(line for line in image.with_suffix('.map').read_text().splitlines()
                                if line not in runtime)+'\n')
    opts = [str(exe), '--dialect=z80com', '--sccz80-console', '--com-map='+str(review)]
    command(opts+['--emit=z80', image, 'ready.z80'])
    assert (work/'ready.z80').read_text() == port(name)
    if name == 'roman':
        original = image.read_bytes()
        # A changed load sequence must stay unknown. Neither its address
        # nor the surrounding linked runtime alone establishes an entry.
        bad = bytearray(original)
        assert bad[0x268:0x26c] == bytes.fromhex('7e23666f')
        bad[0x269] = 0x2b
        (work/'broken.com').write_bytes(bad)
        command([str(exe),'--dialect=z80com','--emit=z80','broken.com','broken.z80'],codes=(2,))
        changed, _ = layout(work/'broken.map')
        assert all(changed[a] == 'unknown' for a in range(0x368,0x36c))
        # A detached JP into an operand and a broken frame return
        # must not turn either gap into executable code.
        for start, data in ((0x35a,bytes.fromhex('6069c33701')),
                            (0x150d,bytes.fromhex('218b0039f900'))):
            broken = bytearray(original)
            broken[start-256:start-256+len(data)] = data
            (work/'negative.com').write_bytes(broken)
            draftname = 'bad'+str(start)
            command([str(exe),'--dialect=z80com','--emit=z80','negative.com',draftname+'.z80'],codes=(2,))
            changed, _ = layout(work/(draftname+'.map'))
            assert all(changed[a] == 'unknown' for a in range(start,start+len(data)))
        # Move the whole CRT down one byte without moving library routines.
        # Only absolute references into the moved region change.
        moved = bytearray(original)
        moved[0x33:0x123] = original[0x34:0x124]
        moved[0x123] = 0
        for operand in (0x104,0x13b,0x156,0x185,0x1a9,0x1ec):
            moved[operand-256-(operand>0x104)] -= 1
        rows = []
        for line in review.read_text().splitlines():
            if line.startswith('#'):
                continue
            kind, *fields = line.split()
            rows.append(' '.join([kind]+[f'{int(a,16)-1:04x}' if 0x134<=int(a,16)<0x224
                                          else a for a in fields]))
        (work/'moved.map').write_text('\n'.join(rows)+'\n')
        (work/'moved.com').write_bytes(moved)
        command(opts[:-1]+['--com-map=moved.map','moved.com','moved.asm'])
        command(['nasm','-f','bin','moved.asm','-o','move.com'])
        assert runner(work,'msdos')[2]('move','944',timeout=5).strip() == b'944 = CMXLIV'
        for offset in (0x36,0x61,0x84,0xeb,0x106,original.index(bytes.fromhex('dde5cd0500dde1c9'))):
            changed = bytearray(original)
            changed[offset] ^= 1
            (work/'other.com').write_bytes(changed)
            (work/'keep.asm').write_text('preserve')
            command(opts+['other.com','keep.asm'], codes=(1,))
            assert (work/'keep.asm').read_text() == 'preserve'
        command(opts[:-1]+[image,'none.asm'], codes=(1,))
        command(opts+['--dialect=com',image,'none.asm'], codes=(1,))
        assert not (work/'none.asm').exists()
    return image.read_bytes(), review


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    source = {name:verify(work,name) for name in images}
    for target in ('msdos','cpm86'):
        _, build, execute = runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            def check(name, expected, *args, script=None):
                out = execute(name,*args,console=script is not None,input=script,timeout=12)
                # The CP/M-86 runner prints an additional newline at warm boot.
                actual = out.replace(b'\r\n',b'\n')
                assert actual == expected + (b'\n' if target == 'cpm86' else b''), (target,flavor,name,actual)

            for name in images:
                image, review = source[name]
                build(name,image,flavor,'z80com',com_map=review,options=['--sccz80-console'])
            check('sorter',sort)
            for value, numeral in roman.items():
                check('roman',f'\n{value} = {numeral}\n'.encode(),value)
            check('rpn',calc,script=keys)
            print(target,flavor,'SORTER, ROMAN and RPN passed',flush=True)
