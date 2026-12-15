# Feature status

CLOSED applies to the documented contract; reopen for defects or agreed scope.

| Feature | Status / boundary |
| --- | --- |
| Parser → translator → emitter | CLOSED modular interfaces |
| ASM80 / M80 / MAC | CLOSED source subsets; inputs.md |
| RMAC | CLOSED single-module contract; no REL linking |
| 8080 instructions | CLOSED native translation; RST 0 exits, RST 1–7 require monitor ports |
| NASM / ASM86 / MASM 3 / RASM-86 | CLOSED, both targets |
| Normalized 8080 output / text formats | CLOSED; macro expansion, names and round trips |
| Labels / EQU naming state | CLOSED for unchanged source; labels.md |
| CP/M-86 native BDOS lowerings | CLOSED, 39/39 entries; api.md lists runtime/port exceptions |
| DOS BDOS mapping | PARTIAL, 27/39 including names and first-extent counts. Broader FCB semantics remain |
| COM input | PARTIAL: VTL-2 reviewed COM/source execution matches all eight combinations; automatic native recovery remains open |
| State rebinding / assembler-map import | DEFERRED |
| REL linking / CMD allocation policy | DEFERRED |

Translation assumes static code; generated/self-modifying instructions need an explicit port.
Internal representation cleanup is maintenance, not an open functional feature.
IN/OUT/DI/EI/HLT have native instruction checks, not hardware-equivalence proof.

## Evidence and dependency

After the word and flag optimizations, PCE in 8088 mode passed 81,536 CPU
checks. The separate arithmetic suite passed all 70,400 cases.
Each target and assembler combination passed 10,192 checks. The monitor
reads back the loaded code before execution and checks the exit marker and
result. A deliberately incorrect expected flag verifies failure reporting.
These probes use a local console and exit fixture without booting an OS.

The installed emu2 clears AF on ROL. The default CPU quick check still
reports C6h instead of D6h on the second DOS/NASM RLC case. A standalone
probe reproduces the difference. See [emu2 #94](https://github.com/johnsonjh/emu2-cpm86/issues/94)
and [Intel's flag contract](https://intel.github.io/SDM/instruction/RCL-RCR-ROL-ROR.html).
COM passed opcode, map, state, boundary and pointer-relocation tests across
eight native combinations. Targeted sanitizer checks passed.

| Application | Tested acceptance / remaining boundary |
| --- | --- |
| VTL-2 | Source and reviewed COM console/script execution agree, both targets/all emitters; ORG 0800h retained |
| WASH15 | Twelve CP/M-86 reference scenarios. Unpatched copy, replace and 513-record transfers pass on all four emitters. DOS and directory bounds still need work |
| DISK7 | Five ES reads inferred. CP/M-86 browsing, copy and free space match the reference, including 2 KiB startup. Broader allocation and 3.x remain open |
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
| BDOS dispatch | Shared CP/M-86 bodies retain native fallback. Mixed services use one flag save per chain. Eligible adjacent calls share one ES save. |
| Application measurements | VTL-2 1699 bytes, WASH15 1826, DISK7 3836. Reductions of 44, 125 and 120 instruction bytes from the measured starting build. |
| Register, memory and PSW checks | Both translators pass the 32-state nested-call and overlapping-store test. On 96 operand probes both match every result byte. xlt88 matches 96 PSWs and XLT86 matches 51. |
| Stack and interrupt checks | Twelve SS/SP/IF cases passed. The manual XLT86 ports enable interrupts at startup. xlt88 keeps WASH disabled and preserves the incoming DISK7 state. |

Remaining limits include exhaustive program equivalence, proof of all shared
return destinations, actual interrupt delivery, DOS search metadata and FCB
semantics, and DISK7 allocation and CP/M 3.x port decisions.
