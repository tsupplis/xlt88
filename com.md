# CP/M COM discovery and reviewed translation

## 8080 COM recovery

CP/M 8080 binary at 0100h, not DOS/8086 COM. Start without a map:

```sh
./xlt88 --dialect=com --emit=asm80 input.com recovered.asm
```

COM discovery builds the shared source representation. The normal ASM80 emitter
writes `recovered.asm`; analysis also writes `recovered.map`. There is no extra
assembly output or special `.80` file. Exit **2** means the output is a draft
requiring review. Native emission is blocked without a reviewed map: TODOs do
not make an incomplete decode a native translation. Recovery is experimental.
Existing maps are preserved: use a reviewed map or another output basename.
If native lowering fails, the draft map is retained and exit is 1; select
ASM80 output to inspect recovered source. Output and state use normal staging.

Discovery follows direct transfers and call continuations from 0100h. Bounded
instruction analysis tracks return-address adjustments for inline arguments;
literal/register/stack hints can recover stack-loaded entries and inline jump
targets. Two consecutive low/high byte reads traced from the saved return
address to PCHL can produce a relocatable `word` candidate. Matching literal
values alone are insufficient. Discovery also follows an LHLD word or ordered
low and high byte reads through an LXI H cursor. Register copies, XCHG and
stack saves can carry these bytes to PCHL, a stack-based return, a memory
access or a BDOS print call. Only a control transfer establishes a code
candidate. A separate reference to the high byte leaves the word unresolved.
No application names or fixed helper addresses are recognized.

These are candidate classifications. Nested-call and indirect-entry hints
assume balanced calls and no stack aliasing; they are marked for review.
Unknown reads, indirect control flow and self-modification remain limitations.
Byte runs are grouped without crossing referenced addresses or diagnostic
boundaries. Unknown regions remain explicit; DB preserves their bytes without
claiming they are data. Runs of at least four printable ASCII bytes are shown
as quoted text within each bounded DB run; quotes, controls and high bytes stay
numeric. Printable runs can extend to 64 bytes without crossing a label or
classification boundary. This improves readability without classifying printable bytes as data.
Native emission remains blocked for unreviewed recovery.

### Data and pointer candidates

* BDOS function 9 establishes a candidate string through its first dollar
  sign. The selector and DE address must reach the call or tail jump.
* A loop can establish a table or message boundary when it reads consecutive
  bytes through HL, compares a byte with a known delimiter and loops back
  over those reads. The scan follows at most 64 instructions and eight
  helper calls. Character output loops can assume BDOS 2 preserves E.
  Check that assumption and any helper's effect on the cursor.
* Both searches stop within 4,096 bytes. Missing terminators, competing
  code or conflicting diagnostics leave the proposed range unclassified.
* An LXI pointer can survive one direct SHLD spill and a matching LHLD
  reload. Overlapping writes, unknown indirect stores and calls invalidate
  the spill. Pointer searches have a 512-instruction budget and follow up
  to eight nested calls. Adjusted pointers can still identify an LXI
  relocation but cannot establish an exact jump or string start.
* Writable slots can change at runtime. Initial destinations and recognized
  replacements are candidates. Check additional writes and aliasing.

### Reviewing a map

Review the generated listing and map: correct candidate code ranges, replace
`unknown` with `code`, `data` or `word`, and add `ptr` at LXI instructions that
load addresses. Unmarked LXI operands remain numeric constants. A supplied map
is your reviewed classification; the translator checks its structural validity,
not its semantic truth. Unknown ranges are rejected. Discovery adds `ptr` candidates when register
provenance reaches a memory access, stack/indirect transfer or known BDOS pointer
argument. A bounded straight-line prefix can supply C before LXI. Selector
copies and tail jumps to BDOS qualify. Copies, saved pairs and direct callees are followed.
DAD can identify a pointer in either addend when the other holds a known
offset of 0..255. The adjusted HL cannot establish an exact jump or string
start. An untouched base in BC, DE or a saved copy still can. Conditional
branches reserve search budget for the fall-through path, including loop
exits. Byte arithmetic and overwrites invalidate provenance. Searches are bounded,
and candidates still require review. In-image integers used only for arithmetic
remain literal; the analyzer does not reinterpret every in-image number.

