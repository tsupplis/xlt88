#!/usr/bin/env python3
"""Shared assembly, packaging and execution for emitter regression tests."""
import os
import fcntl
import termios
from contextlib import contextmanager
import pty
import re
import signal
from pathlib import Path
import subprocess
root = Path(__file__).resolve().parent.parent
exe = Path(os.environ.get('XLT88', root/'xlt88'))
assembler = os.environ.get('ASM86', 'cpm86_asm86')
gencmd = os.environ.get('GENCMD', 'cpm86_gencmd')
emu = os.environ.get('EMU2', 'emu2')
env = dict(os.environ, EMU2_CPM_VER='2.2', EMU2_DOSVER='1.0')

def assemble(source):
    """Assemble a parser fixture for exact byte comparison."""
    binary = source.with_suffix('.bin')
    subprocess.run([os.environ.get('NASM', 'nasm'), '-Werror', '-f', 'bin',
                    str(source), '-o', str(binary)], check=True)
    return binary.read_bytes()


def hex_image(path):
    """Load an ASM80 Intel HEX image, filling omitted ORG/DS storage with zero."""
    memory = {}
    for line in path.read_text().split('\x1a')[0].splitlines():
        if not line.startswith(':'):
            continue
        record = bytes.fromhex(line[1:])
        assert len(record) == record[0]+5 and sum(record) % 256 == 0
        assert record[3] in (0, 1)
        if record[3] == 0:
            address = int.from_bytes(record[1:3], 'big')
            for offset, value in enumerate(record[4:4+record[0]]):
                assert address+offset not in memory
                memory[address+offset] = value
    assert memory and min(memory) == 0x100 and max(memory) < 0x10000
    return bytes(memory.get(address, 0) for address in range(0x100, max(memory)+1))


def cmd_span(path):
    """8080-model loaded span, excluding CMD header and base page, not BSS/padding."""
    image = path.read_bytes()
    assert len(image) >= 384 and image[0] == 1 and image[9] == 0
    size = int.from_bytes(image[1:3], 'little') * 16
    assert 256 <= size <= len(image)-128
    return size-256


def source_case(source, output, dialect='m80'):
    """Shared parser invocation with atomic-rejection checks."""
    def run(text, *args, ok=True):
        source.write_text(text)
        output.write_text('preserve')
        result = subprocess.run([str(exe), '--dialect='+dialect, *args,
                                 str(source), str(output)], capture_output=True)
        assert (result.returncode == 0) == ok, result.stderr.decode()
        if not ok:
            assert output.read_text() == 'preserve'
        return result.stderr.decode()
    return run, lambda: assemble(output)


@contextmanager
def command_terminal(required):
    """Make /dev/tty available to legacy tools in the isolated process group."""
    if not required:
        yield {}
        return
    master, slave = pty.openpty()
    try:
        def attach():
            fcntl.ioctl(slave, termios.TIOCSCTTY, 0)
        yield dict(pass_fds=(slave,), preexec_fn=attach)
    finally:
        os.close(slave)
        os.close(master)


