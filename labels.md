# Label / EQU state — CLOSED naming contract

```sh
./xlt88 --state-out=names.sym source.asm output.asm
# Edit preferred_name only.
./xlt88 --state-in=names.sym --state-out=names.sym source.asm output.asm
./xlt88 --state-in=names.sym --emit=asm80 source.asm review.asm
```

Version 2 JSON records original/preferred names, source-scoped IDs, definition
lines, EQU expressions/values and known source addresses. Version 1 imports.
Generated addresses remain null. Only preferred_name is editable; keep symbol
order and all metadata unchanged. Semantic changes belong in source.
Names use letters/digits/underscores, begin with letter/underscore and have
at least two characters. Registers/operators and case-insensitive duplicates
reject. Renaming covers END entry operands and preserves registers and literals.

Numeric and expression transfers bind to the original instruction before
native expansion. A unique numeric label keeps its preferred name. Ambiguous
numeric labels, undefined targets and offsets inside instructions or data
are diagnosed. Named targets also require an instruction, which may follow
label aliases, comments and constants. Use explicit names to resolve aliases.
When an ALIGN immediately before code takes no space in the source, native
padding precedes the instruction's labels. Direct branches and pointers then
use the same aligned address. External monitor calls still need a port.

IDs are stable only for unchanged parsed source. Choose one name input.

| Option | Matching rule |
| --- | --- |
| `--state-in=names.sym` | Exact state and source fingerprint, including COM-derived labels |
| `--state-rebind=names.sym` | Version 2 and text input. Each original name and kind must still exist. Order, definition lines and label addresses can change. New symbols keep their own names. EQU expressions and evaluated values must match. |
| `--asm-map=asm.sym` | Whitespace-separated pairs of four hex digits and a name, such as `0100 BEGIN 011B MESSAGE`. Each address must match exactly one existing source label. Ctrl-Z ends input. |

Rebinding assumes that retained names still describe the same objects.
Renamed generated macro locals require a new export. Inspect the new
`--state-out` file after rebinding. Map import cannot create labels, change
code boundaries or overwrite the input map with a state export.

Malformed/stale state and unsafe path aliases reject before output replacement.
Source/map/output/state paths must differ; state input/output may coincide.
Each file is staged separately: a second replacement failure can leave new
assembly with old state. State/layout round trips, byte equivalence, collisions,
path protection and focused ASan/UBSan checks passed.
