"""Fresh XLT86 comparison support shared by the application benchmarks."""
import hashlib
import os
import re
import tempfile
from collections import Counter
from pathlib import Path
from toolrun import exe, assembler, gencmd, runner, cmd_span


def legacy_text(text):
    return text.replace('\r\n', '\n').rstrip('\x1a').replace('\n', '\r\n').encode() + b'\x1a'


def compare_psw(work, report):
    """A focused subtraction probe, not a claim of full XLT86 conformance."""
    from arith import fixture, reference
    command, build, execute = runner(work, 'cpm86')
    text = fixture('sub', 'immediate', [(0x10, 1, 2)])
    expected = reference('sub', 0x10, 1, 2)
    (work/'psw.asm').write_bytes(legacy_text(text))
    log = command([os.environ.get('XLT86', 'cpm_xlt86'), 'psw'])
    assert b'Translate-86' in log and b'Number of Errors:' not in log, log
    log = command([assembler, 'psw'])
    assert b'NUMBER OF ERRORS:   0' in log and b'ERROR NO:' not in log, log
    command([gencmd, 'psw', '8080'])
    result = execute('psw').strip().decode('ascii')
    assert result == 'OK' or re.fullmatch(r'0000[0-9A-F]{4}', result), result
    build('psw88', text, 'asm86')
    assert execute('psw88').strip() == b'OK'
    actual = expected if result == 'OK' else (int(result[4:6], 16), int(result[6:8], 16))
    report += [f'Flag probe (A=10h, SUI 1, PUSH PSW): reference model/result '
               f'{expected[0]:02X}/{expected[1]:02X}; fresh XLT86 {actual[0]:02X}/{actual[1]:02X}; '
               'xlt88 matches the reference model. This checks one case, not all flag behaviour.', '']


def prepare_disk(text):
    """Syntax-only preparation, applied identically to both translators."""
    names = {'ESC': 'ESCCHR', 'LAST': 'LASTADR', 'LIST': 'LISTDEV',
             'LOOP': 'DLOOP', 'TYPE': 'TYPECHR', 'CLS': 'CLRSCR',
             '__MAC_SET_1': 'RINGBASE'}
    text = re.sub(r"'(?:[^']|'')*'|;[^\n]*|[A-Za-z@?$_][A-Za-z0-9@?$_]*",
                  lambda m: names.get(m[0].upper(), m[0]), text)
    # MAC labels on conditional directives become location EQU records.
    # XLT86 needs a code label for a CALL, not an untyped numeric equate.
    text = re.sub(r'^CLRSCR\s+equ\s+\$ AND 65535\s*$', 'CLRSCR:', text, flags=re.M)
    lines, deferred = [], None
    for line in text.splitlines():
        if line.startswith('RINGBASE\t'):
            deferred = line
            continue
        if re.match(r'\s+end\b', line, re.I):
            assert deferred is not None
            lines += [deferred, '\tend']
            continue
        match = re.match(r'^(\s*(?:[A-Za-z@?$_][A-Za-z0-9@?$_]*:\s*)?)db\s+(.*)$', line, re.I)
        if not match:
            lines.append(line)
            continue
        # Quote-aware tokens keep commas/semicolons inside strings intact.
        items = re.findall(r"\s*('(?:[^']|'')*'|[^,;]+|;.*)", match[2])
        first = True
        for item in items:
            item = item.strip()
            if not item or item.startswith(';'):
                continue
            if item.startswith("'"):
                chars = re.findall(r"''|[^']", item[1:-1])
                parts = ["'"+''.join(chars[i:i+32])+"'" for i in range(0, len(chars), 32)] or ["''"]
            else:
                parts = [item]
            for part in parts:
                lines.append((match[1] if first else '\t')+'db\t'+part)
                first = False
    return '\n'.join(lines)+'\n'