A draft can suggest a final variable page when a masked, doubled index
forms L and a literal page sets H. The zero-filled tail must follow RET,
a direct store must reach its final byte and the proposed padding must
have no known references. Discovery and supplied maps check literal-derived
addresses through register copies, pair arithmetic, saved pairs, branches
and calls. When SP is known, both bytes of each stack access are checked,
including the return address pushed by a call. Each search starts at a
literal load and examines up to 64
instructions across paths. A detected access leaves the draft range
unknown or rejects a supplied gap. Review longer paths, computed addresses
and buffer extents manually. Mark live storage as data.

Use `gap` only for unused zero padding, not live storage. Nonzero gaps and known
references into them reject; native expansion must fit before the fixed origin (checked by the assembler).
BSS addresses beyond the file remain numeric. Preserve their layout explicitly
when needed; the reader cannot reconstruct missing ORG/DS declarations by itself.
Then translate:

```sh
./xlt88 --dialect=com --com-map=recovered.map --emit=asm80 input.com reviewed.asm
./xlt88 --dialect=com --com-map=recovered.map --target=cpm86 input.com output.a86
```

Map commands are lowercase; addresses are bare hexadecimal. Starts inclusive,
ends exclusive. Every file byte must be covered once; blank lines/# comments work.

```text
code 0100 010b
data 010b 0112
ptr 0100
```

| Command | Meaning |
| --- | --- |
| code start end | Complete documented 8080 instructions |
| data start end | Literal bytes, including 1Ah |
| word start end | Little-endian pointer words; even range length |
| ptr address | LXI at this address loads a pointer, not an integer |
| gap start end | Reviewed zero padding; emit ORG end to preserve the following fixed address |

Direct branches/memory operands already mean addresses. In-image references
must reach decoded boundaries. Direct transfers require an instruction start.
Both bytes of an in-image LHLD/SHLD must be present and outside gaps.
Generated lxxxx labels enter normal [state](labels.md).
One-past-end pointers are supported. Other LXI constants stay numeric. Numeric
out-of-image addresses retain their value without promising target equivalence.

Limits: 1..65280 bytes, initial byte code, map lines ≤255 characters. Rejects
unclassified/overlapping ranges, truncated/cross-boundary instructions, malformed
pointer annotations and twelve undocumented aliases. Target expansion may fail.
Computed pointers, source-byte inspection, self-modifying code and layout-based
arithmetic require manual review. Discovery does not resolve those constructs.
All 244 documented opcodes decode. Small reviewed programs execute across all
eight emitter/OS combinations. Tests include relocated inline-argument helpers,
inline dispatch, stack-loaded entries, SP resets and large unresolved regions.
## COM regression examples

The original CP/M assembler reproduces all three binaries byte for byte
from their recovered listings. The counts cover unclassified bytes in the
draft maps.

| Program | Before | Now | Review |
| --- | ---: | ---: | --- |
| HELLO | 30 | 0 | The output loop identifies the full message. The unchanged map passes execution checks on both targets and all four emitters. |
| TST8080 | 130 | 2 | Three BDOS messages recovered. The final two bytes still need review. |
| VTL-2 | 706 | 0 | The draft identifies the decimal table, both messages, 536 padding bytes and 133 variable bytes. |

`make vtlbench` assembles the unchanged source with real CP/M ASM80, recovers
ASM80 from its COM and checks byte-identical reassembly. The test checks the inferred
0800h variable origin against the source and uses the map unchanged. Pointer
sites come from analysis, not a list embedded in the test or translator.
COM-input and source-input native translations produce identical transcripts
for arithmetic, stored programs, multi-record script input and return to console,
on CP/M-86 and DOS with all four emitters. This is reviewed-map acceptance;
automatic native COM translation remains open.

