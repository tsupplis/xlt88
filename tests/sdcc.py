"""SDCC Z80 record filter. Original transcripts checked under tnylpo."""
import hashlib
from pathlib import Path
import tempfile
from toolrun import runner, root, exe

image = (root/'examples/upper.com').read_bytes()
assert hashlib.sha256(image).hexdigest() == 'e9671f29e418d5cdf0ed9dbe637c9d1d8461560cb4785c6882cfcef7d8e1ea8a'
layout = root/'examples/upper.map'
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    source, result = work/'input.dat', work/'upper.dat'
    command, _, _ = runner(work,'msdos')
    command([str(exe),'--dialect=z80com','--emit=z80',root/'examples/upper.com','draft.z80'], codes=(2,))
    def rows(path):
        return [r for r in path.read_text().splitlines() if r and not r.startswith('#')]
    assert rows(work/'draft.map') == rows(layout)
    for target in ('msdos','cpm86'):
        command, build, execute = runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            build('upper',image,flavor,'z80com',com_map=work/'draft.map',sequential=target=='msdos')
            for count in (None,0,1,2,129):
                source.unlink(missing_ok=True)
                result.unlink(missing_ok=True)
                if count is not None:
                    data = (bytes(range(256))*((count+1)//2))[:128*count]
                    source.write_bytes(data)
                out = execute('upper',timeout=10)
                assert out.rstrip(b'\r\n') == (b'F' if count is None else b'O'), (count,out)
                if count is None:
                    assert not result.exists()
                else:
                    assert source.read_bytes() == data and result.read_bytes() == data.upper(), count
            print(target,flavor,'UPPER 5/5 file scenarios passed',flush=True)

    # A shorter initialized range or an interior label cannot supply the FCB.
    for size,options in ((32,['--dos-sequential']),(36,[])):
        (work/'short.z80').write_text(' org 100h\n ld de,rec\n ld c,15\n call 5\n jp 0\nrec: db '+
            ','.join('0' for _ in range(size))+'\nnext: db 0,0,0,0\n end\n')
        command([str(exe),'--dialect=z80','--target=msdos',*options,'short.z80','bad.asm'],codes=(1,))
        assert not (work/'bad.asm').exists()

    # CRC-16/CCITT-FALSE, additive checksum, records and LF count.
    from binascii import crc_hqx
    crc = (root/'examples/crc16.com').read_bytes()
    assert hashlib.sha256(crc).hexdigest() == '5c5db93568cd6c1d1e425b07e7e8ef5a54a05591a07624b2122700abaac4c3ec'
    command([str(exe),'--dialect=z80com','--emit=z80',root/'examples/crc16.com','crc.z80'], codes=(2,))
    assert rows(work/'crc.map') == rows(root/'examples/crc16.map')
    for target in ('msdos','cpm86'):
        command, build, execute = runner(work,target)
        for flavor in ('nasm','asm86','masm3','drasm86'):
            build('crc16',crc,flavor,'z80com',com_map=work/'crc.map')
            for n in (None,0,1,2,129):
                source.unlink(missing_ok=True)
                expected = b'F'
                if n is not None:
                    data = bytes((i*37+i//128)%256 for i in range(128*n))
                    source.write_bytes(data)
                    expected = b'%04X %04X %04X %04X' % (crc_hqx(data,65535),sum(data)%65536,n,data.count(b'\n'))
                out = execute('crc16',source.name,timeout=12).strip()
                assert out == expected, (target,flavor,n,out,expected)
                if n is not None:
                    assert source.read_bytes() == data
            print(target,flavor,'CRC16 5/5 file scenarios passed',flush=True)
