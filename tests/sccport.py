"""Generate a Zilog console port for the three reviewed SCCZ80 images."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import tempfile
from toolrun import exe, root

# A review binds the original image, map and startup conventions together.
images = {
    'sorter': 'e0177861276eaf68daa7f1621b64235a0d0ebfca0a78decfa17b73ac96e2036d',
    'roman': '4f4bc946e38e9b162991dda4d8db304fc38bd91e97d5881b91454aa570e9a638',
    'rpn': 'e0411454694561679bfa21e8857dc7991ad54418b2995f5f8dfcc32c3ef4a001',
}

def port(name):
    image = root/'examples'/(name+'.com')
    if hashlib.sha256(image.read_bytes()).hexdigest() != images[name]:
        raise ValueError(f'{name} has changed. Review the map and runtime first.')
    with tempfile.TemporaryDirectory() as directory:
        listing = Path(directory)/'review.z80'
        subprocess.run([exe, '--dialect=z80com', '--emit=z80', '--sccz80-console',
                        '--com-map='+str(image.with_suffix('.map')), image, listing],
                       check=True, timeout=20)
        source = listing.read_text()
    return source


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('program', choices=images)
    args = parser.parse_args()
    print(port(args.program), end='')