def port_xlt(text, program):
    """Explicit reference-port edits; never applied to production translation."""
    if program == 'wash':
        assert text.count('\tCLI\n') == 1
        text = text.replace('\tCLI\n', '\tCLI\n\tMOV AX,DS\n\tMOV SS,AX\n')
        text, n = re.subn(r'(\tMOV\s+SP,.*\n)', r'\1\tSTI\n', text, count=1)
        assert n == 1
        for old, new in [('MOV\tAL,Byte Ptr PNAME', 'MOV DI,(Offset PNAME)\n\tMOV AL,[DI]'),
                         ('MOV\tByte Ptr PNAME,AL', 'MOV [DI],AL')]:
            assert text.count(old) == 1
            text = text.replace(old, new)
    elif program == 'disk':
        text, n = re.subn(r'(\tMOV\s+SP,\(Offset STACK\)[^\n]*\n)',
                         r'\tMOV AX,DS\n\tCLI\n\tMOV SS,AX\n\1\tSTI\n', text, count=1)
        assert n == 1
        first, last = text.index('FRESTOR:'), text.index('FREE20:')
        block = text[first:last]
        block, n = re.subn(r'(MOV\s+(?:AL|DL|DH),)M\b', r'\1ES:M', block, count=4)
        assert n == 4
        text = text[:first]+block+text[last:]
        first, last = text.index('GSPBYT:'), text.index('GSPLUP:')
        block = text[first:last]
        assert block.count('[SI]') == 1
        text = text[:first]+block.replace('[SI]', 'ES:[SI]')+text[last:]
    return text


def listing_size(path, code_bytes=None, instructions=None):
    """Count object bytes, not source lines; retain data continuations.

    Reserve counts use listing address deltas. They include trailing BSS,
    unlike the rounded load span. ORG gaps are not instruction bytes.
    """
    counts = Counter(code=0, data=0, reserve=0)
    reserves = []
    ops = Counter()
    category, pending = 'code', None
    for line in path.read_text(errors='replace').split('\x1a')[0].splitlines():
        address = re.match(r'^ ([0-9A-F]{4})\s', line)
        if not address and '$' in line[23:]:
            address = re.match(r'^   ([0-9A-F]{4})\s', line)
        if address and pending is not None:
            end = int(address[1], 16)
            assert end >= pending, (path, line, pending)
            counts['reserve'] += end-pending
            reserves.append((pending, end))
            pending = None
        source = line[23:].split(';', 1)[0].strip() if len(line) > 23 else ''
        tokens = source.upper().split()
        directive = next((t for t in tokens[:2] if t in ('DB', 'DW', 'DD', 'RS', 'RW', 'RB')), None)
        if directive in ('RS', 'RW', 'RB') and address:
            operand = re.split(r'\b'+directive+r'\b', source.upper(), maxsplit=1)[1].strip()
            if '$' in operand:
                pass  # xlt88 expresses fixed ORG padding as RB (origin-$).
            elif operand.isdecimal():
                size = int(operand) * (2 if directive == 'RW' else 1)
                counts['reserve'] += size
                start = int(address[1], 16)
                reserves.append((start, start+size))
            else:
                pending = int(address[1], 16)
        obj = re.match(r'^ [0-9A-F]{4} ([0-9A-F]+)(?:\s|$)', line)
        continuation = re.fullmatch(r' {6}([0-9A-F]+)\s*', line)
        if obj:
            category = 'data' if directive in ('DB', 'DW', 'DD') else 'code'
            if category == 'code':
                # ASM86 may print LABEL:MOV without intervening whitespace.
                mnemonic = re.sub(r'^\S+:\s*', '', source).split()[0].upper()
                if instructions is not None:
                    instructions.append((int(address[1], 16), mnemonic, bytes.fromhex(obj[1])))
                ops[mnemonic] += 1
                if code_bytes is not None:
                    code_bytes[mnemonic] += len(obj[1])//2
        if obj or continuation:
            encoded = (obj or continuation)[1]
            assert len(encoded) % 2 == 0
            counts[category] += len(encoded)//2
    assert pending is None, (path, 'unmeasured final reserve')
    initialized, last = 0, 0x100
    for line in path.with_suffix('.h86').read_text().split('\x1a')[0].splitlines():
        if line.startswith(':'):
            record = bytes.fromhex(line[1:])
            assert len(record) == record[0]+5 and sum(record) % 256 == 0
            if record[3] in (0x81, 0x82):
                initialized += record[0]
                last = max(last, int.from_bytes(record[1:3], 'big')+record[0])
    assert counts['code']+counts['data'] == initialized, (path, counts, initialized)
    loaded_reserve = sum(max(0, min(end, last)-max(start, 0x100)) for start, end in reserves)
    counts['gap'] = last-0x100-initialized-loaded_reserve
    assert counts['gap'] >= 0, (path, counts)
    return counts, ops


