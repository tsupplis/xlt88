# Translation difference audit

Identical normalized inputs, fresh XLT86 1.1, current xlt88, ASM86 1.1N2.
Text was compared after accounting for symbol names, numeric spelling, EQU
address aliases and separate data directives. Instruction bytes come from
listings, cross-checked against H86. This is not exhaustive equivalence proof.

| Program | XLT86 instruction bytes | xlt88 | Difference |
| --- | ---: | ---: | ---: |
| VTL-2 | 1626 | 1731 | +105 |
| WASH15, XLT86 explicit port | 1672 | 1945 | +273 |
| DISK7, XLT86 explicit port | 3440 | 3941 | +501 |

Raw XLT86 DISK7 is 3429 bytes. The xlt88 measurement includes the five
automatic ES prefixes. Reference inputs remain unchanged. The reports
include instruction-family byte accounting, not just mnemonic counts.

## Controlled before and after measurements

Both xlt88 builds used the same prepared ASM80 bytes and ASM86 toolchain.
Columns show instruction bytes after each pass. The mixed-service change
does not affect these three shared-body dispatchers.

| Program | Starting build | Register and PSW changes | Nested calls | Short branches | Saved | Loaded span before → after |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| VTL-2 | 1743 | 1734 | 1734 | 1731 | 12 | 1936 → 1936 |
| WASH15 | 1951 | 1951 | 1951 | 1945 | 6 | 3888 → 3888 |
| DISK7 | 3956 | 3950 | 3950 | 3941 | 15 | 5456 → 5440 |

The previous DISK7 table included five ES prefixes but omitted the 19 extra
bytes for guarded service 2/5 dispatch. Listing comparison with the earlier
3932-byte build isolates those two changes. The measured starting build
already contained both. No selector guard or segment override was dropped.

The branch pass uses the signed rel8 limits of −128 and +127, including
the two-byte branch on backward paths and excluding the deleted JMP on
forward folds. Tests check the encoded boundary displacements on all eight
target/emitter combinations, out-of-range forms and cascaded shortening.

## VTL-2: classification

The 28 auxiliary-carry inversions follow these source control-flow paths:

| First observation or analysis boundary | Sites | Classification |
| --- | ---: | --- |
| Reachable PUSH PSW (some paths also return) | 11 | Flag value is materialized; retain pending proof that saved bits are unobserved |
| Return only | 14 | Conservative; caller-sensitive proof required before removal |
| Unresolved BDOS call (possibly also a return) | 3 | Conservative; needs a service contract |

Examples of PSW paths: evil, eval3, var1, inln2/inln6, mult2/div3 and scrnlf.
Return boundaries include cphd, cpbd, hsubb, tstn and scrcpy. A return is not
proof that auxiliary carry is used. Conversely, matching a console transcript
is not proof that it is dead. Unknown calls are not silently treated as kills.

The complete net instruction-byte difference can be accounted for as follows:

| Instruction family | xlt88 minus XLT86 bytes |
| --- | ---: |
| LAHF/SAHF | +32 |
| XOR (28 auxiliary-carry inversions) | +84 |
| AND/OR | +26 |
| PUSH/POP | +16 |
| XCHG | -2 |
| ADD/SHL | +4 |
| MOV | -52 |
| Other, net | -3 |
| Total | +105 |

These are families, not independent semantic causes. For example, AND's
8080 auxiliary-carry handling contributes to several rows. ASM86 inserts 68
CS overrides in XLT86's VTL memory accesses; xlt88 uses DS under the shared
segment model. Those 68 bytes saved offset additional MOV instructions.
Both load spans remain 1936 bytes: extra code consumes fixed-ORG padding.

Byte-register liveness removes four accumulator-restoring XCHGs and
one SAHF in VTL. PUSH PSW still writes the complete word. POP PSW still
consumes it and restores every observable part. In particular, if only
flags are live, XCHG must still put the saved flag byte in AH for SAHF.
The observed SUI/PUSH PSW mismatch is documented in README.

One proven redundancy was removed generically: SAHF; word INC/DEC; SAHF can
omit the first SAHF. The step does not read the restored flags or change AH;
the last SAHF restores the same bits, and OF is unaffected by either SAHF.
Labels, AH/AX changes and other instructions stop this optimization. It saves
one additional byte in VTL's nxtuu path; WASH and DISK are unchanged.

## WASH15 and DISK7: additional differences

