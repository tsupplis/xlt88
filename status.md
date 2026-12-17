# Feature status

CLOSED applies to the documented contract; reopen for defects or agreed scope.

| Feature | Status / boundary |
| --- | --- |
| Parser → translator → emitter | CLOSED modular interfaces |
| ASM80 / M80 / MAC | CLOSED source subsets; inputs.md |
| Z80 input | PARTIAL. [Zilog text subset](inputs.md#z80-zilog-syntax) includes IX/IY jumps and named offsets, word ADC/SBC and all 16 block instructions. Also covers register-port I/O, absolute pair transfers, NEG and RLD/RRD. I/R, IM and interrupt returns require a port. |
| RMAC | CLOSED single-module source contract. Object linking is a separate step. |
| Compact CP/M-86 CMD | ASM86 text input with explicit RMAC sections or inferred code/data. VTL-2, WASH15 and DISK7 pass the [documented compact scenarios](design.md#compact-memory-model). |
| 8080 instructions | CLOSED native translation; RST 0 exits, RST 1–7 require monitor ports |
| NASM / ASM86 / MASM 3 / RASM-86 | CLOSED, both targets |
| Normalized 8080 output / text formats | CLOSED; macro expansion, names and round trips |
| Labels / EQU naming state | CLOSED for unchanged source; labels.md |
| CP/M-86 native BDOS lowerings | CLOSED, 39/39 entries; api.md lists runtime/port exceptions |
| DOS BDOS mapping | PARTIAL, 30/39 plus limited [DOS 1.x FAT12 support](api.md#dos-fat12) for 27 and 31. BDOS 46 is a separate DOS 2+ extension. Broader FCB semantics remain |
| COM input | PARTIAL. [HELLO, TST8080 and VTL-2](com.md#com-regression-examples) reassemble byte for byte. HELLO and VTL-2 need no map edits. [Z80 SCALC](com.md#z80-com-recovery) passes 80 command-line checks and 8 interactive sessions with the generated map unchanged. Native output requires map review. |
| State rebinding / assembler-map import | [Named text rebinding and unique address/name pairs](labels.md) |
| REL linking | PARTIAL. [LINK-80 subset](inputs.md#link-80-objects) with external chains, named COMMON and forward search of REL and IRL libraries. Two programs matched LINK 1.31 and ran on 16 native builds. IRL checks use a generated index. |
| CMD allocation policy | DEFERRED |

Translation assumes static code; generated/self-modifying instructions need an explicit port.
Internal representation cleanup is maintenance, not an open functional feature.
IN/OUT/DI/EI/HLT have native instruction checks, not hardware-equivalence proof.

## Evidence and dependency

The [Z80 regression](tests/z80.py) checks 235 shared instruction encodings
against expected bytes using CP/M ASM. It also checks all five JR forms and
displacement limits. The [sum example](examples/sum.z80) passes on both targets
with all four emitters and on compact CP/M-86 with ASM86.
The [extension test](tests/z80ext.py) exercises indexed memory and stack
access, loops, bits and alternate registers on the same nine builds. It
also checks 31 accumulator/flag vectors on each of the eight flat builds.
The [block test](tests/z80blk.py) executes transfers, searches, word arithmetic,
named offsets and indirect jumps on all eight flat builds. Compact ASM86 runs
the transfer, search, offset and jump fixtures. All eight flat builds assemble
block and register-port I/O. NASM runs on both targets use simulated ports to check counters,
addresses, data and flags. Physical device behavior is unverified.

PCE in 8088 mode passed 81,536 CPU
checks. The separate arithmetic suite passed all 70,400 cases.
Each target and assembler combination passed 10,192 checks. The monitor
reads back the loaded code before execution and checks the exit marker and
result. A deliberately incorrect expected flag verifies failure reporting.
These probes use a local console and exit fixture without booting an OS.

The CPU matrix defaults to PCE. The installed emu2 clears AF on ROL, RCL and RCR.
`XLT_CPU_EMU=emu2 python3 tests/cpufinal.py --quick` reports C6h instead
of D6h on the second DOS/NASM RLC case. A standalone
probe reproduces the difference. See [emu2 #94](https://github.com/johnsonjh/emu2-cpm86/issues/94)
and [Intel's flag contract](https://intel.github.io/SDM/instruction/RCL-RCR-ROL-ROR.html).
COM passed opcode, map, state, boundary and pointer-relocation tests across
eight native combinations. Targeted sanitizer checks passed.

| Application | Tested acceptance / remaining boundary |
| --- | --- |
| VTL-2 | Source and reviewed COM console/script execution agree, both targets/all emitters; ORG 0800h retained |
| [SORTER, ROMAN and RPN](com.md#sccz80-console-ports) | 24/24 native builds match Z80 console transcripts. Reviewed maps and `--sccz80-console` are required. Discovery found 107/107 pointer sites and left 17 bytes unknown across the three programs. |
| [CLISP](com.md#sccz80-image-sizes) | With the reviewed map, `--sccz80-console` and `--opt-size`, NASM builds match 9/9 commands per OS. xlt88 rejects the oversized default image on both targets. |
| [UPPER and CRC16](tests/sdcc.py) | SDCC conversion and file checksums, 80/80 scenarios across eight builds. UPPER uses `--dos-sequential` on DOS. |
| WASH15 | Twelve CP/M-86 reference scenarios. DOS with `--dos-sequential` passes 13 scenarios per emitter, including replace and a 513-record copy. Directory bounds and reduced DOS memory remain open. |
| DISK7 | Five ES reads inferred. CP/M-86 browsing, copy and free space match the reference, including 2 KiB startup. Original input assembles for DOS with `--dos-sequential --dos-fat12`, execution unverified. The [explicit DOS port](tests/dosdisk.py) passed 32/32 checks, including tab expansion and DOS 3.3 free space. DOS 1 reports free space unavailable. Only user 0 is supported. |
| DRI filename parser | Unchanged RMAC source passes tested scenarios, all eight combinations |
| Forth | Explicit console-only port passes; disk/printer work remains |
| PILOT / Tiny BASIC / Balloon | Monitor/restart/layout/FCB or hardware port blockers |

References in examples/ref are preserved: vtl2.a86 is direct xlt86 output;
was15.a86 and disk7.a86 include manual SS/interrupt/label-access/far-pointer
patches. Those patches are not generic translator rules. WASH reduced-memory
tests simulate base-page limits with canaries, not actual CMD allocation.

## XLT86 comparison

Fresh runs use identical prepared ASM80 bytes for both translators. The
[comparison audit](compare.md) records instruction, data, reserve, ORG and
load sizes separately from manual XLT86 port edits. All three applications
passed the tested transcript and file comparisons.

| Work item | Verified result |
| --- | --- |
| Register and flag liveness | Caller requirements include registers and flags. Comparisons can avoid temporary A copies, share AC correction or feed a saved PSW directly. |
| Word operations | Paired copies, ADD/ADC, SUB/SBB and comparisons use native word instructions where observable results agree. WASH15 SDEHL is 3 bytes. |
| Call-site analysis | Store-free paths through eight nested calls and up to 32 balanced stack words per frame. Loops and shared returns combine caller requirements. Exact DW entries retain all flags. Unbounded jumps and uncertain stack effects remain conservative. |
| Branch shortening | Repeated shortening, signed displacement boundaries and layout barriers tested. All eight builds encode and run the +127 and −128 cases. |
| BDOS dispatch | Shared CP/M-86 bodies retain native fallback. Mixed services use one flag save per chain. Eligible calls share one ES save across register setup. Compatible direct BDOS tail jumps share a return body. |
| Counted loops and byte loads | Eligible BC and literal B/C loops use LOOP with a range check. LDAX uses LODSB for DS reads and retains explicit far reads. |
| Redundant register transfers | Dead copies, equal registers at joins and through proved calls, direct byte loads and stores when A is dead. |
| Optimization diagnostics | Native `--opt-report` lists decisions with reasons and estimated byte savings. Reported and ordinary output match across all eight test builds. |
| [Translation controls](README.md#translation-controls-and-listings) | Block traces, source and assembly listings, jump shortening and return-flag policies. Scoped directives are opt-in. Tests cover all four readers for text input and all eight native builds. |
| Deferred auxiliary carry | Eligible loop exits and returns defer correction. DAA can test inverted AF directly. Backward calls and branches can reuse a correction created by a forward transfer. TST8080 drops from 2566 to 2094 instruction bytes on CP/M-86 ASM86. |
| PSW transfers | Direct copies from AH, carry-only restores and shared full PSW returns preserve stack order. Mixed restore requirements and differing pop orders tested on all eight builds. |
| Word sequences | Direct DE loads and operations between exchanges preserve live registers and flags. Adding a pair to zero becomes a copy with carry cleared if live. Zero loads use XOR when flags are dead. |
| Size option | `--opt-size` reduces the three applications from 6,898 to 6,721 instruction bytes. XLT86 uses 6,738. Extra calls require one additional stack word. |
| Application measurements | VTL-2 1610 bytes, WASH15 1691, DISK7 3597. Reductions of 133, 260 and 359 instruction bytes from the measured starting build. |
| Register, memory and PSW checks | Both translators pass the 32-state nested-call and overlapping-store test. On 96 operand probes both match every result byte. xlt88 matches 96 PSWs and XLT86 matches 51. |
| Stack and interrupt checks | Twelve SS/SP/IF cases passed. The manual XLT86 ports enable interrupts at startup. xlt88 keeps WASH disabled and preserves the incoming DISK7 state. |

Remaining limits include exhaustive program equivalence, proof of all shared
return destinations, actual interrupt delivery, DOS search metadata and FCB
semantics, and DISK7 allocation and CP/M 3.x port decisions.