def instruction_audit(work, name, instructions, total):
    """Partition actual CMD bytes, keeping memory and register MOVs distinct."""
    image = (work/(name+'.cmd')).read_bytes()[128:]
    sizes = Counter()
    for pc, op, code in instructions:
        assert image[pc:pc+len(code)] == code, (name, pc, code)
        if op == 'MOV':
            prefix = code[0] in (0x26, 0x2e, 0x36, 0x3e)
            body = code[int(prefix):]
            if prefix:
                sizes['MOV segment prefixes'] += 1
            if 0xb0 <= body[0] <= 0xbf:
                group = 'MOV immediate to register'
            elif 0xa0 <= body[0] <= 0xa3 or body[1] & 0xc7 == 6:
                group = 'MOV direct memory'
            elif body[1] < 0xc0:
                group = 'MOV indirect memory'
            else:
                group = 'MOV between registers'
            sizes[group] += len(body)
            continue
        if op.startswith('J') or op == 'CALL':
            # Relative branches use the first byte after the instruction.
            if code[0] != 0xff:
                target = pc + len(code) + int.from_bytes(code[1:], 'little', signed=True)
                assert 0x100 <= target < len(image), (name, pc, target)
            group = op if op in ('CALL', 'JMP', 'JMPS') else 'Conditional branches'
        elif op in ('PUSH', 'POP') and code[0] in (6, 7):
            group = 'ES saves and restores'
        elif op in ('PUSH', 'POP', 'PUSHF', 'POPF'):
            group = 'Other stack operations'
        elif op in ('LAHF', 'SAHF'):
            group = 'Flag image'
        elif code == b'\x80\xf4\x10':
            group = 'Auxiliary carry inversion (XOR AH,16)'
        else:
            group = op
        sizes[group] += len(code)
    assert sum(sizes.values()) == total
    return sizes


