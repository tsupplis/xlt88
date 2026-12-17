# Source readers

All source readers feed the same pipeline. Closed means the following contract,
not every historical assembler extension. Unsupported syntax must diagnose.
Text accepts LF/CRLF/CR, final lines without newline and Ctrl-Z EOF. NUL and
lines over 254 characters reject. Normalized output round-trips through ASM80.

## ASM80 (CP/M ASM)

Column-one labels or explicit colon labels; indented operations. Optional
initial ORG 100h. DB/DW/DS/EQU and standalone power-of-two ALIGN 1..256.
Direct transfer expressions bind known original instruction boundaries, not
byte offsets in expanded x86 code. Fixed origins reject target overflow.

## Z80 (Zilog syntax)

Select `--dialect=z80` for plain Zilog text. Operations can start in column one.
Use `label:` for labels and `name EQU expression` for constants. An optional
`.Z80` line is accepted. Use ASM80 expressions, `ORG`, `ALIGN`, `END`, and
`DB/DW/DS` or `DEFB/DEFW/DEFS`. Macro definitions use
`name MACRO arg1,arg2` and `ENDM`. The shared expander supports LOCAL,
REPT and conditional blocks such as IF/ELSE/ENDIF. Use at most two arguments
per call. Zilog SET remains a bit instruction. Mode switching and INCLUDE
are unsupported. Select `z80com` for Z80 binary input.

| Group | Accepted forms |
| --- | --- |
| Loads | Byte registers and `(HL)`, immediate bytes and register pairs, `LD SP,HL`, A through BC/DE, absolute loads and stores for A, BC, DE, HL and SP |
| Arithmetic | `NEG`, `ADD/ADC/SBC A,src`, `SUB/CP/AND/OR/XOR src`, byte and pair `INC/DEC`, `ADD/ADC/SBC HL,rr` with BC, DE, HL or SP |
| Branches | `JP`, `CALL`, `RET` with optional NZ/Z/NC/C/P/M/PE/PO, `JP (HL)`, `JP (IX)`, `JP (IY)`, `JR` with optional NZ/Z/NC/C, `DJNZ` |
| Block transfer and search | `LDI/LDD/LDIR/LDDR`, `CPI/CPD/CPIR/CPDR` without operands. Use `CP n` for immediate compare. |
| Block I/O | `INI/IND/INIR/INDR`, `OUTI/OUTD/OTIR/OTDR` |
| Stack and exchange | `PUSH/POP` BC/DE/HL/AF/IX/IY, `EX DE,HL`, `EX (SP),HL` or IX/IY, `EXX`, `EX AF,AF'` |
| IX and IY | Immediate and absolute word loads, absolute stores, `LD SP,IX/IY`, pair INC/DEC and ADD with BC, DE, SP or itself. Indexed bytes support LD, INC, DEC and the byte arithmetic and bit operations. |
| Bits and shifts | `RLD/RRD` between A and (HL), `BIT/SET/RES` with literal bit 0..7, `RLC/RRC/RL/RR/SLA/SRA/SRL` on byte registers, (HL) or indexed bytes |
| Flags | `DAA`, AF stack and exchange, parity or signed overflow according to the instruction, documented S/Z/H/PV/N/C bits |
| Other | `RLCA/RRCA/RLA/RRA`, `CPL/SCF/CCF`, `NOP/HALT/DI/EI`, `IN A,(n)`, `OUT (n),A`. Literal `RST` uses byte addresses 0 through 38h in steps of eight. Only RST 0 has a native exit mapping. |

`JR` and `DJNZ` keep their two-byte source width. Targets must resolve
within -128 to +127 bytes of the next instruction. Native output may use
longer jumps. `DJNZ` decrements B modulo 256 and preserves flags on both
paths. `--emit=asm80` rejects relative branches and native-only extensions.
Listings show lowered operations at the original source addresses.

Use `(IX)`, `(IY+3)` or `(IX-field)` with constant displacements in -128..127.
Forward `EQU` constants work. Addresses and `$` cannot supply a displacement.
An indirect jump needs a native code address. Use a code label or a `DW`
pointer to one. Compact mode requires the immediately preceding load to
set the same register and rejects possible writes to protected pointers.

