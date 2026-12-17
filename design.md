# Architecture

Headers define implemented interfaces; no speculative replacement framework.

```mermaid
flowchart TD
    p["Text / annotated COM reader"] --> s["Owned 8080 source"]
    s --> r["Symbol reconciliation"]
    f["Name / EQU state"] <--> r
    r --> n["Normalized 8080 emitter"]
    r --> a["Layout, flag and OS analysis"]
    a --> t["CPU + selected OS lowering"]
    t --> o["Owned target events"]
    o --> e["Selected assembler emitter"]
```

Normalized assembly is optional output, not an internal text exchange. Source
is immutable and may be lowered independently for both OS targets.

| Module / entry | Contract |
| --- | --- |
| dialect/m80/mac/rmac/z80: source_read | Borrow stream/path and build owned source records. Zilog instructions retain original source widths through layout. |
| z80emit | Lower native Z80 extensions to target events. PF carries P/V and AF carries H. The private DS bank holds IX, IY, alternate pairs, N and scratch space. |
| comread: com_read / com_analyze | Reviewed-map decoding / draft discovery; borrowed streams, owned source records |
| sccz80 | Match the CP/M console startup by decoded instruction boundaries and linked operands. Adapt only a reviewed image on explicit request. |
| comhint | Bounded literal/register/stack hints; candidate discovery only, never native execution |
| symbols/state/layout | Shared names, EQU trees, source addresses and validated state |
| norm8080: emit_named_8080 | Borrow source/symbols; emit normalized CP/M ASM source |
| flow / farptr | Per-record successors and conservative ES read selection from backend result contracts |
| osrecog / flags / regions / fcb* | Owned conservative analysis plans; flags consumes flow; no application-name rules |
| compact / inldata | Check segment references, recognize inline messages and indirect transfers, plan code/data order and bound each emitted group |
| trans: lower_named | Borrow source/symbols/backend; build owned target_program_t |
| cpm86/msdos/reset/conbuf | Native service ABI and stack/buffer adapters |
| target/shrink | Copy events/expressions, prove branch bounds, replay via target_write |
| nasm/asm86/masm/drasm86/asmfmt | Syntax, aliases, directives and expression rendering |
| xlt88 | Select dependencies, own streams, protect input paths and stage outputs |

source_record_t retains statement text, diagnostic, ordinal and physical
file/line. statement_t still has textual opcode/operand fields. expr_t is an
owned typed tree with symbol IDs. output_t/operand_t have typed categories,
owned expressions and some textual register/memory spellings. Source addresses
and generated addresses are distinct; unknown addresses stay explicit.

MASM 3 can exhaust symbol memory on large Z80 listings. For the private
P/V join, asmfmt checks the short jump, its intervening three-byte
`AND AH,251` and the matching local definitions before emitting
`JMP SHORT $+5`. This keeps the original encoding and saves one symbol
per match. Long branches and different event sequences retain their labels.

Initialize owned results to zero; destroy partial results on failure. Target
construction copies borrowed events, so rendering works after source destruction.
Emitter callback data is borrowed only during the call. Readers/builders use
nonzero success; lowering uses zero success. Stream owners check write/close
errors. Each output replacement is atomic, not the assembly/state pair together.
backend_t and emitter_t inject callbacks/context; no global mutable pipeline state.

## Maintenance and port boundaries

Internal cleanup may classify operands once, replace duplicate string parsing
or structure memory width/segment/base/displacement where useful. Remove the
old path when replacing it. Completion is unchanged behavior/ownership and
passing existing relevant tests; no new framework or test harness is needed.
This is maintenance, not an open functional milestone.

Native lowering borrows a source view with per-record transfer bindings.
Emission, selector propagation, flag analysis and FCB checks share those
destinations. An optional backend preparation hook emits program-specific
support once, such as private DOS directory search state.
Code labels referenced by DW items, including through EQU expressions,
can also be entered indirectly. At those labels the incoming service
selector and far-pointer provenance are unknown even with a direct predecessor.
Subsequent instructions can establish new facts. Computed offsets still
require review.
After an unconditional jump, comments and EQU definitions do not create an
independent path into the target. A zero-width ALIGN before an instruction
preserves register facts. Native code padding uses NOPs so sequential
execution can cross it safely. Data alignment retains its zero fill.
CP/M-86 record sizing loops can saturate the trial endpoint on carry when
comparing it against the decremented base-page limit. Recognition requires
a literal 128-byte step and checks the comparison routine, back edge and
entries. Other strides retain wrapping DAD arithmetic.
Fixed origins and known source boundaries are preserved; expansion overflow,
overlap and unknown reordered-region sizes fail. Flag analysis starts live;
unknown edges remain conservative. FCB storage/field proofs are bounded, not
whole-program alias analysis. Service selector policy is in [api.md](api.md).
flow.h distinguishes a call continuation from a resolved return destination.
Labels do not terminate fall-through; data, unknown syntax and indirect jumps
are barriers. Return destinations remain unknown until stack/entry ownership
is proved. flags.c tracks A, B, C, D, E, H and L independently alongside
the five flags. Under the default policy a missing live bit proves replacement before use on every
successor. Direct calls require values read by the callee and those passed
through to the continuation. Summaries compose through eight nested calls,
conditional returns and direct tail branches. Each suffix tracks the number
of words needed above the saved return address, starting at zero at RET.
Walking backwards, POP adds a word and PUSH consumes one. Joins must agree,
calls must balance and each frame is limited to 32 words. PSW saves still
read every flag. Recursion, possible writes to the return address, SP changes,
XTHL and unresolved calls prevent this refinement.

