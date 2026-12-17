"""Annotated COM decoding, symbol-state reuse and native execution."""
import json
import re
import os
from itertools import product
from pathlib import Path
import subprocess
import tempfile
from toolrun import exe, runner, root, hex_image


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    source, mapping, output = work/'input.com', work/'input.map', work/'out.asm'
    # LXI D,message; MVI C,9; CALL 5; JMP 0, followed by literal bytes.
    binary = bytes.fromhex('110b010e09cd0500c30000') + b'COM OK$'
    annotations = 'code 100 10b\ndata 10b 112\nptr 100\n'

    # Large unresolved regions must not create a label/record per byte and
    # overwhelm native analyses. Preserve exact bytes and referenced boundaries.
    payload = bytes(range(256))*96
    source.write_bytes(bytes.fromhex('3a1101c9') + payload)
    recovered = work/'large.asm'
    result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80',
                             str(source), str(recovered)], capture_output=True, timeout=10)
    assert result.returncode == 2, result.stderr
    listing = recovered.read_text()
    assert 'l0111:' in listing and len(listing.splitlines()) < 2000
    items = re.findall(r"'([^']*)'|([0-9]+)", '\n'.join(
        re.findall(r'\bdb\s+([^\r\n]+)', listing)))
    assert b''.join(text.encode('ascii') if text else bytes([int(number)])
                    for text, number in items) == payload
    assert "'" in listing  # Printable runs do not change unknown classification.
    assert 'unknown' in (work/'large.map').read_text()
    native = work/'large86.a86'
    result = subprocess.run([str(exe), '--dialect=com', str(source), str(native)],
                            capture_output=True, timeout=10)
    assert result.returncode == 1 and not native.exists(), result.stderr
    assert b'native output was not written' in result.stderr
    # A reviewed large data region still exercises native lowering performance.
    layout = work/'large.map'
    layout.write_text(f'code 0100 0104\ndata 0104 {0x104+len(payload):04x}\n')
    result = subprocess.run([str(exe), '--dialect=com', '--com-map='+str(layout),
                             str(source), str(native)], capture_output=True, timeout=10)
    assert result.returncode == 0, result.stderr
    # CLI contract failures explain an inapplicable option before I/O.
    for options, message in (
        (['--com-map='+str(mapping)], b'--com-map is only valid with --dialect=com'),
    ):
        output.write_text('preserve')
        result = subprocess.run([str(exe), *options, str(source), str(output)], capture_output=True)
        assert result.returncode == 1 and message in result.stderr, result
        assert output.read_text() == 'preserve'

    def discover(name, data):
        source.write_bytes(data)
        listing = work/(name+'.asm')
        result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80', source, listing],
                                capture_output=True, timeout=5)
        assert result.returncode == 2, result.stderr
        return listing.with_suffix('.map').read_text(), listing.read_bytes()

    # A masked word index supplies L, a literal page supplies H. Direct
    # stores independently locate storage at the end of the image.
    page = bytes.fromhex('e60387c6006f2602320802320902c9')
    def page_map(name, code, tail=bytes(10)):
        return discover(name, code.ljust(256, b'\0') + tail)[0]
    assert 'gap 010f 0200\ndata 0200 020a' in page_map('page', page)
    for i, code in enumerate((page.replace(b'\x87', b'\x00'), page.replace(b'\x26\x02', b'\x26\x03'),
                 page.replace(b'\x03', b'\x07'), page[:-1]+b'\x3a\x50\x01\xc9',
                 page[:-1]+b'\x21\x50\x01\xc9', page+b'\x01', page[:8]+b'\xc9')):
        assert 'gap ' not in page_map(f'neg{i}', code), code
    assert 'gap ' not in page_map('nonzero', page, bytes(9)+b'X')
    # CALL stores its return address below SP. With 115 DADs the expanded
    # NASM code would place RET at 01feh, in the first stack word.
    stack_code = bytes.fromhex('310002cd0901c30000') + b'\x09'*115 + page
    assert 'unknown 018b 020a' in page_map('stackgap', stack_code)
    for i, prefix in enumerate(('310002c5', '310102f5', '310002c40500',
                               '210002f9d5', '310202c5d5', '3102023be5',
                               '310202cd0901c30b01c5c9')):
        assert 'gap ' not in page_map(f'stk{i}', bytes.fromhex(prefix)+page), prefix
    for i, prefix in enumerate(('310202c5c1', '310002310802c5', '310202c5c1d5')):
        assert 'gap ' in page_map(f'top{i}', bytes.fromhex(prefix)+page), prefix
    # Split literals and adjusted pointers can address the apparent gap.
    for i, prefix in enumerate(('26012e1477', '2100022b77', '26012e507e',
                               '06010e5002', '16011e501a', '26012e50e5d112',
                               '21000211ffff197e', '26012e50c20a0121000277',
                               '16011e500e09cd0500', '26012e50f9')):
        assert 'gap ' not in page_map(f'use{i}', bytes.fromhex(prefix)+page), prefix
    for i, prefix in enumerate(('26012e50af', '26012e5021000277', '26022e0077')):
        assert 'gap ' in page_map(f'safe{i}', bytes.fromhex(prefix)+page), prefix

    # Each helper sends the address in the slot to an indirect transfer.
    # Moving that address through another register or the stack must still
    # produce a relocatable DW, including when native instructions expand.
    payload = bytes.fromhex('1e4b0e02cd0500c30000')
    indirects = []
    for name, prefix in (
        ('savedword', '2a1001ebe5d5e1d1e9'),
        ('copyword', '2a1001444d6069e9'),
        ('stackword', '2a1001e5c9'),
        ('byteword', '2110015e2356ebe9'),
    ):
        data = bytes.fromhex(prefix).ljust(16, b'\x00') + bytes.fromhex('1201') + payload
        layout, listing = discover(name, data)
        assert 'word 0110 0112' in layout and 'code 0112 011c' in layout, (name, layout)
        assert b'dw\tl0112' in listing and b'PCHL destination unknown' not in listing
        if name == 'byteword':
            assert 'ptr 0100' in layout
        indirects.append((data, layout.replace('unknown ', 'data ')))

    for name, prefix in (
        ('replaceh', '2a10012600e9'),
        ('shifted', '2a100123e9'),
        ('reset', '2a1001e5310080c9'),
        ('swapped', '21100156235eebe9'),
        ('sameint', '2a100101120109c9'),
        ('clobber', '2a1001cd0500e9'),
        ('badword', '2a1001e9'),
    ):
        dest = '0101' if name == 'badword' else '1201'
        data = bytes.fromhex(prefix).ljust(16, b'\x00') + bytes.fromhex(dest) + payload
        layout, _ = discover(name, data)
        assert 'word 0110' not in layout and 'code 0112' not in layout, (name, layout)

    # A pointer can be spilled, overwritten or reloaded from a different slot.
    for name, middle, used in (
        ('reload', '210000', True),
        ('partial', '321501', False),
        ('overlap2', '210000221301', False),
        ('destroy', '0200', False),
        ('callout', 'cd0500', False),
    ):
        data = bytes.fromhex('111601eb221401'+middle+'2a1401e9').ljust(22, b'\x00') + payload
        layout, _ = discover(name, data)
        assert ('ptr 0100' in layout) == used, (name, layout)
        assert ('code 0116 0120' in layout) == used, (name, layout)
        if used:
            indirects.append((data, layout.replace('unknown ', 'data ')))

    # MOV M,A uses the original HL even though it also invalidates the spill.
    layout, _ = discover('writes', bytes.fromhex('111601eb22140177002a1401e9').ljust(22, b'\0') + payload)
    assert 'ptr 0100' in layout and 'code 0116' not in layout

    # A writable message slot is not a jump vector. The initial text and
    # replacement are both data, even when their ASCII bytes decode as code.
    msg_image = bytes.fromhex('2115012210012a1001eb0e09cd0500c91201') + b'HI$AB$'
    layout, _ = discover('msgslot', msg_image)
    assert 'word 0110 0112' in layout and 'data 0112 0118' in layout, layout
    assert 'ptr 0100' in layout and 'pointer at 0110 is writable' in layout
    msg_map = layout
    pair = bytes.fromhex('2110015e23560e09cd0500c9').ljust(16, b'\0') + b'\x12\x01HI$'
    layout, _ = discover('msgword', pair)
    assert 'word 0110 0112' in layout and 'data 0112 0115' in layout, layout
    # An additional byte reference into a proposed word needs a map edit.
    clash = bytes.fromhex('3a11012a1001e9').ljust(16, b'\0') + b'\x12\x01\xc9'
    layout, listing = discover('clash', clash)
    assert 'word 0110' not in layout and 'high byte' in layout and b'l0111:' in listing
    # A dereferenced data pointer should relocate without forcing a decode.
    loaded = bytes.fromhex('2a05017ec90701dd')
    layout, listing = discover('loaded', loaded)
    assert 'word 0105 0107' in layout and b'dw\tl0107' in listing and 'code 0107' not in layout

    # Reading through a slot first must not mask a later dispatch. HL
    # still names the current entry after PCHL, including at a second jump.
    layout, _ = discover('alsojump', bytes.fromhex('2a0a017e2a0a01e900000c01c9'))
    assert 'code 010c 010d' in layout, layout
    layout, _ = discover('follow', bytes.fromhex('2a0401e9060101050009e9c9'))
    assert 'code 0106 010c' in layout, layout

    # String inference stops at the actual delimiter, leaving the suffix
    # unknown. Unterminated bytes, wrong selectors and code are not text.
    for name, body, text, found in (
        ('print', '110b010e09cd0500c30000', b'OK$xx', True),
        ('unterm', '110b010e09cd0500c30000', b'OKxxx', False),
        ('char', '110b010e02cd0500c30000', b'OK$xx', False),
        ('nostart', '110b010e09cd0500c30b01', b'OK$xx', False),
        ('through', '210b01cd1001c300000000', b'OK$xx'+bytes.fromhex('eb0e09c30500'), True),
    ):
        layout, _ = discover(name, bytes.fromhex(body)+text)
        assert ('data 010b 010e' in layout) == found, (name, layout)
        if found:
            assert 'unknown 010e 0110' in layout

    # A read loop consuming a sentinel is evidence. A lone read or the
    # same bytes with an unrelated back edge must leave the range unknown.
    for name, ops, found in (
        ('scan', '7e23fe7ec20301c9', True),
        ('once', '7e23fe7ec9', False),
        ('wrong', '7e23fe7ec20601c9', False),
        ('missing', '7e23fe7fc20301c9', False),
    ):
        data = bytes.fromhex('211001'+ops).ljust(16, b'\0') + b'abc~?'
        layout, _ = discover(name, data)
        assert ('data 0110 0114' in layout) == found, (name, layout)

    # A character output loop compares the same byte after restoring HL.
    # An E overwrite or another BDOS service invalidates that connection.
    print_loop = '5ee50e02cd0500e1237bfe0ac20301c30000'
    for name, body, found in (('echo', print_loop, True),
                              ('clobe', print_loop.replace('237b', '231c7b'), False),
                              ('read', print_loop.replace('0e02', '0e01'), False)):
        data = bytes.fromhex('212001'+body).ljust(32, b'\0') + b'line\n?'
        layout, _ = discover(name, data)
        assert ('data 0120 0125' in layout) == found, (name, layout)

    # Use the actual CP/M assembler for both original and draft. Keep
    # exact unknown ranges and byte-for-byte reconstruction independent.
    command, _, _ = runner(work, 'cpm86')
    for name, unknown in (('hello', []), ('tst8080', ['unknown 06bd 06bf'])):
        raw = (root/'examples'/(name+'.asm')).read_bytes()
        (work/'example.asm').write_bytes(raw.replace(b'\r\n', b'\n').replace(b'\n', b'\r\n') + b'\x1a')
        command([os.environ.get('ASM80', 'cpm_asm80'), 'example'])
        image = hex_image(work/'example.hex')
        layout, _ = discover(name, image)
        assert re.findall(r'^unknown .*$', layout, re.M) == unknown, layout
        command([os.environ.get('ASM80', 'cpm_asm80'), name])
        assert hex_image(work/(name+'.hex')) == image
        if name == 'hello':
            assert 'data 0115 0133' in layout and 'ptr 0100' in layout
            hello, hello_map = image, layout
        else:
            assert 'data 0103 014b' in layout and 'data 017a 01b2' in layout

    # Discovery uses the normal selected emitter; no companion assembly file.
    source.write_bytes(binary)
    draft = work/'draft.asm'
    result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80', str(source), str(draft)], capture_output=True)
    assert result.returncode == 2 and draft.exists(), result.stderr
    assert not list(work.glob("*.80"))
    draft_map, review = work/'draft.map', draft
    assert 'code 0100 010b' in draft_map.read_text()
    assert 'data 010b 0112' in draft_map.read_text()
    assert b'; XLT88 TODO:' in review.read_bytes() and b'LXI used as address' in review.read_bytes()
    assert review.read_bytes().endswith(b'\r\n\x1a')
    before = draft_map.read_bytes(), review.read_bytes()
    result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80', str(source), str(draft)], capture_output=True)
    assert result.returncode == 1 and before == (draft_map.read_bytes(), review.read_bytes())
    # Force an unresolved range to exercise reviewed-map rejection even
    # though the complete function 9 string is now inferred.
    draft_map.write_text(draft_map.read_text().replace('data 010b', 'unknown 010b'))
    result = subprocess.run([str(exe), '--dialect=com', '--com-map='+str(draft_map), str(source), str(draft)], capture_output=True)
    assert result.returncode == 1 and b'unresolved unknown' in result.stderr
    # Refining the generated map is sufficient to enter the normal pipeline.
    draft_map.write_text(draft_map.read_text().replace('unknown', 'data'))
    result = subprocess.run([str(exe), '--dialect=com', '--com-map='+str(draft_map), '--emit=asm80', str(source), str(draft)], capture_output=True)
    assert result.returncode == 0 and b'lxi\td,l010b' in draft.read_bytes(), result.stderr

    # Unreviewed recovery must not masquerade as native assembly.
    source.write_bytes(binary)
    for flavor in ('nasm', 'asm86', 'masm3', 'drasm86'):
        native = work/(flavor+'.a86')
        result = subprocess.run([str(exe), '--dialect=com', '--target=cpm86',
                                 '--emit='+flavor, str(source), str(native)], capture_output=True)
        assert result.returncode == 1 and not native.exists(), result.stderr
        assert b'native output was not written' in result.stderr
        assert native.with_suffix('.map').exists()
        assert not native.with_suffix('.80').exists()

    # Follow both branch paths and calls, but not indirect or invalid entries.
    for name, data, note in (
        ('branch', bytes.fromhex('ca0701cd0801c9c9c9'), None),
        ('indirect', bytes.fromhex('e900'), b'PCHL destination unknown'),
        ('invalid', bytes.fromhex('dd00'), b'invalid or truncated'),
        ('overlap', bytes.fromhex('c30101'), b'control flow enters an instruction operand'),
        ('short', bytes.fromhex('21ff'), b'invalid or truncated'),
    ):
        source.write_bytes(data)
        listing = work/(name+'.asm')
        result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80', str(source), str(listing)], capture_output=True)
        assert result.returncode == 2, result.stderr
        if note:
            assert note in listing.read_bytes(), listing.read_bytes()
        else:
            assert 'code 0100 0109' in listing.with_suffix('.map').read_text()

    # Inline argument recovery follows instruction behavior, independently of
    # helper address. The invalid byte is data, not a failed decode after CALL.
    for address in (0x108, 0x180):
        data = bytearray(bytes.fromhex('cd0001ddc30000'))
        data[1:3] = address.to_bytes(2, 'little')
        data.extend(bytes(address - 0x100 - len(data)))
        data.extend(bytes.fromhex('e37e23e3c9'))
        source.write_bytes(data)
        listing = work/f'inl{address:x}.asm'
        result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80',
                                 str(source), str(listing)], capture_output=True, timeout=10)
        assert result.returncode == 2, result.stderr
        assert 'data 0103 0104' in listing.with_suffix('.map').read_text()
        assert 'invalid or truncated' not in listing.read_text()

    # Conflicting return adjustments cannot establish an inline-data length.
    source.write_bytes(bytes.fromhex('cd0801ddc9000000e3ca100123e3c900e3c9'))
    listing = work/'conflict.asm'
    result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80',
                             str(source), str(listing)], capture_output=True, timeout=10)
    assert result.returncode == 2, result.stderr
    assert 'data 0103' not in listing.with_suffix('.map').read_text()
    assert 'COM 0103: reachable invalid' in listing.read_text()

    # A helper reads an inline target, advances the saved return and uses PCHL.
    data = bytearray(bytes.fromhex('cd08014001c30000e15e235623e5ebe9'))
    data.extend(bytes(0x140-0x100-len(data)))
    data.append(0xc9)
    source.write_bytes(data)
    listing = work/'dispatch.asm'
    result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80',
                             str(source), str(listing)], capture_output=True, timeout=10)
    assert result.returncode == 2, result.stderr
    assert 'word 0103 0105' in listing.with_suffix('.map').read_text()
    assert re.search(r'l0140:\s+ret', listing.read_text())

    # Matching literal bytes alone are insufficient evidence of relocation.
    for helper, kind in (('e12323e5211001e9', 'data'), ('e15e235623e5ebe9', 'word')):
        inline = bytes.fromhex('cd08011001c30000'+helper+'1e4b0e02cd0500c9')
        listing = work/(kind+'.asm')
        source.write_bytes(inline)
        result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80',
                                 str(source), str(listing)], capture_output=True, timeout=10)
        assert result.returncode == 2, result.stderr
        inline_map = listing.with_suffix('.map').read_text()
        assert kind+' 0103 0105' in inline_map, inline_map

    # A stack-loaded entry survives a tail jump; resetting SP discards old hints.
    for name, data, expected in (
        ('retentry', '211001444d310080c5c30c01c9000000c9', True),
        ('resetsp', '211001e5310080c90000000000000000c9', False),
    ):
        source.write_bytes(bytes.fromhex(data))
        listing = work/(name+'.asm')
        result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80',
                                 str(source), str(listing)], capture_output=True, timeout=10)
        assert result.returncode == 2, result.stderr
        assert bool(re.search(r'l0110:\s+ret', listing.read_text())) == expected

    # DAD D adjusts HL only. DE still identifies the original string,
    # even if it is restored from the stack after the addition.
    for i, (body, expected) in enumerate((('19', 'data'), ('19eb', 'unknown'),
                                         ('d519d1', 'data'), ('19e5d1', 'unknown'))):
        code = bytes.fromhex('110001210100'+body+'0e09cd0500c30000')
        code = code[:1]+bytes([len(code)])+code[2:]
        layout, _ = discover(f'base{i}', code+b'A$')
        assert f'{expected} {256+len(code):04x} ' in layout, layout
    # Address use, not an in-image number alone, supplies ptr candidates.
    for name, data, pointers in (
        ('before', '0e09110b01cd0500c300004124', {0x102}),
        ('tail', '1108010e09c305004124', {0x100}),
        ('copy', '110c013e094fcd0500c300004124', {0x100}),
        ('change', '0e09110d010e02cd0500c300004124', set()),
        ('direct', '2107017ec300002a', {0x100}),
        ('replace', '210a01210a017ec300002a', {0x103}),
        ('integer', '11080121000019c92a', set()),
        ('indexed', '210901110100197ec9002a', {0x100}),
        ('bcbase', '010901210100097ec9002a', {0x100}),
        ('debase', '210100110901197ec9002a', {0x103}),
        ('stackidx', '110b0121010019e5c10ac9002a', {0x100}),
        ('rebase', '110901210100191ac9002a', {0x100}),
        ('lostidx', '11090121010067197ec92a', set()),
        ('numeric', '11090121010019c900002a', set()),
        ('exitidx', '110901c203011ac9002a', {0x100}),
        ('unread', '21090111010019c900002a', set()),
        ('double', '210901297ec90000002a', set()),
        ('callee', '210b01cd0901c300007ec92a', {0x100}),
        ('saved', '111001d5cd0e01d11ac300000000afc92a', {0x100}),
        ('halves', '21090155621ac300002a', set()),
    ):
        source.write_bytes(bytes.fromhex(data))
        listing = work/(name+'.asm')
        result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80',
                                 str(source), str(listing)], capture_output=True, timeout=10)
        assert result.returncode == 2, result.stderr
        actual = {int(address, 16) for address in re.findall(r'^ptr ([0-9a-f]+)$',
                  listing.with_suffix('.map').read_text(), re.M)}
        assert actual == pointers, (name, actual, pointers)

    def run(data=binary, layout=annotations, *options, ok=True):
        source.write_bytes(data)
        mapping.write_text(layout)
        output.write_text('preserve')
        result = subprocess.run([str(exe), '--dialect=com', '--com-map='+str(mapping),
                                 *options, str(source), str(output)], capture_output=True)
        assert (result.returncode == 0) == ok, result.stderr.decode()
        if not ok:
            assert output.read_text() == 'preserve'
        return result

    # An explicit indirect word use is evidence; a numeric resemblance is not.
    for name, data, found in (
        ('indword', bytes.fromhex('2a0401e90601c9'), True),
        ('wordnum', bytes.fromhex('2a0401c90601c9'), False),
        ('wordout', bytes.fromhex('2a0401e90080c9'), False),
        ('wordself', bytes.fromhex('2a0401e90401c9'), False),
    ):
        source.write_bytes(data)
        recovered = work/(name+'.asm')
        result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80',
                                 str(source), str(recovered)], capture_output=True)
        assert result.returncode == 2, result.stderr
        layout = recovered.with_suffix('.map').read_text()
        assert ('word 0104 0106' in layout) == found, layout
        if found:
            assert 'code 0106 0107' in layout and 'review runtime writes' in layout
            mapping.write_text(layout)
            result = subprocess.run([str(exe), '--dialect=com', '--com-map='+str(mapping),
                                     '--emit=asm80', str(source), str(output)], capture_output=True)
            assert result.returncode == 0 and b'dw\tl0106' in output.read_bytes(), result.stderr

    # A proven indirect slot can receive additional literal entry addresses.
    source.write_bytes(bytes.fromhex('211101220c012a0c01e900000e01c30000c30000'))
    recovered = work/'stored.asm'
    result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80',
                             str(source), str(recovered)], capture_output=True)
    assert result.returncode == 2, result.stderr
    layout = recovered.with_suffix('.map').read_text()
    assert 'word 010c 010e' in layout and 'code 010e 0114' in layout, layout
    assert 'ptr 0100' in layout and 'indirect pointer at 010c is writable' in layout
    run(source.read_bytes(), layout.replace('unknown ', 'data '), '--emit=asm80')
    assert b'lxi\th,l0111' in output.read_bytes()
    assert b'indirect pointer at 010c is writable' in output.read_bytes()

    # Port hazards survive reviewed-map input and reach native generated TODOs.
    for name, data, layout, message in (
        ('opcode', '3e00320001c30000', 'code 100 108\n', b'store at 0100 overlaps decoded code'),
        ('operand', '210000220101c30000', 'code 100 109\n', b'store at 0101 overlaps decoded code'),
        ('bios', '2a0100c30000', 'code 100 106\n', b'reads CP/M-80 vector at 0001'),
        ('top', '2a0600c30000', 'code 100 106\n', b'reads CP/M-80 vector at 0006'),
    ):
        if name == 'operand':
            run(bytes.fromhex(data), layout, '--emit=asm80', ok=False)
            recovered = work/'hazard.asm'
            result = subprocess.run([str(exe), '--dialect=com', '--emit=asm80',
                                     str(source), str(recovered)], capture_output=True)
            assert result.returncode == 2 and message in recovered.read_bytes()
            continue
        run(bytes.fromhex(data), layout, '--emit=asm80')
        assert message in output.read_bytes(), (name, output.read_bytes())
        # The native translator may reject code-operand aliases itself; for
        # valid instruction boundaries the port TODO must remain visible.
        if name != 'operand':
            run(bytes.fromhex(data), layout, '--target=cpm86', '--emit=nasm')
            assert message in output.read_bytes(), (name, output.read_bytes())

    # Text formatting keeps quotes, controls, high bytes and short runs numeric.
    text_bytes = b"ABCD'EFGH;I,J" + bytes((0, 13, 10, 26, 127, 128, 255)) + b'XYZ'
    run(b'\xc9'+text_bytes, f'code 100 101\ndata 101 {0x101+len(text_bytes):x}\n', '--emit=asm80')
    rendered = output.read_text()
    assert "'ABCD',39,'EFGH;I,J'" in rendered, rendered
    assert '127,128,255,88,89,90' in rendered, rendered

    run(binary, annotations, '--emit=asm80')
    normalized = output.read_bytes()
    assert b'lxi\td,l010b' in normalized, normalized
    state = work/'names.sym'
    run(binary, annotations, '--emit=asm80', '--state-out='+str(state))
    names = json.loads(state.read_text())
    message = next(s for s in names['symbols'] if s['source_address'] == 0x10b)
    message['preferred_name'] = 'message'
    state.write_text(json.dumps(names))
    run(binary, annotations, '--emit=asm80', '--state-in='+str(state))
    assert b'lxi\td,message' in output.read_bytes()
    # A changed pointer interpretation changes the state identity.
    run(binary, annotations.replace('ptr 100\n', ''), '--state-in='+str(state), ok=False)

    # All documented opcode bytes decode; the twelve undocumented aliases do
    # not. Give each instruction enough trailing bytes without guessing data.
    aliases = {0x08, 0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0xcb, 0xd9, 0xdd, 0xed, 0xfd}
    low = '''nop lxi stax inx inr dcr mvi rlc - dad ldax dcx inr dcr mvi rrc
             - lxi stax inx inr dcr mvi ral - dad ldax dcx inr dcr mvi rar
             - lxi shld inx inr dcr mvi daa - dad lhld dcx inr dcr mvi cma
             - lxi sta inx inr dcr mvi stc - dad lda dcx inr dcr mvi cmc'''.split()
    high = '''rnz pop jnz jmp cnz push adi rst rz ret jz - cz call aci rst
              rnc pop jnc out cnc push sui rst rc - jc in cc - sbi rst
              rpo pop jpo xthl cpo push ani rst rpe pchl jpe xchg cpe - xri rst
              rp pop jp di cp push ori rst rm sphl jm ei cm - cpi rst'''.split()
    expected = low + ['hlt' if op == 0x76 else 'mov' for op in range(0x40, 0x80)]
    expected += [name for name in ('add', 'adc', 'sub', 'sbb', 'ana', 'xra', 'ora', 'cmp') for _ in range(8)]
    expected += high
    count = 0
    for opcode in range(256):
        run(bytes((opcode, 0, 0)), 'code 100 103\n', '--emit=asm80', ok=opcode not in aliases)
        if opcode not in aliases:
            assert re.search(r'l0100:\s+'+expected[opcode]+r'\b', output.read_text()), (opcode, output.read_text())
        count += opcode not in aliases
    assert count == 244

    # Annotated pointer words and explicit LXI pointers share normal labels.
    run(bytes.fromhex('210401e90401'), 'code 100 104\nword 104 106\nptr 100\n', '--emit=asm80')
    assert b'dw\tl0104' in output.read_bytes()
    # Explicit one-past pointers are useful for stack/buffer limits. Ordinary
    # LXI constants remain numeric even when their value lies inside the image.
    run(bytes.fromhex('210301'), 'code 100 103\nptr 100', '--emit=asm80')
    assert b'lxi\th,l0103' in output.read_bytes()
    run(bytes.fromhex('210301'), 'code 100 103', '--emit=asm80')
    assert b'lxi\th,259' in output.read_bytes()

    # Reviewed zero padding becomes an origin, preserving page-relative data.
    padding = bytes.fromhex('c30000') + bytes(13) + b'\x7f'
    layout = 'code 100 103\ngap 103 110\ndata 110 111\n'
    run(padding, layout, '--emit=asm80')
    assert b'org\t272' in output.read_bytes()
    run(padding[:8]+b'\x01'+padding[9:], layout, '--emit=asm80', ok=False)
    run(bytes.fromhex('3a0801c9')+bytes(12)+b'\x7f',
        'code 100 104\ngap 104 110\ndata 110 111\n', '--emit=asm80', ok=False)
    old = bytes.fromhex('26012e1477') + page
    old_map = 'code 0100 0114\ngap 0114 0200\ndata 0200 020a\n'
    for emit in ('--emit=asm80', '--emit=nasm'):
        stack_map = 'code 0100 018b\ngap 018b 0200\ndata 0200 020a\nptr 0100\n'
        result = run(stack_code.ljust(266, b'\0'), stack_map, emit, ok=False)
        assert b'mapped gap' in result.stderr, result.stderr
        result = run(old.ljust(266, b'\0'), old_map, emit, ok=False)
        assert b'computed address' in result.stderr, result.stderr
    # The emitted origin guard must reject expansion at assembly time.
    run(b'\x09'*8+b'\xc9'+bytes(7)+b'\x7f',
        'code 100 109\ngap 109 110\ndata 110 111\n', '--emit=nasm')
    result = subprocess.run([os.environ.get('NASM', 'nasm'), '-f', 'bin',
                             str(output), '-o', str(work/'gap.bin')], capture_output=True)
    assert result.returncode != 0 and b'TIMES value' in result.stderr, result.stderr

    for data, layout in [
        (b'', ''), (bytes(65281), 'code 100 101\n'),
        (b'\x21\x00', 'code 100 102\n'),
        (binary, 'code 100 10b\n'),
        (binary, annotations+'data 100 101\n'),
        (binary, annotations+'ptr 101\n'),
        (binary, annotations+'ptr 103 junk\n'),
        (binary, annotations+'ptr 100\n'),
        (binary, annotations+'#'+('x'*256)+'\n'),
        (binary, annotations+'ptr 103\x00ignored'),
        (binary, annotations.replace('112', '1000000000000')),
        (bytes.fromhex('c30301c9'), 'code 100 103\ndata 103 104\n'),
        (bytes.fromhex('cc03010000'), 'code 100 103\nword 103 105\n'),
        (bytes.fromhex('ca0301'), 'code 100 103\n'),
        (bytes.fromhex('220401c900000000c9'), 'code 100 104\ndata 104 105\ngap 105 108\ncode 108 109\n'),
        (bytes.fromhex('2a0401c900'), 'code 100 104\ndata 104 105\n'),
        (bytes.fromhex('c30101'), 'code 100 103\n'),
        (bytes.fromhex('210001'), 'code 100 101\ndata 101 103\n'),
        (b'\x00\x00', 'data 100 102\n'),
        (b'\x00\x00', 'code 100 101\nword 101 102\n'),
    ]:
        run(data, layout, '--emit=asm80', ok=False)

    run()
    # Map input, including hardlink aliases, must not be replaced by output.
    alias = work/'alias.map'
    alias.hardlink_to(mapping)
    result = subprocess.run([str(exe), '--dialect=com', '--com-map='+str(mapping),
                             str(source), str(alias)], capture_output=True)
    assert result.returncode and mapping.read_text() == annotations

    for target, flavor in product(('msdos', 'cpm86'), ('nasm', 'asm86', 'masm3', 'drasm86')):
        _, build, execute = runner(work, target)
        for trial, layout in indirects:
            mapping.write_text(layout)
            build('dispatch', trial, flavor, dialect='com', com_map=mapping)
            assert execute('dispatch', timeout=5).strip() == b'K', (target, flavor, layout)
        mapping.write_text(hello_map)
        build('hello86', hello, flavor, dialect='com', com_map=mapping)
        assert execute('hello86', timeout=5).strip() == b'Hello, world from Assembler!'
        mapping.write_text(msg_map)
        build('newmsg', msg_image, flavor, dialect='com', com_map=mapping)
        assert execute('newmsg', timeout=5).strip() == b'AB'
        mapping.write_text(inline_map)
        build('inline', inline, flavor, dialect='com', com_map=mapping)
        assert execute('inline').rstrip(b'\r\n') == b'K', (target, flavor)
        mapping.write_text(annotations)
        build('comtest', binary, flavor, dialect='com', com_map=mapping)
        assert b'COM OK' in execute('comtest'), (target, flavor)
        build('flat', normalized, flavor)
        assert execute('flat') == execute('comtest'), (target, flavor)
        # The recovered word must relocate when native code expands before
        # its target; byte preservation alone cannot validate this path.
        indirect = bytes.fromhex('2a0401e906011111010e09cd0500c30000') + b'COM OK$'
        mapping.write_text('code 100 104\nword 104 106\ncode 106 111\ndata 111 118\nptr 106\n')
        build('indirect', indirect, flavor, dialect='com', com_map=mapping)
        assert execute('indirect') == execute('comtest'), (target, flavor)
        print(target, flavor, 'annotated COM and normalized source execute identically', flush=True)
    print('COM: 244 documented opcodes, 12 alias rejections, maps/state/bounds and eight native paths passed')
