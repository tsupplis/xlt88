# xlt88

xlt88 translates Intel 8080 and Zilog Z80 assembly into native 8086/8088
assembly for PC DOS 1.0 and CP/M-86 1.1. The resulting program runs without
a CP/M-80 emulator. Generated or self-modifying instructions require a manual port.

[Functionality](#functionality) | [Examples](#examples) | [Usage](#usage) | [Comparison](#xlt88-versus-xlt86) | [Tests](#tests)

## Functionality

| Area | What xlt88 translates or produces | Limits and details |
| --- | --- | --- |
| 8080 | Byte and word operations, memory, stack, branches, calls, conditional returns, PSW and decimal adjust | RST 0 exits. RST 1-7 need monitor routines. Check native ports, interrupts and HALT on the target. |
| [Z80](inputs.md#z80-zilog-syntax) | Zilog text, JR/DJNZ, IX/IY, alternate registers, bits, shifts, NEG, RLD/RRD, word loads and arithmetic, all 16 block operations, immediate and register I/O | IM, RETI, RETN and I/R transfers stop with a porting diagnostic. No Z80 binary input or device emulation. |
| [Source dialects](inputs.md) | CP/M ASM, M80, MAC and RMAC. Macro expansion, includes, conditional assembly, repeats and local names vary by dialect. | Single module. No REL linking. |
| [Addresses](labels.md) | Resolve expressions, numeric targets, labels, EQU, ORG, ALIGN and data pointers before native expansion | Transfers must land on instructions. Expanded code must fit fixed origins. |
| [COM recovery](com.md) | Discover 8080 code, data, strings and pointer tables. Write an editable map and draft ASM80 source. | Experimental. Review the map before native translation. |
| [CP/M-86](api.md) | 39/39 source BDOS functions have translations, including console, file, drive and user services | Review native structures, segment use and dynamic service numbers. |
| [PC DOS](api.md) | 28/39 BDOS functions, including console, CP/M 2.2 version response, directory search, sequential and random file access | Checks file control blocks (FCBs). CP/M disk geometry, allocation and user areas need a port. |
| [Memory layout](design.md#compact-memory-model) | Flat code and data, or separate code and data inferred from source or specified by RMAC sections | Compact requires CP/M-86, ASM86 and text input. Each group can occupy up to 63,056 bytes. |
| Output | NASM, ASM86, MASM 3 and RASM-86 for either OS. Normalized ASM80 for source review and reuse. | ASM80 cannot represent Z80-only instructions. Legacy assembly uses CRLF and Ctrl-Z. |
| [Optimization](design.md) | Track live registers and flags across calls, combine byte operations, shorten branches, share flag corrections, returns and service code | Listings and reports explain individual decisions. Shorter code can add a taken branch. |
| [Symbol editing](labels.md) | Export and reuse preferred label and EQU names in JSON | Edit only `preferred_name`. The source must stay unchanged. |

## Examples

Eight flat builds cover four assemblers on each OS. **Assembled** means the
toolchain accepted the output. **Ran** refers to the scenarios linked below.

| Start here for | Source / reader | What to look for | Verified result or blocker |
| --- | --- | --- | --- |
| First program | [hello.asm](examples/hello.asm) / asm80 | Walk a string through HL, save HL across BDOS 2, print one character at a time | [Ran 8/8](tests/corpus.py). [COM recovery](com.md#com-regression-examples) needs no map edits. |
| Zilog syntax | [sum.z80](examples/sum.z80) / z80 | Sum three bytes with JR NZ, store and reload A, conditionally call BDOS 9 | [Ran 8/8 and compact](tests/z80.py), prints `Z80 OK`. [Indexed and alternate registers](tests/z80ext.py) and [block operations and ports](tests/z80blk.py) have separate fixtures. |
| CPU correctness | [tst8080.asm](examples/tst8080.asm) / asm80 | Arithmetic, flags, stack and conditional control flow | [Ran 8/8](tests/corpus.py), prints `CPU IS OPERATIONAL`. |
| Interpreter and relocation | [vtl2.asm](examples/vtl2.asm) / asm80 | Fixed ORG, console, stored programs and multi-record scripts | [Source and reviewed COM ran 8/8](tests/vtlbench.py), plus compact source. The generated map needs no edits. |
| Directory and file operations | [wash15.asm](examples/wash15.asm) / m80 | Search, display, copy and replace files using CP/M FCBs | [CP/M-86](tests/wash.py) flat and compact. [DOS](tests/washfile.py) requires `--dos-sequential` for the tested scenarios. |
| Macros and disk structures | [disk7.mac](examples/disk7.mac) / mac | Expand MAC, infer five ES reads, browse, report free space and copy across drives | [CP/M-86](tests/diskref.py) flat and compact. DOS still needs disk and user services. |
| Threaded execution | [forth.asm](examples/forth.asm) / m80 | FIG-Forth dictionary, definitions and arithmetic | Assembled 8/8 unchanged. [Console port](tests/forth.py) runs definitions and BYE. Disk and printer need work. |
| Machine-specific code | [balloon.asm](examples/balloon.asm) / asm80 | SOL-20 game and numeric transfers | Assembled 2/8, NASM only. Other assemblers require symbolic targets. Execution untested. |
| Transfer diagnostics | [pilot.asm](examples/pilot.asm) / asm80 | Targets ASCAN and CO | Normalizes. Native translation rejects targets outside instruction boundaries. |
| Operand diagnostics | [tinidisk.asm](examples/tinidisk.asm) / asm80 | Tiny BASIC source, line 1746 | Invalid 8080 operands block normalization and native output. |
| Explicit code and data | [Compact fixtures](tests/compact.py) / rmac | Switch between CSEG and DSEG and resume each section | Checks section placement, references and group size limits. |
| Label editing | [Naming fixture](tests/state.py) / asm80 | Export symbols, edit preferred names and translate again | Checks the saved names and normalized output. |
| Native FCB examples | [copy-dos.asm](examples/copy-dos.asm), [copycpm.asm](examples/copycpm.asm) | Compare DOS and CP/M-86 sequential copies of 128-byte records | [Smoke tests](tests/smoke.sh) check contents, missing input and destination collisions. These are native NASM programs. |
| Reference output | [VTL](examples/ref/vtl2.a86), [WASH](examples/ref/was15.a86), [DISK](examples/ref/disk7.a86) | Compare XLT86 output with translated programs | VTL is direct output. WASH and DISK include manual port edits. |
| Historical edits | [test1.asm](examples/test1.asm), [test2.asm](examples/test2.asm), [test.dif](examples/test.dif) | Inspect changes between two native diagnostic listings | Reference material excluded from the input corpus. |

## Usage

Build with `make` and a C compiler. Run `./xlt88 [options] input output`.
The default is ASM80 input, PC DOS and flat layout. Only the output suffix
selects an assembler. Use `.a86` for ASM86, anything else for NASM, or override
with `--emit`. Run `./xlt88 --help` for the option list.

```sh
make
# PC DOS, flat COM
./xlt88 examples/hello.asm hello.asm
nasm -f bin hello.asm -o hello.com

# CP/M-86, flat CMD
./xlt88 --target=cpm86 examples/hello.asm hello.a86
cpm86_asm86 hello
cpm86_gencmd hello 8080

# CP/M-86, compact CMD with separate code and data
./xlt88 --target=cpm86 --model=compact examples/hello.asm split.a86
cpm86_asm86 split
cpm86_gencmd split
```

| Task | Command or option |
| --- | --- |
| Choose input | `--dialect=asm80`, `m80`, `mac`, `rmac`, `z80` or `com` |
| Choose native output | `--target=msdos` or `--target=cpm86` with `--emit=nasm`, `asm86`, `masm3` or `drasm86` |
| Translate Z80 | `./xlt88 --dialect=z80 examples/sum.z80 sum.asm` |
| Inspect macro expansion | `./xlt88 --dialect=mac --emit=asm80 examples/disk7.mac review.asm` |
| Separate DOS FCB storage | `./xlt88 --dialect=m80 --dos-sequential examples/wash15.asm wash.asm`. Review [DMA bounds and file lifetimes](api.md) first. |
| Rename symbols | Export with `--state-out=names.sym`, edit preferred names, rerun with `--state-in=names.sym` |
| Recover a COM | `./xlt88 --dialect=com --emit=asm80 input.com draft.asm` writes `draft.map`. Exit 2 means review required. |
| Apply a reviewed map | `./xlt88 --dialect=com --com-map=draft.map --target=cpm86 input.com out.a86`. Exit 0 means success, 1 means error. |
| Package NASM for CP/M-86 | `nasm -f bin out.asm -o out.bin` then `bin2cmd out.bin out.cmd` |
| Assemble MASM 3 or RASM-86 | `pcdev_masm3 'out.asm,out.obj;'` or `pcdev_rasm86 out` for `out.a86` |
| Package either OBJ | `pcdev_link2 'out.obj,out.exe;'` then `pcdev_exe2bin out.exe out.com`. For CP/M-86 add `bin2cmd out.com out.cmd`. |

### Translation controls and listings

| Option | Inline | Effect |
| --- | --- | --- |
| `--trace-blocks` | `B` / `NOB` | Show control flow and live registers and flags. |
| `--list-80` | `80` / `NO80` | List expanded source, original addresses and locations. |
| `--list-86` | `86` / `NO86` | Match numbered assembly lines to source records. |
| `--short-jumps` / `--no-short-jumps` | `J` / `NOJ` | Enable (default) or disable branch shortening and LOOP conversion. Assemblers may still shorten jumps. |
| `--return-flags=auto`, `all`, `unused` | `R` / `NOR` | Infer caller needs by default or preserve all flags. R assumes unused flags, NOR restores auto. **Use unused only if every caller ignores returned flags.** |
| `--opt-report` | none | Write a TSV of applied and skipped rewrites with local byte estimates. |

Enable `--directives` for standalone lines such as `;[B NOJ]` and `;[NOB J]`.
Settings persist across includes and macro expansions until changed.
Run reports separately from listings. Both use stdout. Check exit status
before using partial output. See [report fields](design.md#reading-reports-and-listings).

```sh
./xlt88 --trace-blocks --list-80 --list-86 examples/hello.asm hello.asm > hello.lst
./xlt88 --dialect=m80 --target=cpm86 --opt-report examples/wash15.asm wash.a86 > wash.tsv
```

## xlt88 versus XLT86

| Capability | Digital Research XLT86 1.1 | xlt88 |
| --- | --- | --- |
| Input | 8080 source, macros expanded externally | 8080, built-in macro readers, Z80 subset and reviewed 8080 COM recovery |
| Targets and assemblers | CP/M-86, ASM86 | CP/M-86 and PC DOS, four assemblers |
| Segment control | C separates code and data. S follows source segments. Inline switches available. | Flat or compact per build. Compact infers placement or honors RMAC CSEG/DSEG. |
| Optimization controls | Scoped jump and return-flag controls, block traces and listings | Same control categories plus a report explaining individual rewrites |
| Repeatable renaming | No equivalent state file documented | Editable label and EQU naming state |
| Compact applications | Generated all three application outputs. Execution unverified here. | VTL-2, WASH15 and DISK7 ran in compact mode. |

The [XLT86 guide](https://bitsavers.trailing-edge.com/pdf/digitalResearch/cpm/XLT86_Users_Guide_Sep81.pdf#page=17)
describes the segment and optimization controls. The [comparison audit](compare.md)
uses identical prepared ASM80 inputs and counts ASM86 instruction bytes in the
flat CP/M-86 model. Smaller counts do not establish speed or correctness.

| Program | XLT86 | xlt88 | Difference | Comparison conditions |
| --- | ---: | ---: | ---: | --- |
| VTL-2 | 1,626 | 1,620 | -6 | Both loaded spans are 1,936 bytes after ORG padding. |
| WASH15 | 1,672 | 1,765 | +93 | XLT86 needs stack, interrupt and label-access edits. |
| DISK7 | 3,440 | 3,654 | +214 | XLT86 needs stack setup and five ES edits. |
| TST8080 | 1,832 | 2,109 | +277 | XLT86 needs a stack-segment fix to pass. |

## Tests

| Command | Coverage |
| --- | --- |
| `make corpus` | Unmodified ASM and MAC inputs. Executes HELLO and TST8080. Use `python3 tests/corpus.py corpus.md` for blocker details. |
| `python3 tests/z80.py` | Shared encodings, relative branches and the Z80 example |
| `python3 tests/cpufinal.py --quick` | 64 rotate cases per build. Omit `--quick` for 81,536 PCE checks. |
| `make vtlbench` | Compare VTL-2 against XLT86. [WASH](tests/wash.py) and [DISK](tests/diskref.py) have separate drivers. |
| `make test` | Full regression including the CPU matrix, 70,400 arithmetic checks and application scenarios |

The full suite uses Python 3, emu2, pce-ibmpc, bin2cmd, the assembler tools
above, cpm_asm80 and cpm_xlt86 on PATH. PCE uses a [local fixture](tests/pce8088.asm)
without a BIOS or disk image. See [tool overrides](tests/toolrun.py),
[test evidence and open issues](status.md) and [architecture](design.md).
