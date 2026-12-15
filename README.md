# xlt88

Native 8080 and [Z80 subset](inputs.md#z80-zilog-syntax) source translation
to 8086/8088 for CP/M-86 1.1 and PC DOS 1.0.
No CP/M emulator or universal compatibility runtime.

Translation assumes **static code**. Self-modifying code, generated instructions
and runtime patching of instruction operands require explicit native ports.
Writable data and pointer tables are different: their addresses and uses must
still be understood and relocated correctly.

## Use

```sh
make
./xlt88 --target=msdos --dialect=asm80 source.asm dos.asm
nasm -f bin dos.asm -o dos.com
./xlt88 --target=cpm86 --emit=asm86 source.asm cpm.a86
cpm86_asm86 cpm
cpm86_gencmd cpm 8080
```

Defaults: CP/M ASM (asm80) input and DOS target. Output `.a86` selects ASM86; `.asm` and
other extensions select NASM. `--emit` overrides that choice. Input dialect
and OS are never inferred from extensions. Use `./xlt88 --help` for all options.
Readers: asm80, m80, mac, rmac, z80, com. Emitters: nasm, asm86, masm3, drasm86, asm80.
For NASM CP/M output, assemble a flat binary then use bin2cmd to create a CMD.

### Z80 source

```sh
./xlt88 --dialect=z80 --target=cpm86 examples/sum.z80 sum.a86
./xlt88 --dialect=z80 --target=msdos examples/sum.z80 sum.asm
```

The [sample](examples/sum.z80) sums three bytes with a relative branch and
prints `Z80 OK` through BDOS. Use explicit Zilog syntax and colon labels.
Native output supports `JR`, `DJNZ`, IX/IY addressing and jumps, bit operations,
shifts, alternate registers, 16-bit `ADC`/`SBC` and Z80 flag handling. All 16
block transfer, search and I/O instructions are accepted. I/O uses native
ports and requires compatible hardware. Z80 binary input remains unsupported.
See the [accepted forms](inputs.md#z80-zilog-syntax).

### Separate CP/M-86 code and data

The default `--model=8080` keeps code and data together. Use
`--model=compact` for text input targeting CP/M-86 with ASM86. Run GENCMD
**without** its `8080` argument so the loader receives two groups.

```sh
./xlt88 --target=cpm86 --model=compact examples/hello.asm hello.a86
cpm86_asm86 hello
cpm86_gencmd hello
```

Code starts at CS:0000h. Data starts at DS:0100h after the base page.
Explicit RMAC CSEG/DSEG declarations take precedence. For unmarked
source, instructions go to code and DB, DW and DS go to data. An optional
initial ORG 100h sets the source origin. Later forward data origins can
pin buffers to a page. ORG and ALIGN need constants independent of label
placement. Each group is limited to 63,056 bytes,
including padding, the data base page and a final initialized data byte.
The combined size can exceed 64 KiB.

The unchanged VTL-2, WASH15 and DISK7 sources run in compact mode in
the application regression. Supported patterns include address-byte
extraction, writable inline text with a fixed terminator, checked table dispatch and a
local stack in DS. Unrecognized inline arguments, XTHL and PCHL uses
stop translation. Review dynamically constructed pointers, writes through
aliases and stack capacity before relying on a port.
See the [layout contract and limits](design.md#compact-memory-model).

The default DOS translation audits in-place file control blocks (FCBs).
For reviewed sequential programs that manipulate their own CP/M FCBs,
use separate DOS storage. For example, the unchanged WASH15 source builds with

```sh
./xlt88 --target=msdos --dos-sequential --dialect=m80 examples/wash15.asm wash.asm
nasm -f bin wash.asm -o wash.com
```

This mode requires a review of DMA bounds, file lifetimes and CP/M-specific
fields. See the [file service contract](api.md) before using it.

MASM 3 and RASM-86 use the tested Microsoft LINK/EXE2BIN packaging path:

```sh
./xlt88 --emit=masm3 source.asm output.asm
pcdev_masm3 'output.asm,output.obj;'
pcdev_link2 'output.obj,output.exe;'
pcdev_exe2bin output.exe output.com
```

For drasm86, generate output.a86 and run `pcdev_rasm86 output`, then LINK/EXE2BIN.
CP/M packaging uses `bin2cmd output.com output.cmd`. Tested assemblers: ASM86
1.1N2, MASM 3.00, RASM-86 1.4a; LINK 2.40. The no-STACK linker warning is expected.
Legacy output uses CRLF + final Ctrl-Z; NASM uses LF. Fixed-origin expansion
must fit. Legacy name collisions/invalid expressions fail before replacement.

## Inspect optimizations

```sh
./xlt88 --dialect=m80 --target=cpm86 --opt-report examples/wash15.asm wash.a86 > wash.tsv
```

`--opt-report` writes tab-separated decisions to standard output. Assembly
still goes to the requested file and warnings go to standard error. Use a
separate report file. The option requires native output.

Each row gives the expanded source record, decision, rule, estimated
instruction bytes saved, reason, opcode, label and original location when
available. Lowering decisions precede target optimizations, so records can
appear more than once or out of order. For example, a word countdown can
eliminate a four-byte zero test and then save another byte with `LOOP`.

The final summary counts applied and skipped decisions. Estimates compare
each rewrite with its local fallback. A skipped decision contributes zero.
`?` indicates an unpriced rewrite, excluded from the byte sum. The sum
does not predict the difference from a previous build, an assembler's
final layout or a change in execution time. Check the exit status before
using a report. Failed translations can produce partial output on stdout.

### Translation controls and listings

```sh
./xlt88 --trace-blocks --list-80 --list-86 examples/hello.asm hello.asm > hello.lst
```

These options apply to native output. Listings go to stdout. Run
`--opt-report` separately to keep its tabular format intact.

| Option | Inline | Effect |
| --- | --- | --- |
| `--trace-blocks` | `B` / `NOB` | Show basic blocks, predecessors, successors and register and flag liveness. |
| `--list-80` | `80` / `NO80` | Show expanded source, original 8080 addresses and source locations. |
| `--list-86` | `86` / `NO86` | Show numbered assembly lines from the selected emitter. |
| `--short-jumps` / `--no-short-jumps` | `J` / `NOJ` | Enable or disable jump shortening and conversion to LOOP. The default is on. Assemblers may still shorten jumps. |
| `--return-flags=mode` | `R` / `NOR` | `auto` infers caller needs by default. `all` keeps every flag live on return. `R` selects `unused` and `NOR` restores `auto`. |

**Use `unused` only when every affected caller ignores the returned flags.**
An incorrect assumption can change program behavior. The translator warns
when enabled. A conditional return still tests its condition and respects
flags needed on the fall-through path.

Enable `--directives` to apply standalone lines such as `;[B NOJ]` and
`;[NOB J]` to the following source in expansion order. ASM80 also accepts
column-one `[B NOJ]` lines. Directives stay in effect until changed, including
across includes and macro expansions. Without this option, comment lines
have no effect.

In the listing, column two identifies the expanded record. A block row gives its
first and last records. Edges refer to record numbers. A call's `next` is
its continuation and `?` marks an unresolved local target. Live rows show
the analysis use and kill masks and the values needed before and after each
record. Assembly rows give the output line number in column three. Record
zero covers generated setup and footer lines. A fused instruction can
represent several source records.

## Intermediate ASM80 (CP/M ASM)

`--emit=asm80` emits normalized CP/M ASM source before CPU/OS lowering, with macro
expansion and preferred names. Read it back using `--dialect=asm80`.

```sh
./xlt88 --dialect=m80 --emit=asm80 source.m80 review.asm
./xlt88 --dialect=mac --emit=asm80 source.mac review.asm
./xlt88 --dialect=rmac --emit=asm80 source.asm review.asm
./xlt88 --dialect=com --com-map=input.map --emit=asm80 input.com review.asm
```

## COM input

```sh
./xlt88 --dialect=com --emit=asm80 input.com recovered.asm
# Review recovered.asm and recovered.map; resolve unknown regions and pointers.
./xlt88 --dialect=com --com-map=recovered.map --target=cpm86 input.com output.a86
```

COM discovery feeds the normal selected emitter: one requested assembly output,
plus the analysis map. Automatic COM recovery is **experimental**.
Unreviewed recovery can be emitted only as ASM80 for inspection (exit **2**);
Native emission is blocked (exit **1**) until a reviewed map is supplied.
Exit 0 means reviewed-map/text translation succeeded; 1 means an error.
Discovery follows register copies, stack saves and direct pointer spills.
It can identify indirect entries, BDOS print strings and delimiter-based
tables. HELLO runs with its generated map unchanged. VTL-2 needs one map
edit to separate padding from storage. Both run on both targets with all
four emitters. See [COM results and limits](com.md#com-regression-examples).

## xlt88 versus XLT86

XLT86 offers more segment controls. xlt88 is
stronger in integrated macro reading, DOS targeting and assembler choice.
“Not provided” is different from “implemented but not yet usable”.

| Area | XLT86 | xlt88 | Advantage / consequence |
| --- | --- | --- | --- |
| Optimization analysis | Global register/flag liveness | Byte-register and flag liveness, bounded direct-call summaries, branch shortening and targeted OS/FCB analyses | **XLT86: smaller instruction streams in the three measured cases**; semantic and speed superiority are not established |
| Optimization controls and inspection | Block traces, listings, jump and return-flag controls | [Equivalent controls](#translation-controls-and-listings) plus `--opt-report` | Both support scoped directives. xlt88 also explains rewrites and estimates byte savings |
| Memory models | Overlapping 8080 model, compact model and segment controls | Flat by default. CP/M-86 ASM86 can split explicit RMAC sections or infer code and data | Both support compact layouts. **XLT86** offers more segment controls |
| Macro programs | Requires externally expanded macro/repeat source | Built-in M80/MAC/RMAC expansion within documented subsets | **xlt88**: fewer preparation steps; unsupported dialect semantics must fail |
| DOS targeting | No DOS backend documented | 27/39 source BDOS functions mapped to DOS, including directory names and first-extent counts | **xlt88**: a capability XLT86 does not provide; incomplete coverage remains |
| Assembler choice | ASM86 output | NASM, ASM86, MASM 3, RASM-86 | **xlt88**: four usable toolchains |
| Editable naming state | No comparable round-trip state documented | Export/import preferred labels and EQU names for unchanged source | **xlt88** for repeatable renaming |
| COM binaries | No binary-input reader documented | Automatic draft map/listing, then reviewed-map translation; difficult binaries remain unresolved | **xlt88 has a facility, not a closed solution**; native output requires a reviewed map |
| CP/M-86 correctness | Native translation, with manual patches needed in two supplied ports | 39/39 documented lowerings, with native-structure/segment and application assumptions still requiring review | **No demonstrated general winner**; function counts do not prove semantic equivalence |
| CPU correctness | Reference application behavior available | Extensive instruction/flag regression, with an identified emulator dependency | **No demonstrated winner** without running the same CPU suite against both |
| Flat CP/M-86 applications | VTL-2 runs directly. WASH15 and DISK7 need manual patches | All three pass the reference scenarios. DISK7 infers five ES reads | Matching results on the tested scenarios |
| Compact CP/M-86 applications | Compact output generated for all three. Execution unverified | Unchanged VTL-2, WASH15 and DISK7 sources pass the [compact tests](design.md#compact-memory-model), including a cross-drive copy | Only xlt88 has verified compact execution in this comparison |

XLT86 capabilities above come from its [1981 User's Guide](https://bitsavers.trailing-edge.com/pdf/digitalResearch/cpm/XLT86_Users_Guide_Sep81.pdf),
sections 1–3; xlt88 claims come from current code and recorded tests. “Not
documented” is limited to that version. VTL-2 checks expected result tokens,
not exhaustive equivalence.

Fresh XLT86 1.1 measurements use identical prepared ASM80 inputs, the same
ASM86 assembler and GENCMD 8080 model. The supplied patched references remain
separate runtime oracles. Counts below are instruction bytes from assembler
listings, cross-checked with initialized H86 byte totals; no timing claim is made.

| Program | Fresh XLT86 instruction bytes | xlt88 instruction bytes | Runtime comparison / adjustments |
| --- | ---: | ---: | --- |
| VTL-2 | 1,626 | 1,642 | Console and script transcripts match. No reference port edits |
| WASH15 | 1,672 | 1,798 | Five scenarios match after XLT86 SS/interrupt and PNAME-access fixes. Raw output has two assembly errors |
| DISK7 | 3,440 | 3,733 | Browsing, free-space and copying match. XLT86 needs SS setup and five ES edits. xlt88 infers the five reads |

VTL-2 has 129 versus 113 bytes of ORG padding. Both loaded spans round to 1,936
bytes despite the instruction difference. WASH15 and DISK7 each add 15 initialized
and 149 reserved bytes in xlt88's BDOS reset adapter; this implements source OS
behaviour and must not be counted as gratuitous optimizer overhead. Reports
separate instruction/data/reserve/ORG bytes and rounded load spans. Raw XLT86
uses 3,429 DISK7 instruction bytes before its explicit port edits.

DISK7 preparation expands MAC through the normalized emitter, renames seven
symbols, restores the conditional CLRSCR code label, defers RINGBASE EQU, removes
END's operand and splits DB strings. Both translators receive those same bytes.
Reports record common-input/raw-XLT86 hashes and all explicit target adjustments.

The first optimization removes a redundant LAHF when AH already contains the
canonical flag image restored by SAHF. It saves one instruction byte in VTL-2
and two in DISK7; WASH15 is unchanged. No memory access or register width changes.
A subsequent redundant SAHF removal saves one more VTL byte. The
[textual difference audit](compare.md) accounts for the net byte gap and
classifies flag, register, OS-adapter and native-port differences in all three.
Sharing equivalent guarded CP/M-86 service bodies saves 19 WASH bytes while
retaining the original selector checks and native fallback.

On identical inputs VTL-2 saves 101 instruction bytes, WASH15 saves 153 and
DISK7 saves 223 against the starting build. These figures include the cost
of clearing observable auxiliary carry after OR and XOR. The return analysis
removes two auxiliary-carry corrections in WASH15 and three in DISK7.
Exact DW vectors retain all flags at their destinations. Other routines
can now use their callers' requirements through loops and balanced saves.
Paired byte operations can now use native word instructions. WASH15's
SDEHL drops from 13 to 3 bytes because its callers need the word result
and can discard A and the flags. Byte comparisons can share the final AC
correction, and nearby CP/M-86 services can share an ES save. Compatible
BDOS tail jumps can share a service and return. Word loads, stores and
additions can operate directly on DE when surrounding exchanges cancel.
The translator can defer auxiliary-carry correction until a loop exits,
share it across returns and reuse saved flags across ordinary moves.
Identical PSW restores can share a return sequence while retaining every
stack transfer. VTL-2 now uses 36 LAHF and 36 SAHF instructions, with 32 of each in
XLT86. Mixed BDOS dispatch chains save flags once across all selector tests.
The [audit](compare.md) separates earlier adapter costs from these savings.

These application comparisons **do not establish full register, memory or flag
equivalence**. In particular, effects on both register halves, widened reads/writes,
neighbouring bytes, odd addresses, fixed alignment and every observable 8080 flag
(including auxiliary carry and PUSH PSW/DAA uses) remain constraints on optimization.
Self-modifying/runtime-generated code is outside the automatic translation contract.
A focused benchmark probe now checks `A=10h; SUI 1; PUSH PSW`: fresh XLT86
1.1 produces accumulator/PSW `0F/16`, while the existing 8080 reference model
expects `0F/06` and xlt88 matches it. This exposes an auxiliary-carry difference
in that case; it is not a full comparative CPU validation. No optimization has
been justified merely by XLT86 producing fewer bytes.
The [executed sequence classification](compare.md) now adds six full-PSW
witnesses, native register/memory/flag comparisons and fresh BDOS 6/13 probes.
Both fresh translators also run a common 32-PSW test of nested calls, byte
registers, stack balance and overlapping word stores. WASH and DISK reports
include execution of the assembled stack setup with both incoming IF states.
Run `python3 tests/xltseq.py --operands` to add one input for each of 96
arithmetic and flag operation forms. Both translators matched all 96 result
bytes. xlt88 matched 96 full PSWs and XLT86 matched 51 on those vectors.
The script accepts an optional report path and the same XLT86 override.

Reproduce using `tests/vtlbench.py`, `tests/wash.py` and `tests/diskref.py`, each
with an optional report path. Their shared `tests/xltref.py` runs fresh translation
through `cpm_xlt86` (`XLT86` overrides the wrapper path).

## Tests and documentation

`make` builds the translator from this directory with the system C toolchain.
`make test` uses Python 3, emu2, pce-ibmpc, bin2cmd and the assembler tools above on PATH.
Normalized-source and application comparisons also call `cpm_asm80` and
`cpm_xlt86`. See tests/toolrun.py for overrides. `make corpus` inventories
examples. `make vtlbench` compares VTL-2. To save a report, run
`python3 tests/vtlbench.py vtlbench.md`.

All 72 test commands passed in the December 2026 regression. The run included
[151,936 checks](status.md#evidence-and-dependency) across the PCE CPU matrix
(81,536) and the separate arithmetic suite (70,400).

`python3 tests/cpufinal.py --quick` checks 64 RLC cases on each build.
Omit `--quick` for the CPU matrix. Both commands and `make test` default to
PCE for this matrix alone. Set `XLT_CPU_EMU=emu2` to reproduce the
[rotate discrepancy](status.md). PCE runs in 8088 mode with no BIOS or disk image.
The [test fixture](tests/pce8088.asm) handles only console output and exit.

[Status and evidence](status.md) · [Architecture](design.md) ·
[Source dialects](inputs.md) · [Annotated COM](com.md) ·
[Labels/EQU state](labels.md) · [OS contracts](api.md).
