# Translation difference audit

Identical normalized inputs, fresh XLT86 1.1, current xlt88, ASM86 1.1N2.
Text was compared after accounting for symbol names, numeric spelling, EQU
address aliases and separate data directives. Instruction bytes come from
listings, cross-checked against H86. This is not exhaustive equivalence proof.

| Program | XLT86 instruction bytes | xlt88 | Difference |
| --- | ---: | ---: | ---: |
| VTL-2 | 1626 | 1610 | -16 |
| WASH15, XLT86 explicit port | 1672 | 1691 | +19 |
| DISK7, XLT86 explicit port | 3440 | 3597 | +157 |

Raw XLT86 DISK7 is 3429 bytes. The xlt88 measurement includes the five
automatic ES prefixes. Reference inputs remain unchanged. The reports
include instruction-family byte accounting, not just mnemonic counts.

### Optional size optimization

Same prepared ASM80 input and flat CP/M-86 ASM86 toolchain as above.

| Application | Default | `--opt-size` | XLT86 | Size option minus XLT86 |
| --- | ---: | ---: | ---: | ---: |
| VTL-2 | 1610 | 1588 | 1626 | -38 |
| WASH15 | 1691 | 1644 | 1672 | -28 |
| DISK7 | 3597 | 3489 | 3440 | +49 |
| Total | 6898 | 6721 | 6738 | -17 |