def wash_returns(work, report):
    """Run the three affected WASH bodies in their actual assembled form."""
    for name, prefix in [('fresh', ''), ('same', 's')]:
        listing = (work/(name+'.lst')).read_text().splitlines()
        image = (work/(name+'.cmd')).read_bytes()[128:]

        def address(label, boundary=False):
            start = next(i for i, line in enumerate(listing)
                         if line[23:].strip().lower() == prefix+label+':')
            address = next(int(m[1], 16) for line in listing[start+1:]
                           if (m := re.match(r'^ ([0-9A-F]{4}) [0-9A-F]+ ', line)))
            if boundary and prefix:
                # A shared immediate load belongs to the next routine.
                # Exclude it only with the generated entry AND a complete
                # MOV reg,imm ending exactly at the ordinary entry.
                prior = next(i for i in range(start-1,-1,-1)
                             if re.match(r'^ [0-9A-F]{4} [0-9A-F]+ ', listing[i]))
                if any(re.fullmatch(r'i_arg[0-9]+:',line[23:].strip(),re.I)
                       for line in listing[prior-3:prior]):
                    at = int(listing[prior][1:5],16)
                    assert 0xb0 <= image[at] <= 0xbf and at+2+(image[at]>=0xb8)==address
                    return at
            return address

        # These routines have only local relative jumps and no absolute
        # references. Copy each complete body without rewriting instructions.
        lines = ['bits 16', 'cpu 8086', 'org 100h', 'jmp start']
        for label, end in [('sdehl', 'movbyt'), ('upcase', 'chklegl'), ('chklegl', 'cmpstr')]:
            code = image[address(label):address(end, boundary=True)]
            assert code and code[-1] == 0xc3, (name, label)
            lines.append(label+': db '+','.join(map(str, code)))
        lines += ['start:']
        words = (0, 1, 0xff, 0x100, 0x7fff, 0x8000, 0xffff)
        for a in words:
            for b in words:
                lines += [f'mov bx,{a}', f'mov dx,{b}', 'call sdehl',
                          f'cmp bx,{(a-b)&65535}', 'jne fail', f'cmp dx,{b}', 'jne fail']
        lines += ['mov bx,table', 'mov cx,256', 'again: mov al,[bx]', 'call upcase',
                  'sbb ah,ah', 'cmp ax,[bx+1]', 'jne fail', 'mov dx,bx', 'call chklegl',
                  'sbb ah,ah', 'cmp al,[bx]', 'jne fail', 'cmp ah,[bx+3]', 'jne fail',
                  'dec dx', 'cmp dx,bx', 'jne fail', 'add bx,4', 'loop again',
                  'mov dx,good', 'jmp print', 'fail: mov dx,bad',
                  'print: mov ah,9', 'int 21h', 'int 20h',
                  "good: db 'OK$'", "bad: db 'FAIL$'", 'table:']
        for byte in range(256):
            low = byte & 127
            upper = low if low < 96 else low & 95
            invalid = byte < 32 or byte >= 95 or 58 <= byte <= 62
            lines.append(f'db {byte},{upper},{255 if low < 96 else 0},{255 if invalid else 0}')
        with tempfile.TemporaryDirectory() as directory:
            probe = Path(directory)
            command, _, execute = runner(probe, 'msdos')
            (probe/'returns.asm').write_text('\n'.join(lines))
            command([os.environ.get('NASM', 'nasm'), '-f', 'bin', 'returns.asm', '-o', 'returns.com'])
            result = execute('returns', timeout=5).strip()
            assert result == b'OK', (name, result)
    report += ['Both WASH binaries passed 49 SDEHL word pairs, 256 UPCASE inputs and '
               '256 CHKLEGL inputs using the original machine instructions.', '']