def runner(work, target):
    def command(args, execution=False, codes=(0,), input=None, timeout=60):
        # Legacy wrappers spawn emulator/tee children. Bound the whole command
        # group so an assembler timeout does not leave those children running.
        legacy = args[0] not in (str(exe), os.environ.get('NASM', 'nasm'))
        with command_terminal(legacy) as terminal, subprocess.Popen(
                              args, cwd=work, **terminal,
                              env=env if execution else dict(env, EMU2_DOSVER="3.3"),
                              stdin=subprocess.PIPE if input is not None else None,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              start_new_session=True) as process:
            try:
                stdout, stderr = process.communicate(input=input, timeout=timeout)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                stdout, stderr = process.communicate()
                raise subprocess.TimeoutExpired(args, timeout, output=stdout, stderr=stderr)
            result = subprocess.CompletedProcess(args, process.returncode, stdout, stderr)
        assert result.returncode in codes, (args, result.stdout, result.stderr)
        return result.stdout
    def build(name, text, flavor, dialect="asm80", patch=None, com_map=None, sequential=False, compact=False, options=()):
        # Never let a failed tool leave a previous executable looking successful.
        for extension in ('.obj','.exe','.com','.cmd','.h86'):
            (work/(name+extension)).unlink(missing_ok=True)
        source = work/(name+'.80')
        source.write_bytes(text) if isinstance(text, bytes) else source.write_text(text)
        suffix = '.a86' if flavor in ('asm86','drasm86') else '.asm'
        options = list(options)
        if com_map is not None:
            options.append('--com-map='+str(com_map))
        if sequential:
            options.append('--dos-sequential')
        if compact:
            options.append('--model=compact')
        command([str(exe),'--dialect='+dialect,'--target='+target,'--emit='+flavor,*options,str(source),name+suffix])
        # Explicit test-only target ports stay separate from source translation.
        if patch is not None:
            assembly = work / (name + suffix)
            adjusted = patch(assembly.read_text().rstrip('\x1a')).replace('\r\n', '\n')
            data = adjusted.encode()
            if flavor != 'nasm':
                data = data.replace(b'\n', b'\r\n') + b'\x1a'
            assembly.write_bytes(data)
        if flavor == 'asm86':
            log = command([assembler,name])
            # Ignored syntax is still a regression, even if the wrapper accepts it.
            assert b'ERROR NO:' not in log and b'NUMBER OF ERRORS:   0' in log, log
            if compact:
                command([gencmd,name])
                image = (work/(name+'.cmd')).read_bytes()
                assert image[0:19:9] == bytes([1, 2, 0])
                sizes = [16*int.from_bytes(image[i:i+2], 'little') for i in (1, 10)]
                assert sizes[0] and sizes[1] > 256 and len(image) >= 128 + sum(sizes)
            else:
                command([gencmd,name,'8080'])
            if target == 'msdos':
                # Combined CMD: one code group, 128-byte header, 100h prefix.
                image = (work/(name+'.cmd')).read_bytes()
                assert image[0] == 1 and image[9] == 0 and image[3:5] == b'\0\0'
                size = int.from_bytes(image[1:3], 'little') * 16
                assert 256 < size <= len(image)-128
                assert image[128:384] == bytes(256)
                (work/(name+'.com')).write_bytes(image[384:128+size])
        elif flavor in ('masm3','drasm86'):
            if flavor == 'masm3':
                log = command([os.environ.get('MASM3','pcdev_masm3'),name+'.asm,'+name+'.obj;'])
                assert re.search(rb'Errors\s+Errors\s+0\s+0',log) and b'E r r o r' not in log, log
            else:
                log = command([os.environ.get('RASM86','pcdev_rasm86'),name])
                assert re.search(rb'Number of errors:\s+0\.',log) and b'ERROR NO:' not in log, log
            log = command([os.environ.get('LINK2','pcdev_link2'),name+'.obj,'+name+'.exe;'], codes=(0,1))
            assert b'error' not in log.lower(), log
            warnings = [line.strip() for line in log.splitlines() if b'warning' in line.lower()]
            assert warnings == [b'Warning: no STACK segment'], log
            command([os.environ.get('EXE2BIN','pcdev_exe2bin'),name+'.exe',name+'.com'])
            assert (work/(name+'.com')).stat().st_size > 0
            if target == 'cpm86':
                command([os.environ.get('BIN2CMD','bin2cmd'),name+'.com',name+'.cmd'])
        else:
            command([os.environ.get('NASM','nasm'),'-Werror','-f','bin',name+'.asm','-o',name+'.com'])
            if target == 'cpm86':
                command([os.environ.get('BIN2CMD','bin2cmd'),name+'.com',name+'.cmd'])
    def execute(name, *args, input=None, console=False, timeout=60):
        if console:
            script = work/'keys.txt'
            script.write_bytes(input or b'')
            # Native status needs a terminal; emu2 supplies the keystrokes.
            master, slave = pty.openpty()
            try:
                result = subprocess.run([emu,'-c','8088','-s',str(script),'-i','100','-d','1',name+('.cmd' if target == 'cpm86' else '.com'),*args], cwd=work, env=env, stdin=slave, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
                assert result.returncode == 0, (result.stdout,result.stderr)
                return result.stdout
            finally:
                os.close(slave)
                os.close(master)
        return command([emu,name+('.cmd' if target == 'cpm86' else '.com'),*args], execution=True, input=input, timeout=timeout)
    return command, build, execute
