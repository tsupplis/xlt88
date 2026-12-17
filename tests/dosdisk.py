"""DOS DISK7 application port. Inspect transcripts and drive contents."""
from pathlib import Path
import tempfile
from diskdos import port_source
from toolrun import runner, root, env

source = port_source((root/'examples/disk7.mac').read_text())
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    a, b = work/'src', work/'dst'
    a.mkdir()
    b.mkdir()
    env.update(EMU2_DRIVE_A=str(a), EMU2_DRIVE_B=str(b), EMU2_DRIVE_C=str(work))
    _, build, execute = runner(work,'msdos')

    def snapshot(drive):
        return {p.name.lower():p.read_bytes() for p in drive.iterdir()}

    for flavor in ('nasm','asm86','masm3','drasm86'):
        env['EMU2_DEFAULT_DRIVE'] = 'C:'
        build('diskdos',source,flavor,'mac',sequential=True)
        env['EMU2_DEFAULT_DRIVE'] = 'A:'
        files = {'alpha.dat':b'ALPHA\tCONTENT\r\n\x1a','beta.dat':b'BETA\r\n\x1a'}
        for name,data in files.items():
            (a/name).write_bytes(data)
        for keys,token in [(b'X',b'ALPHA'),(b' X',b'BETA'),(b'LX',b'L\x081k'),(b'VX',b'ALPHA   CONTENT')]:
            out = execute('diskdos','*.dat',input=keys,console=True,timeout=12)
            assert b'Free space unavailable on DOS drive A' in out and token in out, (flavor,keys,out)
            assert snapshot(a) == files and not snapshot(b)
        env['EMU2_DOSVER'] = '3.3'
        try:
            out = execute('diskdos','*.dat',input=b'X',console=True,timeout=12)
            assert b'511 MiB free on DOS drive A' in out and b'ALPHA' in out, out
            assert snapshot(a) == files and not snapshot(b)
        finally:
            env['EMU2_DOSVER'] = '1.0'
        out = execute('diskdos','alpha.dat',input=b'CB1:\nX',timeout=12)
        assert b'Drive/User Entry Error' in out and not snapshot(b) and snapshot(a) == files
        for data in (files['alpha.dat'],bytes(range(256))*65):
            files['alpha.dat'] = data
            (a/'alpha.dat').write_bytes(data)
            out = execute('diskdos','alpha.dat',input=b'CB:\nX',timeout=12)
            assert b'File copy certified' in out and snapshot(a) == files, out
            assert snapshot(b) == {'alpha.dat':data.ljust((len(data)+127)//128*128,b'\0')}, snapshot(b).keys()
            (b/'alpha.dat').unlink()
        print(flavor,'DOS DISK7 8/8 checks passed',flush=True)