def stack_probes(work, program, report):
    """Replay the actual SS:SP setup bytes with IF initially clear and set."""
    report += ['', '| Stack site | SS after | SP | IF after (entry 0 / 1) |',
               '| --- | --- | --- | --- |']
    for name in ('fresh', 'same'):
        image = (work/(name+'.cmd')).read_bytes()[128:]
        listing = (work/(name+'.lst')).read_text()
        sites = re.findall(r'^ ([0-9A-F]{4}) BC[0-9A-F]{4}\s+.*?\bMOV\s+SP,', listing, re.I | re.M)
        assert len(sites) == (2 if program == 'disk' else 1), (name, sites)
        for index, address in enumerate(sites):
            pos = int(address, 16)
            sp = int.from_bytes(image[pos+1:pos+3], 'little')
            # Only replay the reviewed straight-line register loads and CLI/STI.
            setup = {
                ('wash', 'fresh'): 'fa 8cd8 8ed0', ('wash', 'same'): 'fa 8cde 8ed6',
                ('disk', 'fresh'): '8cd8 fa 8ed0', ('disk', 'same'): '8cde 8ed6'
            }[program, name]
            reset_sp_only = index and name == 'fresh'
            prefix = bytes.fromhex('' if reset_sp_only else setup)
            enable = name == 'fresh' and not index
            code = image[pos-len(prefix):pos+3+enable]
            assert code == prefix + b'\xbc' + sp.to_bytes(2, 'little') + (b'\xfb' if enable else b'')
            assert image[pos+3] != 0xfb or enable
            assert 0x400 <= sp < 0xff00
            flags = (1, 1) if enable else (0, 0) if program == 'wash' else (0, 1)
            with tempfile.TemporaryDirectory() as directory:
                probe = Path(directory)
                command, _, execute = runner(probe, 'msdos')
                for entry, expected in enumerate(flags):
                    # Deliberately separate SS from DS to expose an omitted reload.
                    source = f"""bits 16
cpu 8086
org 100h
cli
mov ax,ds
inc ax
mov ss,ax
mov sp,3f0h
{'sti' if entry else 'cli'}
db {','.join(map(str, code))}
pushf
pop bx
cli
mov dx,ss
mov cx,sp
mov ax,ds
mov ss,ax
mov sp,0fffeh
sti
{ 'inc ax' if reset_sp_only else '' }
cmp dx,ax
jne failed
cmp cx,{sp}
jne failed
and bx,200h
cmp bx,{expected * 512}
jne failed
mov dx,good
jmp print
failed: mov dx,bad
print: mov ah,9
int 21h
int 20h
good: db 'OK$'
bad: db 'FAIL$'
"""
                    (probe/'stack.asm').write_text(source)
                    command([os.environ.get('NASM', 'nasm'), '-f', 'bin', 'stack.asm', '-o', 'stack.com'])
                    result = execute('stack', timeout=5).strip()
                    assert result == b'OK', (program, name, index, entry, result)
            label = 'ported XLT86' if name == 'fresh' else 'xlt88'
            site = 'reset' if index else 'startup'
            segment = 'unchanged' if reset_sp_only else 'DS'
            report.append(f'| {label} {site} | {segment} | {sp:04X}h | {flags[0]} / {flags[1]} |')
    report += ['', 'Isolated CMD excerpts under emulation. IF checks do not test hardware interrupt delivery.', '']


