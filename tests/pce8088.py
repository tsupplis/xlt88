"""Run cpufinal's assembled CPU fixtures in the PCE IBM PC monitor."""
import os
from pathlib import Path
import subprocess
import tempfile

from toolrun import cmd_span


def image(work, name, target):
    if target == 'msdos':
        return (work / (name + '.com')).read_bytes()
    path = work / (name + '.cmd')
    # The combined 8080-model group includes a 100h base page.
    size = cmd_span(path)
    return path.read_bytes()[384:384 + size]


def prepare(work):
    source = Path(__file__).with_suffix('.asm')
    subprocess.run([os.environ.get('NASM', 'nasm'), '-Werror', '-f', 'bin',
                    source.resolve(), '-o', 'pce.bin'], cwd=work, check=True, timeout=10)
    (work / 'pc.cfg').write_text('ram { address = 0 size = 1048576 }\n')


def run(work, emulator, images):
    """Amortize startup, but verify the load and native exit of every image."""
    with tempfile.TemporaryDirectory(dir=work) as directory:
        batch = Path(directory)
        commands = []
        for i, code in enumerate(images):
            assert 0 < len(code) < 0xff00
            (batch / f'{i}.bin').write_bytes(code)
            commands += [
                'load pce.bin bin 0000:0000',
                f'load {batch.name}/{i}.bin bin 1000:0100',
                f'save {batch.name}/{i}.chk bin 1000:0100 {len(code):x}',
                'r cs 0', 'r ip 410', 'pq c', 'gb 0000:0400',
                f'save {batch.name}/{i}.out bin 0000:0500 b',
            ]
        result = subprocess.run([emulator, '-c', 'pc.cfg', '-p', '8088', '-s', '0',
                                 '-t', 'null'], cwd=work, capture_output=True,
                                input=('\n'.join(commands) + '\nq\n').encode(),
                                check=True, timeout=15)
        log = result.stdout + result.stderr
        assert b'model=8088' in log, log[:800]
        outputs = []
        for i, code in enumerate(images):
            assert (batch / f'{i}.chk').read_bytes() == code, ('PCE load', i)
            data = (batch / f'{i}.out').read_bytes()
            assert len(data) == 11 and data[0] == 1, ('PCE exit', i, data)
            length = int.from_bytes(data[1:3], 'little')
            assert length <= 8, ('PCE output', i, data)
            outputs.append(data[3:3 + length])
        return outputs