| Pattern | WASH15 | DISK7 | Interpretation |
| --- | ---: | ---: | --- |
| Auxiliary-carry inversions | 25 | 56 | Same conservative flag strategy as VTL; not all proved necessary |
| Static PUSH ES sites | 28 | 38 | Native-call preservation, including adapter/dispatch code |
| Reset block instruction bytes | 61 | 61 | XLT86 uses MOV CL,13; INT 224 (4 bytes); xlt88 additionally selects drive, scans and restores DMA |
| Reset data/reserved bytes added | 15/149 | 15/149 | OS semantics, not instruction optimizer overhead |
| Extra near-JMP bytes before dispatch sharing | 51 | 81 | Branch expansion/dispatch; investigate ranges before changing |

WASH's dynamic output selection now has a 25-byte flag-preserving dispatcher
for services 2/5/4 plus fallback, reduced from 44 bytes; XLT86 emits one 2-byte
interrupt. The backend declares equivalent native lowerings. Proven sets use
one body directly; guarded sets retain every comparison and unmatched native
fallback. Flags are restored on both matched and unmatched paths. Reset,
direct I/O, far pointers and unsupported services are excluded. WASH saves
19 code bytes and 16 loaded bytes (3904 to 3888). The WASH sizing guard
subsequently added five instruction bytes without changing the loaded span.
Mixed-service dispatch now keeps one saved flag image across comparisons
and restores it on each selected arm or fallback. A 2/6/9 test eliminates
one PUSHF and one POPF on each target and runs all three choices.
DISK's function-6 lowering also checks the CP/M-80
FEh output convention; native pass-through alone is not the same contract.

WASH PNAME accesses use address EQU aliases in xlt88; the XLT86 port uses DI
to avoid ASM86's code-label type rejection. The accesses remain byte-sized.
DISK needs five ES edits in XLT86. xlt88 infers all five from BDOS results.
The comparison does not resolve its CP/M 2.2/3.x allocation assumptions.

### Stack and interrupt state

The application tests extract the reviewed SS/SP instruction sequences
from the built CMD images using listing addresses. Each sequence runs with
SS initially different from DS and with IF initially clear and set. All
12 executions check the resulting SS, SP and IF before printing a result.

| Program and site | Ported XLT86 | xlt88 |
| --- | --- | --- |
| WASH startup | SS = DS, SP = 0E2Eh, IF set | SS = DS, SP = 0FE3h, IF clear |
| DISK startup | SS = DS, SP = 1400h, IF set | SS = DS, SP = 1699h, IF preserved |
| DISK reset | SS unchanged, SP = 1400h, IF preserved | SS = DS, SP = 1699h, IF preserved |

SP addresses follow each build's layout. The WASH port inserts STI after
the source DI. The DISK port adds CLI/STI at startup and assumes SS remains
correct at reset. xlt88 follows the source interrupt policy and reselects DS
as the stack segment on both DISK paths. Real interrupt delivery and timing
remain untested. These differences require an explicit port decision.

## Executed sequence classification

`tests/xltseq.py` compares native excerpts with spelling normalized to NASM,
separately from fresh source probes whose observation can change optimization.
Each passing native variant completes 128 states: all 32 source PSWs and
four word boundaries. Checks capture flags before comparisons and use byte
canaries around odd-address memory. Negative witnesses stop at first mismatch.

A separate identical-input test passes all 32 source flag combinations on
both fresh translations. It checks A/B/C/D/E/H/L, PSW restoration across
nested calls, SP balance and overlapping word stores at both address parities
with neighbours guarded. This covers one program and its observed state.