An OS exit at address zero consumes no source registers or flags. Conditional
exits retain the condition and the requirements of the continuing path.
Direct CP/M-86 services certified by the backend can pass flags through
to the continuation without inspecting them. Unknown selectors remain
conservative. Identical register pops, a full PSW restore and RET can share
the preceding native service body, including its ES save and restore.

For bound programs a forward pass unions caller register and flag requirements through
fall-through and tail branches. Back edges propagate actual requirements
until stable before the next backward liveness pass. Startup, layout barriers,
uncertain stack paths and exact scalar DW destinations retain all return
registers and flags. A location EQU also marks a possible entry. A known byte count over
contiguous data ending in DS 0 does not expose a computed code pointer.
Code-address arithmetic in expressions, external monitor transfers and
indirect jumps still disable return refinement for the program. Scalar DW
vectors assume dispatch to the listed address. Runtime modifications to
that address require separate review.

The translator combines paired byte copies and low/high ADD/ADC or SUB/SBB
sequences in BC, DE and HL. Word arithmetic preserves high-byte sign and
final carry. It requires dead Z, parity and auxiliary carry, and copies
the high result to A when needed. A pair comparison ending in RNZ and a
second comparison can use word CMP for equality, or for carry when the
high byte comes first. If A or other flags are required, both byte paths
join before a single auxiliary-carry correction. Interior entries, including
numeric branch targets, and directives prevent folding. Source comments
remain in order. These rewrites never widen memory operations.

Register-copy analysis intersects known byte equalities at control-flow
joins. Callee entries and records following layout barriers start empty,
since a directive such as DS 0 can fall through to a branch target.
A balanced call preserves facts only for
registers it passes through without reading. Unknown calls discard all facts,
and unbounded entries disable this analysis. Once a copy proves redundant,
call summaries and liveness account for the original destination surviving
the removed write. Dead register copies no longer keep their sources live.
Memory accesses remain observable. An LDA or STAX can bypass A only when
the next use cannot observe its value.

A BC decrement followed by a bytewise OR and JNZ can use the zero flag
from DEC CX if both successors discard A and the flags. A literal byte
counter can use CX when the loop has a single entry, its body leaves BC
alone and the exit discards the other byte and non-carry flags. A zero
byte count means 256 iterations. Only these marked decrements can become
LOOP, after the target pass proves rel8 reach. LDAX can use LODSB for DS
reads because SI is scratch after the load for either direction flag value.
Far reads keep the explicit ES override.

The CLI optionally supplies a borrowed optimization observer on the target
program. The builder copies each source ordinal into its target events,
so shortening decisions can be mapped back to the expanded source. Only
the CLI formats reports. The observer never selects a rewrite.