Block transfers and searches update BC after each byte. Repeat searches
stop on a match or zero count. Block I/O uses native port BC, with B
decremented after input or before output. Verify the device mapping before
running on hardware. See the [Zilog technical manual](https://www.homecomputermuseum.nl/wp-content/uploads/2025/02/Z80_CPU_Zilog_Technical_Manual_1977.pdf#page=47)
and [Sean Young's block I/O flag notes](https://raine.1emulation.com/archive/dev/z80-documented.pdf#page=19).

`IN r,(C)` and `OUT (C),r` use the full BC port address for A, B, C, D,
E, H or L. Input preserves carry and sets sign, zero and parity from
the byte read. Output preserves flags.

`IM 0/1/2`, `RETI`, `RETN` and transfers between A and I or R require
a hardware port and stop translation. Index halves and undocumented
flag bits 3 and 5 remain outside this subset.
Hardware and BDOS calls retain the existing target-specific limitations.

Programs using native Z80 extensions beyond relative branches reserve 16
bytes of private state before user storage. Review fixed origins and
absolute pointers when porting. Compact output needs data labels for
indexed data above the base page.

See the [Zilog CPU manual](https://www.bitsavers.org/components/zilog/z80/UM008003-1202_Z80_CPU_Users_Manual_2002.pdf#page=87)
for branch encodings and conditions.

## M80

Known operations may start in column one; .8080 and listing controls supported.
IF/IFT, IFE/IFF, IFDEF/IFNDEF, ELSE/ENDIF nest; conditions need previously known
values. INCLUDE/.INCLUDE resolve exact relative paths, with cycles rejected.
MACRO/ENDM supports positional/omitted/angle-grouped arguments, nested calls,
initial LOCAL labels and body-relative includes. REPT/IRP/IRPC and EXITM work;
EXITM exits the innermost expansion. Empty IRP/IRPC expand once with empty text.
Substitution supports &, ! escapes, % evaluation and IFB/IFNB/IFIDN/IFDIF.
String comparisons preserve case; double-semicolon macro comments disappear.

SET snapshots prior absolute values; cannot redefine EQU/labels. .RADIX uses
2..16 (default 10); B/D/H/O/Q suffixes override it. HIGH/LOW/NOT, arithmetic,
bitwise, shift and comparison operators are supported; true is 65535. Word
shifts bind with multiplication; << and >> retain their existing precedence.
NUL tests remaining text. Arithmetic uses checked host integers, not every
historical intermediate word-wrap rule. Ambiguous % output suffixes diagnose.

Limits: 32 include/macro nesting, 64 conditions/file, 32 parameters/locals/IRP
items, 65536 expansion iterations/records. No nested macro definitions,
parameter shadowing, IF1/IF2, Z80 or object modules. __m80_ is reserved.

## MAC

Adds optional line numbers, ! statement separators, embedded dollar removal,
16-character names, doubled quotes and selected listing controls. SET creates
versioned EQU bindings, including forward expressions. Labels on ORG/IF/END
retain location; END entry must resolve to 0100h. MACLIB loads one relative
basename.lib (basename ≤8). No library search path or pass-dependent assembly;
unsupported intermediate word wrapping in division/shifts/comparisons rejects.

## RMAC

Uses MAC expansion. The default section is CSEG. Repeated CSEG/DSEG switches
preserve order within each section. Flat output places code before data
starting at 0100h. Absolute-only ASEG uses the flat layout rules.
With [compact CP/M-86 output](design.md#compact-memory-model), explicit
CSEG and DSEG resume at independent offsets, including DB/DW/DS in CSEG.
Modules without section declarations use automatic placement. ASEG requires
flat output.
NAME is metadata; PUBLIC must resolve locally, with six-character collision
checks. Relocatable+absolute and matching-section subtraction are supported.
The source reader rejects EXTRN/COMMON, phase directives, mixed absolute
and relocatable placement, labelled switches and ORG inside relocatable sections.

## LINK-80 objects

`./xlt88 --link app.com examples/main.rel examples/show.rel` places all program sections in
input order from 0100h, followed by named COMMON blocks and then data. Reserved bytes
start at zero. The first module must start with code. A declared start
must resolve to 0100h. Run [COM recovery](com.md) on the linked image,
using `--dialect=com` or `--dialect=z80com` as appropriate.

| Supported records | Limits |
| --- | --- |
| Module names, entries, section sizes, location changes, literal bytes and relocated words | Declared section sizes, up to 256 modules, 4,096 definitions and 131,072 records including file markers |
| External and local chains, plus offsets | Missing names, duplicate definitions, cycles, overlaps and section overruns reject. |
| Named COMMON declarations, selection and relocated addresses | Up to 256 uninitialized blocks, in first declaration order. The first declaration must be the largest. Each module declares its own accessible size. |
| `--library=file.rel` or `--library=file.irl` | After an explicit input, a single forward scan loads members advertising a currently unresolved entry. Skipped members count toward input limits. |
| End module and end file | Byte-aligned modules. Zero, FFh or Ctrl-Z padding after the file marker. |

This subset follows section 1.6 of the [Digital Research LINK-80 guide](https://www.bitsavers.org/pdf/digitalResearch/cpm/LINK-80_Operators_Guide_Dec80.pdf#page=15).
Initialized COMMON, absolute placement, vendor extensions and
SDCC's ASCII REL format are outside this subset.

The [two-module example](tests/rel.py) uses saved RMAC 1.1 objects.
MAIN calls SHOW's public PUTMSG twice. SHOW reads a dollar-terminated
string from its data section. The 21 linked bytes match LINK 1.31
exactly after accounting for its 107 trailing Ctrl-Z bytes. The original
program and eight native builds print `OKOK`. The test checks the
reference digest and imports the saved LINK symbol map. Building and
testing require neither RMAC nor LINK.

```sh
./xlt88 --link pair.com examples/main.rel examples/show.rel
./xlt88 --dialect=com --emit=asm80 pair.com pair.asm
# Exit 2. Review pair.map and pair.asm before translation.
./xlt88 --dialect=com --com-map=pair.map --asm-map=examples/pair.sym pair.com native.asm
```

### Shared storage and library selection

`./xlt88 --link blocks.com examples/drive.rel --library=examples/blocks.rel`

The saved RMAC 1.1 driver calls FILL and WRITE from a LIB 1.1 library.
FILL copies 256 bytes from data into SHARE. WRITE checks the numeric
sequence after the message and prints `SHARED BLOCK OK`. UNUSED has a
missing external and is skipped. Passing the library as an ordinary
input includes UNUSED and fails. Repeat a library argument to search
earlier members again after later references appear.

For [indexed IRL libraries](https://seasip.info/Cpm/irl.html), the linker
checks the header, padded length and up to 4,096 index entries against
the actual member offsets and public names, including skipped members.
Names must fit the seven-character REL limit. The linker still reads the
stream in order. Tests wrap the saved LIB library in a generated index.
An original IRL archive has yet to be verified.

The [test](tests/rel.py) compares the image against the LINK 1.31
digest after adding 80 trailing Ctrl-Z bytes, then uses a reviewed layout
and [symbol map](examples/blocks.sym) for eight native executions. No
assembler or librarian for the original objects is needed by the test.