| Difference / location | Verdict and evidence |
| --- | --- |
| Short branch versus inverted condition + JMP | Equivalent in the tested branch/PSW states; existing branch matrix also passes |
| Repeated versus shared flag saves around word INC | Equivalent in all tested states |
| SHL versus ADD doubling inside saved PSW | Equivalent for tested results, both carry paths and restored PSW |
| Omitted A restore after PUSH PSW: mult1/div1/scrnlf | Valid in inspected contexts: mult1 restores before A use; div1 overwrites A in hsubb; scrnlf overwrites it with LDA |
| Same omitted restore with A immediately observed | Invalid as a general substitution; native witness fails. Fresh XLT86 source probe with A live passes, confirming context-sensitive selection |
| Omitted SAHF after POP PSW in term | Old flags are overwritten by CPI before observation; tested overwrite pattern is equivalent |
| SI versus DI byte access; direct odd word access | Tested values/widths and neighbour bytes preserved; no general permission to widen byte accesses |
| CS versus DS access | Equivalent under shared segments. Deliberately different segments read 22h versus 77h: explicit model assumption |
| Auxiliary-carry repairs | Six full-PSW witnesses below support xlt88; XLT86 differs. Whether every omitted repair affects application behavior remains separate |
| BDOS 13 adapter in WASH/DISK | Fresh XLT86 probe fails reset-to-A; xlt88 passes. Existing reset suite also verifies DMA, dollar-file result and file preservation |
| BDOS 6 FEh adaptation in DISK | Fresh XLT86 emits no FEh character; xlt88 emits FEh under the emulator |
| WASH PNAME addressing | Both patched DI access and xlt88 EQU access are byte-sized; selected memory-width tests and WASH scenarios pass |
| DISK five ES reads | Automatic in xlt88. The four DPB reads and allocation-vector loop match reference tests |
| WASH STI/manual stack edits | Observable port change, not equivalent to source DI. Hardware interrupt behavior remains unverified |

Fresh source witnesses (hex A/PSW; expected from the existing 8080 model):

| Operation / inputs | Expected = xlt88 | XLT86 |
| --- | --- | --- |
| SUI 1, A=10, carry=0 | 0F/06 | 0F/16 |
| CPI 1, A=10, carry=0 | 10/06 | 10/16 |
| SBB B, A=10, B=01, carry=1 | 0E/02 | 0E/12 |
| DCR A, A=10, carry=0 | 0F/06 | 0F/16 |
| ANA A, A=08 | 08/12 | 08/02 |
| ANI 7F, A=00 | 00/56 | 00/46 |

These invalidate full-PSW equivalence for those XLT86 source probes, not the
working application transcripts. OS observations use the configured emulator;
device behavior and real interrupt delivery remain outside that evidence.
No xlt88 defect was exposed by these checks. This classifies selected differing
patterns, not every possible application execution or register substitution.

## Operand comparison

`python3 tests/xltseq.py --operands` runs the 95 operation/form groups
from the CPU suite plus DAA. Each input uses A=98h, operand=01h (98h when
aliased to A) and initial PSW=03h. Unary operations start with byte 98h.
The test captures the result and PSW immediately, before comparing either.
It uses one vector per form and keeps initial AF clear for the emulator's
rotate limitation. The separate CPU regression includes both AF states.

| Operations | Forms | XLT86 result and PSW matches | xlt88 result and PSW matches |
| --- | ---: | ---: | ---: |
| ADD, ADC, ORA, XRA | 36 | 36 | 36 |
| SUB, SBB, CMP, ANA | 36 | 0 | 36 |
| INR | 8 | 8 | 8 |
| DCR | 8 | 0 | 8 |
| RLC, RRC, RAL, RAR, STC, CMC, DAA | 7 | 7 | 7 |
| CMA | 1 | 0 | 1 |
| Total | 96 | 51 | 96 |

Both translators matched the model's result byte on every vector. Only the
auxiliary-carry bit differed for 44 XLT86 forms. CMA produced 67h in both
translations, with PSW 02h in XLT86 and the expected 03h in xlt88. These
observations are specific to fresh translations and the tested inputs.

## Caller-aware flag analysis

Following only named calls would be unsound: cpbd has two explicit callers
that use Z, but also receives fall-through from the preceding expression
routine. Likewise cphd is entered through lxhn. tstn can return flags through
cvtln/cvbin's conditional returns. PSW saves may transport flag bits on the
stack rather than inspect them immediately. None of these are special-case
optimization permissions; no return-flag corrections were removed.

A general extension needs control-flow entry/return ownership, including
fall-through and tail transfers, plus conservative treatment of escaped code
addresses and altered return stacks. flow.c now supplies the graph consumed
by flag analysis: fall-through crosses labels, direct targets and call
continuations are distinct, and conditional returns retain their skipped path.
Indirect targets, ambiguous/data labels and return destinations stay unknown.
The call-site analysis combines register and flag reads with the values
passed through to that caller's continuation. It handles conditional calls,
conditional returns and direct tail branches through up to eight nested calls.
Recursion, explicit stack changes, memory writes and unresolved paths keep
the conservative result. Shared callee code keeps its return obligations.

The regression includes a caller that discards flags and another that observes
PSW through the same routine. A focused leaf case previously shrank from 40 to
35 instruction bytes. The nested extension saves no additional application
bytes in these three listings. General removal of corrections at shared
returns still needs proof of all entries and return destinations.