## Z80 COM recovery

Use `z80com` for a Z80 CP/M image loaded at 0100h. CPU selection is
explicit because some Z80 opcodes overlap undocumented 8080 aliases.

```sh
./xlt88 --dialect=z80com --emit=z80 examples/scalc.com draft.z80
# Review draft.map against the Zilog listing before translation.
./xlt88 --dialect=z80com --com-map=draft.map --target=cpm86 examples/scalc.com calc.a86
```

Discovery follows direct JP, JR, DJNZ and CALL edges. It recognizes direct
calls to a BDOS 0 exit stub. Exit 2 leaves a Zilog listing and a draft map.
Check indirect jumps, call continuations and every unknown range. The Z80
reader accepts `code`, `data`, `word` and `ptr`. Mark a literal pair load,
including IX or IY, with `ptr` to relocate it. Keep storage explicit.
The 8080 gap and pointer inference passes do not run on Z80 images.

| Z80 evidence | Draft classification | Review |
| --- | --- | --- |
| Dual entry followed by a DOS print/exit sequence and a dollar-terminated message ending at the Z80 jump target | DOS stub and text preserved as bytes | Verify both entry paths and the message address. |
| Recognized SCCZ80 runtime plus a short load or stack prefix ending at a compatible helper | Additional candidate code at an uncalled library entry | Check the register contract and stack effects. |
| Immediate HL, IX or IY load followed by a jump through the same register | Relocated pointer and candidate code entry | Check alternate entries and later changes. |
| Load from an initialized word followed by a matching indirect jump | Pointer word and candidate destination. A direct `LD A,(nn)` reading its high byte uses the relocated word label plus one. | Check writes to the slot. A transfer into the word remains invalid. |
| Mask and double A, add DE to HL and fetch the destination through HL | Up to 32 little-endian pointer words | Verify index bounds and table contents. |
| Direct call to a recognized SCCZ80 switch helper | Up to 64 inline pairs of destination and 16- or 32-bit key, then a zero terminator and default code | Check the helper, table and default path together. |
| SCCZ80 input or output formatter lookup | Key bytes, handler words and terminator | Confirm the lookup loop and handler calling convention. |
| Pushed continuation before an indexed callback | Code at the return address and a relocated literal | Check the indirect destination separately. |
| LDIR propagates a zero to the end of the image | Cleared storage, adjacent string literals and references to them | Verify the count and check any overlapping writes. |
| Direct byte or word store | Data at the destination when it does not conflict with decoded code | Check adjacent storage and runtime writes. |
| DE and C loaded before CALL or JP 5, including a direct selector wrapper | Relocated DE and printable dollar-terminated text for service 9, or an initialized 36-byte FCB for file operations | Verify the name, extent and service. Separate entry points within setup prevent inference. |
| Literal HL load followed by a call that scans bytes through HL until zero | Pointer and zero-terminated text | Check the delimiter and any spare zero bytes in a writable buffer. |
| Skipped region of at most 512 bytes after RET and before known code | Candidate routines that call known code, balance stack operations and branch locally to instruction boundaries at matching stack depths | Verify the entries. Uncalled code and binary data can look alike. |

These are bounded heuristics. Even a map with no unknown bytes requires
review. Discovery never emits native code directly.

The decoder covers shared operations, CB, ED and IX/IY forms supported by
the Zilog reader. Unsupported or truncated instructions stop discovery on
that path and block reviewed code. This includes undocumented aliases,
redundant prefixes, ED encodings of the shorter HL memory loads and stores,
interrupt modes, interrupt returns and I/R transfers. Zilog review output
preserves address labels and cannot import a symbol naming state.

### Larger Z80 recovery checks