The three applications save 177 instruction bytes in total. VTL-2 still
loads 1936 bytes because of ORG padding. WASH15 loads 3584 bytes and
DISK7 loads 4992. The separate TST8080 diagnostic uses 2075 instruction
bytes with the option, 243 more than the patched XLT86 result. The
[extra calls](design.md#size-optimization) require one more stack word.
Application execution speed remains unmeasured.

### Execution probes

[Three loops](tests/speed.py) use identical ASM80 inputs, fresh translations
and the same flat ASM86 build. PCE runs each image in the 8088 monitor from
reset through checked output and termination. Values are monitor clock
budgets rounded up to 16 ticks. Two runs agreed.

| Loop | XLT86 | xlt88 default |
| --- | ---: | ---: |
| 1,000 word decrements | 34,512 | 34,528 |
| 200 register copy chains with sums | 9,712 | 9,328 |
| 200 word additions | 6,928 | 6,944 |

The copy loop used 9,728 ticks before transitive copy elimination. The
other two differences are one measurement interval. These results cover
the emulator and test harness only.

### Flag-heavy diagnostic

On identical normalized TST8080 input, CP/M-86 ASM86 instruction bytes
fell from 2566 to 2206 and then to 2116 with shared transfers and shorter DAA.
Zero loads and additions bring the total to 2109. Seventy-three calls share one auxiliary-carry
correction, saving 72 × 5 bytes. Normal calls still enter after the
correction. Conditional calls qualify only when their skipped path can
discard AC. Sharing the AC correction alone left the three applications unchanged.

The XLT86 output with a manual stack-segment fix uses 1832 instruction
bytes. Combining adjacent byte loads and extending flag sharing bring
xlt88 to 2094 instruction bytes and reduce its loaded span from 2240 to
2224 bytes. The remaining difference is 262 bytes (14.3%). VTL-2,
WASH15 and DISK7 retain the sizes above. The unmodified
XLT86 output failed the stack test. The xlt88 diagnostic ran successfully
on both targets with all four emitters.

## Controlled before and after measurements

All xlt88 builds used the same prepared ASM80 bytes and ASM86 toolchain.
Columns show instruction bytes after each pass. The mixed-service change
does not affect these three shared-body dispatchers.

| Program | Starting build | First pass | Shared returns | Inline data branches | Loop returns | OR/XOR fix | Words and flags | Loops and transfers | Deferred AC and flag reuse | PSW transfers | ES and word sequences | Shared transfers | Zero pairs | Shared branch AC | OS calls and exits | Shared arguments | Total saved | Loaded span before → after |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| VTL-2 | 1743 | 1731 | 1731 | 1731 | 1731 | 1737 | 1699 | 1690 | 1665 | 1660 | 1642 | 1624 | 1620 | 1620 | 1610 | 1610 | 133 | 1936 → 1936 |
| WASH15 | 1951 | 1945 | 1895 | 1854 | 1844 | 1846 | 1826 | 1815 | 1806 | 1806 | 1798 | 1766 | 1765 | 1765 | 1708 | 1691 | 260 | 3888 → 3632 |
| DISK7 | 3956 | 3941 | 3941 | 3871 | 3856 | 3860 | 3836 | 3819 | 3763 | 3750 | 3733 | 3677 | 3665 | 3654 | 3605 | 3597 | 359 | 5456 → 5088 |

Sharing fixed arguments at a separate routine entry saves another 17 bytes
in WASH15 and six in DISK7, with no change to stack depth. The last
column of instruction counts also includes two bytes saved in DISK7
by removing a repeated `MOV CL,0`.

Recognizing exits and flag use across native calls, together with sharing
the service and register restores in DISK7's TYPECHR and LOUT, saves 116
instruction bytes across these three programs. WASH15 and DISK7 load 64
and 48 fewer bytes respectively. TST8080 stays at 2094 instruction bytes.

Forward branches can enter the same auxiliary-carry correction as calls.
Ordinary transfers still enter after the correction. A conditional branch
qualifies only if its fall-through discards AC. DISK7 shares corrections
at COPY3 and CKERR, saving ten bytes. A shorter jump saves one more byte.

Sharing nearby returns and jump destinations saves 18, 32 and 56 bytes
respectively. A jump via another jump adds a taken branch. VTL-2 has
135 bytes of ORG padding against XLT86's 129. Both load spans are 1936 bytes.

Zero loads into BC, DE or HL can use XOR when all flags are dead.
LXI H,0 followed by DAD B, D or SP copies the operand and clears carry
if needed. DISK7 saves eight bytes on its initial stack address copy.
The three application load spans stay unchanged in this pass.
TST8080 drops from 2256 to 2240 loaded bytes.

The ES and word pass saves 43 instruction bytes. Five operations between
exchanges and ten direct loads into DE eliminate 40 bytes of XCHG. Two
DISK7 BDOS tail jumps share one native service and return, removing five
bytes of PUSH ES, INT, POP ES and RET at the cost of a two-byte jump.
This reduces static code size. Both paths still preserve ES at runtime.
DISK7's loaded span drops by 16 bytes. VTL's fixed ORG and WASH's paragraph
rounding absorb the other savings.

PSW transfers save 18 instruction bytes. VTL shares two five-byte restore
and return sequences with an earlier one. One short jump and one near jump
cost five bytes together, saving five. DISK shares two eight-byte sequences
that also restore HL, DE and BC, saving eleven bytes. A direct copy from AH
saves two more. DISK's loaded span drops by 16 bytes. VTL gains five bytes
of ORG padding. WASH has no PSW transfers. None of these three inputs uses
the carry-only restore.

Deferring AC correction and reusing native flags saves 90 instruction
bytes across these programs. Sharing the correction on return paths
reduces XOR AH,16 sites from 91 to 66. The listings show 75 fewer XOR
bytes, 64 fewer LAHF/SAHF bytes and 25 fewer RET bytes. Jumps add 74
bytes. These jumps can add work on a return path, while moving a
correction past a loop branch can avoid work on each iteration. No
execution time improvement is inferred. Loaded spans drop by 16 bytes
in WASH and 48 in DISK. VTL's fixed ORG absorbs its 25 saved bytes.

The loop and transfer pass saves 37 instruction bytes. Fifteen DS byte
loads use LODSB, saving one byte each. Two BC countdowns save five bytes
each. WASH's literal prefill loop saves one byte after widening B to CX.
Five direct loads and three direct stores save 11 more bytes. The general
copy elimination rules gave no additional savings on these inputs. WASH
and DISK each drop one 16-byte paragraph. VTL's fixed ORG absorbs the
nine saved bytes. These measurements come from assembled output. The
`--opt-report` sum includes earlier optimizations and local estimates.

The preceding word and flag pass saved 82 instruction bytes. Twelve
paired register copies save 24 bytes. Two SUB/SBB sequences save 20.
Four comparison routines share AC correction and a return, saving 24.
Direct register tests save eight more bytes. Each application shares one
ES save across a pair of CP/M-86 calls, saving six bytes in total.
Compared with the preceding build, the loaded spans fall by 16 bytes
in WASH and 32 in DISK. VTL's fixed ORG absorbs its 38-byte saving.

With AF initially set, PCE preserved it after native OR and XOR while
emu2 cleared it. The 8080 model requires AC clear. Where AC is live,
ORA A becomes CMP AL,0 and XRA A becomes SUB AL,AL at the same size.
Other operands need a two-byte CMP AL,0 after the operation. Three such
sites in VTL, one in WASH and two in DISK add 6, 2 and 4 bytes respectively.
Only DISK crosses a paragraph boundary, increasing its load span by 16 bytes.

The inline data pass removed 13 conditional jump expansions and shortened two
unconditional jumps in WASH. DISK7 removed 22 expansions and shortened four
unconditional jumps. Only fixed DB items and scalar DW items qualify. The
test-only WASH allocation guard lengthens a back edge beyond rel8 range,
so that fixture expands the branch after inserting its extra code.
The fixture computes the final sector count directly and replaces the
original decrement and zero test together, including the fused LOOP form.

The previous DISK7 table included five ES prefixes but omitted the 19 extra
bytes for guarded service 2/5 dispatch. Listing comparison with the earlier
3932-byte build isolates those two changes. The measured starting build
already contained both. No selector guard or segment override was dropped.

The branch pass uses the signed rel8 limits of −128 and +127, including
the two-byte branch on backward paths and excluding the deleted JMP on
forward folds. Tests check the encoded boundary displacements on all eight
target/emitter combinations, out-of-range forms and cascaded shortening.

## VTL-2: classification

The audit follows each of the 28 source sites requiring AC correction until the first
flag read, overwrite, return or unresolved call on each path. A site with
several outcomes is counted once, giving PSW saves priority over BDOS and
BDOS priority over returns. The two comparisons in cphd now share one
correction, as do the two in cpbd. Sharing the correction across return
paths further reduces the emitted inversions from 26 to 19.

| First observation or analysis boundary | Sites | Classification |
| --- | ---: | --- |
| Reachable PUSH PSW (some paths also return) | 12 | The saved flag byte may be read |
| Return only | 13 | Caller and return-address constraints are listed below |
| Unresolved BDOS call (possibly also a return) | 3 | A service contract is needed |

In particular, strng can return immediately at RZ or enter outch, which
saves PSW. The previous 11/14/3 split undercounted PSW paths. Normalized
ASM80 lines 274, 508, 560, 577, 622, 722, 831, 838, 861, 863, 915 and 1020
can reach PUSH PSW. Lines 711, 1001 and 1054 reach BDOS. The remaining
13 sites retain their corrections for the following reasons.

| Normalized lines | Routine | Where the proof stops |
| --- | --- | --- |
| 158, 162 | cphd | lxhn falls through here. Its caller at 115 can reach PUSH PSW in convp through exec and var2. |
| 244, 253 | fnd2, nxtuu | find stores to number before both returns. Its callers test carry, but the saved return address is unproven. |
| 314, 318 | cpbd | Both direct callers test Z. The additional fall-through from evil includes indirect stores. |
| 491 | contC | The non-restart path stores to pushed before RET. |
| 533 | term | The path to the addition return crosses getval and a store to evalptr. |
| 553 | hsubb | The subtraction shares term's fall-through and conditional returns from the relational operators. |
| 781, 784 | tstn | The callers at 794 and 809 can return flags again through cvbin. The cvtln entry includes inln. |
| 1059 | scrini | The return follows a BDOS call and possible stores to scriptflg and skipok. |
| 1084 | scrcpy | STAX D writes through a pointer and two more stores precede RET. |

These are conservative reasons for retention. They do not prove that
every caller observes auxiliary carry.

The complete net instruction-byte difference can be accounted for as follows:

| Instruction family | xlt88 minus XLT86 bytes |
| --- | ---: |
| LAHF/SAHF | +8 |
| XOR (including 19 auxiliary-carry inversions) | +61 |
| AND/OR | +4 |
| PUSH/POP | +12 |
| XCHG | -24 |
| ADD/shift | +4 |
| MOV | -100 |
| Other, net | +29 |
| Total | -6 |

These are families, not independent semantic causes. For example, AND's
8080 auxiliary-carry handling contributes to several rows. ASM86 inserts 68
CS overrides in XLT86's VTL memory accesses; xlt88 uses DS under the shared
segment model. VTL saves 16 bytes of register copies and four bytes of
MOV memory accesses. The three new LODSB bytes appear in the other group.
Both load spans remain 1936 bytes because the fixed ORG absorbs the difference.

Byte-register liveness removes four accumulator-restoring XCHGs and
one SAHF in VTL. PUSH PSW still writes the complete word. POP PSW still
consumes it and restores every observable part. When only carry is live,
SHR AL,1 extracts bit zero without XCHG or SAHF. Other live flags still
require the saved flag byte in AH for SAHF.
The SUI/PUSH PSW results appear in the execution probes below.

One proven redundancy was removed generically: SAHF; word INC/DEC; SAHF can
omit the first SAHF. The step does not read the restored flags or change AH;
the last SAHF restores the same bits, and OF is unaffected by either SAHF.
Moves preserving AH and flags can intervene. Labels, AH/AX changes and
unknown instructions stop this optimization. The initial adjacent form
saved one byte in VTL's nxtuu path.

## WASH15 and DISK7: additional differences

| Pattern | WASH15 | DISK7 | Interpretation |
| --- | ---: | ---: | --- |
| Auxiliary-carry inversions | 11 | 34 | Same conservative flag strategy as VTL |
| Static PUSH ES sites | 27 | 36 | Native-call preservation, including adapter/dispatch code |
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
| WASH startup | SS = DS, SP = 0E2Eh, IF set | SS = DS, SP = 0F50h, IF clear |
| DISK startup | SS = DS, SP = 1400h, IF set | SS = DS, SP = 15C9h, IF preserved |
| DISK reset | SS unchanged, SP = 1400h, IF preserved | SS = DS, SP = 15C9h, IF preserved |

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

## Caller-aware register and flag analysis

The translator propagates each caller's live registers and flags
forward through the callee and unions requirements at shared returns. The
backward liveness pass and the forward requirements converge together.
Conditional returns preserve their tested flag and skipped path. Startup,
layout barriers, uncertain stack changes and potential return-address
stores retain all flags. Balanced PUSH and POP can cross a branch if every
returning path agrees on stack depth. The analysis permits 32 saved words
per frame and eight nested calls.

WASH has seven calls to SDEHL, five to UPCASE and three to CHKLEGL. SDEHL
returns no required flags. The union for each character routine is carry.
Removing nine AC inversions and one constant AC repair saved 50 bytes.
The callers also discard A after SDEHL, allowing a three-byte body
(`SUB BX,DX` and `RET`) in place of the previous 13 bytes. Extracted CMD code
passed 49 subtraction pairs and all 256 byte inputs to each character routine
in both builds.

DISK7 has 19 DW command entries. Each exact destination keeps all flags
even when it also has direct callers. XTHL remains a stack barrier.
Unknown jumps or arithmetic on exposed code addresses disable the
refinement. The loop analysis propagates caller requirements around back
edges before deciding which flags can be omitted. WASH's CMPSTR caller
needs carry, DISK7's GOTOCMP caller needs Z and SHIFTLP's caller replaces
the flags. Removing two, two and one corrections respectively saves another
10 WASH bytes and 15 DISK7 bytes. VTL's instruction count is unchanged.

## Remaining byte differences

The application reports check each instruction against CMD bytes and list
every operation separately. The following groups account for the complete
net difference. Each cell gives xlt88 bytes minus XLT86 bytes.

| Group | VTL | WASH | DISK |
| --- | ---: | ---: | ---: |
| AC inversion XOR | +57 | +33 | +102 |
| LAHF and SAHF | +8 | 0 | +18 |
| ES saves and restores | +10 | +54 | +72 |
| Remaining stack operations | +2 | +16 | +16 |
| MOV including segment prefixes | -100 | 0 | -14 |
| LODSB | +3 | +5 | +7 |
| LOOP | 0 | +4 | +2 |
| DEC | 0 | -3 | -1 |
| XCHG | -24 | -10 | -21 |
| Conditional and unconditional jumps | +18 | -16 | +13 |
| CALL and INT | 0 | +13 | +15 |
| CLI, STI and CLC | 0 | -1 | -1 |
| ADD, SHL, SHR, RCL and RCR | +4 | -9 | -9 |
| CMP, AND and OR | +32 | +14 | +32 |
| SUB and SBB | +4 | +4 | +8 |
| RET | -24 | -7 | -23 |
| XOR excluding AC inversions | +4 | -4 | -2 |
| Total | -6 | +93 | +214 |

VTL, WASH and DISK save 16, 10 and 16 register-copy bytes respectively.
WASH has 18 extra immediate-load bytes and eight fewer MOV memory bytes.
DISK has 15 extra immediate-load bytes, 11 fewer MOV memory bytes and two fewer
prefixes. Adapter code contributes to several groups. DAD can omit the
SHR/RCL carry transfer when only the new carry is live. Matching byte
counts alone cannot establish equal side effects or justify deleting code.