def fresh_compare(work, source, dialect, program, report, native_port=None):
    """Return fresh/ported baseline and xlt88 names for runtime comparison."""
    command, build, _ = runner(work, 'cpm86')
    command([str(exe), '--dialect='+dialect, '--emit=asm80', str(source), 'common.asm'])
    text = (work/'common.asm').read_text().rstrip('\x1a')
    preparation = 'normalized ASM80 only'
    if program == 'disk':
        text = prepare_disk(text)
        preparation += '; rename seven symbols, restore CLRSCR code label, defer RINGBASE EQU, omit END operand, split DB items/strings'
    common = legacy_text(text)
    (work/'common.asm').write_bytes(common)
    log = command([os.environ.get('XLT86', 'cpm_xlt86'), 'common'], timeout=60)
    assert b'Translate-86' in log and b'Number of Errors:' not in log, log
    version = re.search(rb'XLT86 Version [^\r\n]+', log)
    assert version and (work/'common.asm').read_bytes() == common
    version = version[0].decode()
    # Preserve the raw translation even when assembly requires explicit edits.
    raw = (work/'common.a86').read_bytes()
    log = command([assembler, 'common'], codes=(0, 1))
    errors = re.search(rb'NUMBER OF ERRORS:\s+(\d+)', log)
    assert errors, log
    expected = 2 if program == 'wash' else 0
    assert int(errors[1]) == expected, log
    report += ['', '## Fresh XLT86 / identical-input comparison', '',
               f'Translator: {version}. Preparation: {preparation}.',
               f'Common ASM80 SHA256: `{hashlib.sha256(common).hexdigest()}`.',
               f'Raw XLT86 SHA256: `{hashlib.sha256(raw).hexdigest()}`; ASM86 errors: {int(errors[1])}.',
               'Both translators receive exactly the same prepared bytes. Raw output is not the supplied patched reference.', '']
    if not expected:
        command([gencmd, 'common', '8080'])
    patched = port_xlt(raw.decode().replace('\r\n', '\n').rstrip('\x1a'), program)
    (work/'fresh.a86').write_bytes(legacy_text(patched))
    log = command([assembler, 'fresh'])
    assert b'NUMBER OF ERRORS:   0' in log and b'ERROR NO:' not in log, log
    command([gencmd, 'fresh', '8080'])
    build('same', common, 'asm86')
    build('sized', common, 'asm86', options=['--opt-size'])
    rows = [('fresh XLT86 + explicit port' if program != 'vtl' else 'fresh XLT86', 'fresh'), ('xlt88 identical input', 'same'),
            ('xlt88 --opt-size', 'sized')]
    if native_port is not None:
        build('sameport', common, 'asm86', patch=native_port)
        rows.append(('xlt88 + explicit port', 'sameport'))
    if not expected and program != 'vtl':
        rows.insert(0, ('raw XLT86', 'common'))
    report += ['| Build | Instruction bytes | Initialized data | Reserved bytes | ORG gaps | Load span |',
               '| --- | ---: | ---: | ---: | ---: | ---: |']
    stats, byte_stats, audit = {}, {}, {}
    for label, name in rows:
        byte_stats[name] = Counter()
        instructions = []
        count, ops = listing_size(work/(name+'.lst'), byte_stats[name], instructions)
        audit[name] = instruction_audit(work, name, instructions, count['code'])
        assert sum(byte_stats[name].values()) == count['code']
        if name == 'same':
            ordinary = count['code']
        if name == 'sized':
            assert count['code'] < ordinary, (program, count['code'], ordinary)
        span = cmd_span(work/(name+'.cmd'))
        report.append(f'| {label} | {count["code"]} | {count["data"]} | {count["reserve"]} | {count["gap"]} | {span} |')
        stats[name] = ops
    report += ['', 'Reserved bytes include trailing BSS; load span includes holes and paragraph padding, so these columns are not additive.',
               'Explicit XLT86 port: '+({'vtl':'none', 'wash':'SS/interrupt setup and two PNAME accesses via DI',
                                       'disk':'SS/interrupt setup and five ES reads'}[program])+'.',
               'Instruction counts (fresh baseline / xlt88): '+', '.join(
                   f'{op} {stats["fresh"][op]}/{stats["same"][op]}'
                   for op in ('MOV','LAHF','SAHF','PUSH','POP','XCHG','NOP','INT'))+'.', '']
    # Byte accounting complements textual inspection; these are instruction
    # families, not claims that every byte in a family has the same purpose.
    report += ['| Instruction family | XLT86 bytes | xlt88 bytes | Difference |',
               '| --- | ---: | ---: | ---: |']
    groups = [('Flag image', {'LAHF', 'SAHF'}), ('XOR', {'XOR'}),
              ('AND/OR', {'AND', 'OR'}), ('Register stack', {'PUSH', 'POP'}),
              ('MOV', {'MOV'}), ('XCHG', {'XCHG'}),
              ('ADD/shift', {'ADD', 'SHL'}), ('Other', set())]
    remaining = set(byte_stats['fresh']) | set(byte_stats['same'])
    for label, mnemonics in groups:
        selected = mnemonics if label != 'Other' else remaining
        a, b = (sum(byte_stats[name][op] for op in selected) for name in ('fresh', 'same'))
        report.append(f'| {label} | {a} | {b} | {b-a:+d} |')
        remaining -= selected
    report += ['', 'Families include OS adapter instructions; raw xlt88 precedes any explicit ES port.', '']
    report += ['| CMD instruction bytes by operation | XLT86 | xlt88 | Difference |',
               '| --- | ---: | ---: | ---: |']
    for group in sorted(set(audit['fresh']) | set(audit['same'])):
        a, b = audit['fresh'][group], audit['same'][group]
        report.append(f'| {group} | {a} | {b} | {b-a:+d} |')
    report += ['', 'Every listed instruction was checked against its loaded CMD bytes. '
               'Equal byte totals do not establish equal effects.', '']
    if program in ('wash', 'disk'):
        stack_probes(work, program, report)
    if program == 'wash':
        wash_returns(work, report)
    return 'fresh', 'sameport' if native_port is not None else 'same'