Five z88dk examples were compiled locally with SCCZ80
(`zcc +cpm -O3`, build 23854-4d530b6eb7). Each column counts unknown
bytes in the same COM image at a successive stage of discovery.

| Program | COM bytes | Switch tables | Initial | With switches | With callbacks and storage |
| --- | ---: | ---: | ---: | ---: | ---: |
| DPB | 8,921 | 2 | 4,882 | 3,045 | 142 |
| ROMAN | 8,797 | 2 | 3,352 | 2,700 | 100 |
| SORTER | 7,369 | 2 | 2,742 | 1,229 | 107 |
| RPN | 8,758 | 2 | 3,121 | 2,469 | 124 |
| CLISP | 32,366 | 9 | 22,030 | 14,893 | 1,036 |

SjASMPlus 1.24.0 reassembled all five draft listings byte for byte.
Unknown ranges survive as DB records. DPB remains a temporary recovery
probe. The four console programs below have reviewed maps. [Regression fixtures](tests/zcom.py)
execute matching and default paths for both switch formats and both arms
of a relocated jump table on each native target with all four assemblers.

### SCCZ80 console ports

Three COM files were built from the z88dk `examples/console` programs
`sorter.c` (Joe Mackay), `roman.c` (Jim Walsh) and `rpn.c` (GBDK adaptation).
Rebuilding with linker maps produced identical binaries. The project keeps
the compiled inputs and reviewed maps. The tests need neither z88dk nor
the Z80 emulator used to capture reference output.

| Reviewed map | Inferred pointers | Native acceptance |
| --- | ---: | --- |
| [SORTER](examples/sorter.map) | 26/26 | Both descending and ascending lists of 100 integers |
| [ROMAN](examples/roman.map) | 38/38 | Five command-line values, including single digits |
| [RPN](examples/rpn.map) | 43/43 | Chained calculations, division error, retained value and exit |

Discovery identifies the two redirection modes and the empty program
name from the command-tail reader and the corresponding DE/HL loads.
The reviewed maps retain these annotations as checks. Across the three
programs, DOS stub and library entry recognition left 34, 29 and 39
unknown bytes respectively. Checking bounded stack epilogues and alternate
entries that jump to known instructions reduced those counts to 8, 3 and 6.
The earlier table gives results before startup recognition.

Use `--sccz80-console` only with a reviewed map. The reader follows the
entry stub, connects the saved stack pointer to the restore operand and
checks the cleanup and unique IX-saving BDOS gateway. Mark the original
restore and exit sequence as data. The diagnostic gives the address range.
A conflicting entry into a replaced sequence stops translation.

The adapter provides a 4 KiB stack, normalizes the command tail and exits
after library cleanup. The dynamic gateway permits BDOS 2 and 6 and
returns CP/M 2.2 in A for the SCCZ80 version query (12). Other
selectors report an error and terminate. File redirection is unsupported.
Use `--emit=z80` with the option to inspect the adapted source.

```sh
./xlt88 --dialect=z80com --sccz80-console --com-map=examples/roman.map examples/roman.com roman.asm
nasm -f bin roman.asm -o roman.com
```

[Native tests](tests/sccz80.py) compare the console output against the
originals run under tnylpo, accounting for line endings and the CP/M-86
runner's extra newline on exit. Each program ran on DOS and CP/M-86
with NASM, ASM86, MASM 3 and RASM-86.

### SCCZ80 image sizes

NASM flat images in bytes, including the 4 KiB stack and reserved data.
The CP/M-86 column excludes CMD packaging. Savings compare the two DOS builds.

| Program | Z80 COM | DOS default | DOS `--opt-size` | Saved | CP/M-86 `--opt-size` |
| --- | ---: | ---: | ---: | ---: | ---: |
| SORTER | 7,369 | 33,264 | 23,382 | 29.7% | 23,503 |
| ROMAN | 8,797 | 38,194 | 27,141 | 28.9% | 27,270 |
| RPN | 8,758 | 36,639 | 26,551 | 27.5% | 26,664 |
| CLISP | 32,366 | 86,437 (overflow) | 58,822 | 31.9% | 59,219 |

