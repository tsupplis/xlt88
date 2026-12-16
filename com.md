# 8080 COM discovery and reviewed translation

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
A known BC or DE offset of 0..255 added to an HL pointer by DAD can
identify the base for relocation. The adjusted address cannot establish
an exact jump destination or string start. Byte arithmetic and overwrites
invalidate provenance. Searches are bounded,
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
