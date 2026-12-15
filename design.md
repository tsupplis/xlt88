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
| dialect/m80/mac/rmac: source_read | Borrow stream/path; expand into owned source_program_t |
| comread: com_read / com_analyze | Reviewed-map decoding / draft discovery; borrowed streams, owned source records |
| comhint | Bounded literal/register/stack hints; candidate discovery only, never native execution |
| symbols/state/layout | Shared names, EQU trees, source addresses and validated state |
| norm8080: emit_named_8080 | Borrow source/symbols; emit normalized CP/M ASM source |
| flow / farptr | Per-record successors and conservative ES read selection from backend result contracts |
| osrecog / flags / regions / fcb* | Owned conservative analysis plans; flags consumes flow; no application-name rules |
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
the five flags. A missing live bit proves replacement before use on every
successor. Direct calls require values read by the callee and those passed
through to the continuation. Summaries compose through eight nested calls,
conditional returns and direct tail branches. Each suffix tracks the number
of words needed above the saved return address, starting at zero at RET.
Walking backwards, POP adds a word and PUSH consumes one. Joins must agree,
calls must balance and each frame is limited to 32 words. PSW saves still
read every flag. Recursion, possible writes to the return address, SP changes,
XTHL and unresolved calls prevent this refinement.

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

The PSW lowering always performs the source stack transfer. A corrected
AH can feed an adjacent PUSH PSW directly if no flags remain live. It restores A
and flags only when needed. AND may borrow DL when E is dead. DAA may borrow
DX when both D and E are dead. The branch pass measures from the end of the
prospective short instruction, excludes removed transfers and repeats until
no more branches shrink. Fixed DB items and scalar DW items count toward
distance. Variable layout, DW strings and ambiguous labels block shortening.

The CP/M-86 backend marks ES saves for services that ignore incoming ES.
The target pass can keep the original save on the stack across register
argument moves. Labels, memory accesses, SP or ES use and control transfers
stop the pass. Functions 27 and 31 still return their native ES:BX.

Review implicit page alignment, low-byte pointer arithmetic, numeric/code
pointers, inline return-address data, self-modification, SS:SP/DI/EI, native
OS structures, BIOS/ROM/I/O and heap/stack growth. Unaligned x86 words alone
need no padding. Manual ports must state assumptions, changes and tested paths.
Compare transcripts/files, not exact assembly; preserve originals/references.
Do not turn reference patches into program-name translation rules.

Use 8.3 filenames, lowercase underscore names and `_t` typedef suffixes.
Keep ownership/interfaces explicit. Comment ABI, flags and non-obvious proofs.
OS semantics belong in backends; assembler syntax belongs in emitters.