In the optimized DOS CLISP listing, 973 `ADD HL,rr` sites, 207 `EXX`
sites and 4 `EX AF,AF'` sites call three shared routines. These are counts
of call sites, not execution frequencies. The routines occupy 72 bytes
including returns. Z80 register state and scratch still use 16 bytes.
See [stack requirements](design.md#size-optimization).

[CAMPUS LIsP](examples/clisp.com) was compiled from the z88dk
[CLISP example](https://github.com/z88dk/z88dk/blob/master/examples/clisp/clisp.c)
with the same compiler and options as above. See the [license](examples/clisp.txt).
Discovery leaves 908 bytes unclassified. The [reviewed map](examples/clisp.map)
uses a second link one page higher to check relocations. The version check
returns before the CP/M 3 clock code, which the map retains as data.

The default CLISP size was measured before the [flat size check](design.md#flat-image-size).
xlt88 now rejects that build on both targets. Use `--opt-size` with
`--sccz80-console` and the map.
[CLISP tests](tests/clisp.py) compare nine commands on each target with
the original Z80 session, including arithmetic, variables, lists, a
function definition and exit. Only NASM was tested for CLISP.

### SDCC file conversion

[UPPER](examples/upper.com) is a 212-byte test utility compiled locally with
SDCC 4.5.0 for Z80 (`-mz80 --no-std-crt0 --code-loc 0x100 --opt-code-size`).
It has a small CP/M entry point and BDOS wrappers. Its C loop converts ASCII
lowercase letters to uppercase in 128-byte records from INPUT.DAT and
creates UPPER.DAT. It prints O on success or F on failure.

Discovery matches the [reviewed map](examples/upper.map) for both 36-byte
FCBs and all six references. Use `--dos-sequential` on DOS.
[Regression](tests/sdcc.py) checks the source file, destination bytes and
status for missing input and 0, 1, 2 and 129 complete records. These cases
were also run on the Z80 original using tnylpo. Partial final records may
have different padding on different hosts. Neither SDCC nor tnylpo is
needed by the project.

### SDCC file checksums

[CRC16](examples/crc16.com) is a 361-byte utility compiled locally with
the same SDCC options. Pass a filename in the default FCB. It prints
CRC-16/CCITT-FALSE, the byte sum, 128-byte record count and line-feed
count as four hexadecimal words. A failed open prints F. Both indirect
jumps through HL return via the stack. The [map](examples/crc16.map)
covers the entire code image. The original under tnylpo and all eight
native builds matched independent checks for missing, empty, one-record,
two-record and 129-record inputs. Only the binary and map are fixtures.

### SCALC 0.1b

Kevin Boone's [corresponding source](https://github.com/kevinboone/cpm-scalc/tree/ba6064195b29007ca3bf93a6190ee0e586974739)
and [GPL v3 license](https://github.com/kevinboone/cpm-scalc/blob/ba6064195b29007ca3bf93a6190ee0e586974739/COPYING)
apply to [scalc.com](examples/scalc.com). The example was assembled locally
at 0100h on 2026-12-16. Its [build notes](https://github.com/tsupplis/xlt88/commit/54cc68b71f575d72d699f78407d7e7f91511437b)
describe the M80 directive and label conversion. Discovery uses only the
local COM file. The [reviewed map](examples/scalc.map) is the independent
reference for the regression.

Direct control flow reaches 1,236 bytes. Discovery also identifies 131 bytes
of uncalled routines, 122 data bytes and ten pointer annotations. The generated
map matches every reviewed range and pointer and needs no edits. Both Zilog
listings reassembled byte for byte. [Native tests](tests/zcom.py)
cover command-line arithmetic, precedence, signed results, hexadecimal input,
division by zero and syntax errors. Buffered input tests check a second
expression using the prior result and an empty line to exit.
