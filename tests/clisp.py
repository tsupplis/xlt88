"""CAMPUS LIsP. Compare both native ports with a Z80 console transcript."""
from hashlib import sha256
from pathlib import Path
import tempfile
from toolrun import exe, root, runner
import subprocess

# Captured under tnylpo with the same COM image. Preserve the cursor,
# input echo, blank lines, result, prompts and explicit quit.
cases = [(b'(+ 2 3)', b'5'), (b'(* 6 7)', b'42'), (b'(- 7 11)', b'-4'),
         (b'(setq x 9)', b'9'), (b'(+ x 4)', b'13'), (b"(car '(2 4 6))", b'2'),
         (b'(defun sq (n) (* n n))', b'sq'), (b'(sq 11)', b'121'), (b'(quit)', b'BYE')]
keys = b''.join(line+b'\r' for line, _ in cases)
expected = b'\x1aCAMPUS LIsP\nLemon version,\nz88dk variant\n\n'
for line, answer in cases:
    expected += b'] '+b''.join(b'_\x08 \x08'+bytes([c]) for c in line+b'\n')
    expected += b'\n'+answer+b'\n'

image = root/'examples'/'clisp.com'
assert sha256(image.read_bytes()).hexdigest() == 'e8c75667b37ba713baef87914825dd71893d84d2254c5bfd42c8e6e1e0202368'
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    output = work/'plain.asm'
    output.write_text('preserve')
    plain = subprocess.run([exe,'--dialect=z80com','--sccz80-console',
                            '--com-map='+str(image.with_suffix('.map')),image,output],
                           capture_output=True,timeout=25)
    assert plain.returncode == 1 and b'65280' in plain.stderr and b'--opt-size' in plain.stderr, plain.stderr
    assert output.read_text() == 'preserve'
    for target in ('msdos','cpm86'):
        _, build, execute = runner(work,target)
        build('campus',image.read_bytes(),'nasm','z80com',com_map=image.with_suffix('.map'),
              options=['--sccz80-console','--opt-size'])
        assert (work/'campus.com').stat().st_size <= 65280
        actual = execute('campus',console=True,input=keys,timeout=25).replace(b'\r\n',b'\n')
        assert actual == expected + (b'\n' if target == 'cpm86' else b''), (target,actual)
        print(target,'NASM CLISP 9/9 console commands matched',flush=True)