The [translation controls](README.md#translation-controls-and-listings)
are a separate, optional per-record plan. Directive scope follows expanded
source order, even when RMAC groups sections. The jump policy guards both
branch folding and LOOP formation. Return policy affects the taken edge
in both call summaries and backward analysis. `unused` is a caller promise
that permits dropping flag repairs even at an unknown return destination.
Conditional returns still require the tested flag and all values needed
on fall-through.

Block traces use the bound flow graph. Use and kill describe local analysis
effects. The live masks include call summaries and copy elimination.
Assembly listings read the staged output using event offsets recorded before
CRLF conversion. This preserves the emitter's spelling and line numbering.

After a byte subtraction, comparison or decrement, native AF can represent
the inverse of source AC along a single fall-through path. A conditional
jump can skip correction if AC is dead at the destination. A conditional
return can correct only on its taken arm if AC is dead on fall-through.
Compatible returns in one ORG region jump to a common correction and RET,
without an extra stack write. Forward calls and jumps can create a shared
correction before a routine with no fall-through. Backward transfers may
reuse that entry. Normal entries bypass it. DAA can test inverted AF directly.

Adjacent literal loads into the two halves of BC, DE or HL can become a
word load in either byte order. This and pair copies apply to Z80 source
when the second instruction has no independent entry. A zero load uses
XOR only with dead flags. On 8080, adding a just-cleared BC or DE to HL
leaves HL unchanged and clears carry. Z80 ADD retains its flag handling.

The target pass distinguishes a canonical AH image (fixed bits 1/3/5)
from one that also matches the current native flags. Word steps preserve
the saved image but invalidate the match until SAHF. A move that leaves
AH intact preserves both facts. Labels and unknown operations end the proof.

The PSW lowering always performs the source stack transfer. A corrected
AH can feed PUSH PSW directly. It restores A and flags only when needed.
In stack byte order, AH contains A and AL contains the flags. A following
register copy can read AH if it is the last use of A and a POP does not
need to restore flags. When only carry is live, shifting AL right once
restores bit zero to CF. These partial restores cannot serve as shared
returns. Within each ORG region, the first full POP PSW and RET can also
serve later returns with matching suffixes of up to three pair pops.
Interior entries stop matching. A jump leaves the stack layout unchanged.

A single-entry XCHG pair can cancel around DAD, LHLD, SHLD or LXI H.
The middle instruction operates on DX, with DAD sources remapped to match
the exchanged pairs. Location-dependent operands and the special memory
limit step stay separate. A load followed by just one XCHG can target DX
only when both bytes of HL are dead after the exchange. If non-carry flags
are live, DAD shifts the saved AH right, adds the words, then rotates the
new carry into bit zero of AH. SAHF restores all five flags last.

AND and DAA may borrow DL when E is dead. DAA combines the low and high
corrections before adding them to A. Short branches can reuse a nearby
RET or an earlier jump to the same destination. The latter saves space
at the cost of another taken branch. The branch pass measures from the end of the
prospective short instruction, excludes removed transfers and repeats until
no more branches shrink. Fixed DB items and scalar DW items count toward
distance. Variable layout, DW strings and ambiguous labels block shortening.

The CP/M-86 backend marks ES saves for services that ignore incoming ES.
The target pass can keep the original save on the stack across register
moves, arithmetic and flag operations. Labels, memory accesses, stack or
ES use and control transfers stop the pass. Functions 27 and 31 still
return their native ES:BX. Within one ORG region, direct JMP 5 sites can
share a native service and RET if the backend certifies identical bodies.
Guarded dispatch and straight-line CALL 5 chains keep their local bodies.

Review implicit page alignment, low-byte pointer arithmetic, numeric/code
pointers, inline return-address data, self-modification, SS:SP/DI/EI, native
OS structures, BIOS/ROM/I/O and heap/stack growth. Unaligned x86 words alone
need no padding. Manual ports must state assumptions, changes and tested paths.
Compare transcripts/files, not exact assembly; preserve originals/references.
Do not turn reference patches into program-name translation rules.

Use 8.3 filenames, lowercase underscore names and `_t` typedef suffixes.
Keep ownership/interfaces explicit. Comment ABI, flags and non-obvious proofs.
OS semantics belong in backends; assembler syntax belongs in emitters.

## Size optimization

The default flat pass can give a routine a second entry immediately
before its public label. Repeated callers that load the same immediate
or address call that entry. Other callers skip the load. A preceding
return or unconditional jump prevents fall-through. Memory operands,
location-dependent values and programs with fixed origins or alignment
are excluded. This transformation keeps the original stack depth.

`--opt-size` enables helper routines in flat native output. The shrink
pass counts complete flag corrections and marked ES saves around a single
interrupt. It shares profitable groups, including matching status tests.
The same pass can share a repeated register load before a direct call by
moving the load to an entry that jumps to the callee. Labels and layout
directives break a match. Branch shortening runs after helper placement.

Flat Z80 output normally expands register exchanges and word addition
inline. With `--opt-size`, two or more eligible uses of `EXX`, `EX AF,AF'`
or `ADD HL,rr` share a near helper per operation. The caller copies the
addend to SI before CALL so `ADD HL,SP` uses the original SP. `NOSIZE`
keeps affected sites inline. IX/IY additions remain inline.

Allow one extra writable stack word at every helper site. Keep live data
separate from the stack, including the space below SP. A shared direct
load can occur after the return address is pushed. Helpers add calls
and can move code relative to fixed origins. Check the assembly and use
the default for programs with a borrowed stack, fixed entry offsets or
timing constraints. `--opt-report` estimates savings before final layout.

## Flat image size

After optimization, xlt88 checks the flat image from 0100h through FFFFh
on both targets. It counts instructions, generated helpers, initialized
data, fixed reservations, alignment and ORG padding. If even the shortest
encodings exceed 65,280 bytes, translation stops before replacing the output.

Assembler choices and reservations involving relocated labels or `$` can
leave the final size uncertain. In that case xlt88 warns and keeps the
assembly available. Check the assembled span, including reserved storage.
Allow separately for stack growth and any memory the program uses at runtime.

## Compact memory model

`--model=compact` selects separate CP/M-86 CMD groups for text input
and ASM86 output. The default `--model=8080` retains flat layout.
The CP/M-86 backend supplies the group size limit. ASM86 starts CSEG at
0000h and DSEG at 0100h. GENCMD must run without the 8080 argument.

The reader retains explicit RMAC section identity across switches. Otherwise
the placement pass assigns instructions to CS and DB/DW/DS to DS. Standalone
labels and ALIGN follow the next object. EQU with $ observes the current
section. A stable partition preserves the order within each group. The
original 8080 addresses remain available for control flow and diagnostics.
ASM86 resolves the native offsets, including DW pointers and same-section
differences. Direct memory references require a data address or a base-page
constant. Control transfers require code or a recognized system entry.

After branch shortening, xlt88 sums conservative instruction sizes and
alignment padding. It evaluates reservations using previously placed data
labels. Unknown sizes and groups over 63,056 bytes are rejected. This
is a conservative toolchain limit. In local GENCMD 1.1N probes a 63,104-byte
data group produced a 256-byte file despite the larger header declaration.
The final DB 0 anchors the entire DSEG, including trailing reserved storage.
CSEG also gets an anchor when it ends in a reservation or alignment.
Without that byte GENCMD can omit the reservation.

### Address arithmetic and service storage

ASM86 evaluates low and high bytes of DS offsets (`AND 0FFh`, `SHR 8`
or division by 256) and page masks (`AND 0FF00h`) after placement.
An initial ORG 100h describes the input. A later forward ORG may position
data when execution cannot fall through. ORG and ALIGN require constants,
including any nested equates, so placement cannot change the value after
the translator has used it. The size pass checks the gap
against the actual data group, including service storage. Code origins
and explicit ASEG still require flat layout.

The CP/M-86 disk-reset adapter needs a writable FCB and search buffer.
Compact mode loads their DS offset explicitly. The backend emits one
buffer per reset site before user data, keeping the space after the
last user label available for application growth. Flat mode continues
to obtain the offset from CALL/POP.

### Inline messages and indirect transfers

The compact placement plan records matched sites by source ordinal.
The original records and 8080 flow bindings remain available to analysis.

* The inline reader must exchange HL with the return address, scan
  seven-bit bytes through HL, then exchange back and return. Every direct
  call must supply a DB sequence with a placement-independent terminator
  at the end. Output may use a direct BDOS character write or a recognized
  local wrapper that preserves HL and balances its register saves. The
  translated call passes the DS offset in SI. The reader saves BX on
  entry and restores it before RET. This uses one extra stack word and
  leaves the CS return address intact. Source labels still address the
  writable bytes, including text modified before printing.
* A recognized three-byte command loop reads one key and one DW code
  address per entry. Its zero-key sentinel, scan branches and code labels
  are checked before retaining XTHL/RET dispatch. PCHL also accepts an
  immediately preceding LXI H with a code label or LHLD from a named
  DW code pointer. Z80 JP (IX) and JP (IY) require the equivalent load
  into the same index register. With protected data present, compact mode
  rejects block transfers and block input because their writes may alias it.
  The translator collects those targets before checking
  for branches into the middle of a dispatcher or an inline reader.
* Both the original 8080 layout and the final data offsets are checked
  for stores to command keys, jump pointers and message terminators.
  The checks cover STA and SHLD and the first recognized write following
  LXI, including INX/DCX adjustments, XCHG and immediate stack pushes.
  Text edits must preserve the position of the first seven-bit zero.
* Review writes through aliases, computed pointers, other stack conventions
  and indirect entry points. The checks rely on static code and stable
  command tables. They do not prove arbitrary control flow or track every
  possible memory write. Unmatched return-address uses require a port.

`tests/compact.py` checks both CMD group descriptors, the actual file
length, data offsets, the base page and execution under emu2. Its large
fixture reads a high data label from a 71,056-byte combined image.
The application tests compare VTL-2 console and file execution, five
WASH15 transcripts, and four DISK7 transcripts plus a cross-drive copy.
`tests/allreset.py` checks drive selection, DMA, directory-search results
and file preservation in both CP/M-86 models.

## Reading reports and listings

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

In the listing, column two identifies the expanded record. A block row gives its
first and last records. Edges refer to record numbers. A call's `next` is
its continuation and `?` marks an unresolved local target. Live rows show
the analysis use and kill masks and the values needed before and after each
record. Assembly rows give the output line number in column three. Record
zero covers generated setup and footer lines. A fused instruction can
represent several source records.
