# Native API translation coverage

The source API is CP/M 2.2 BDOS. The targets are CP/M-86 1.1
(`INT E0h`) and IBM PC DOS 1.00 (`INT 21h`, plus `INT 20h` for exit).
The table records current translation and the work required for each call.
Native CP/M-86 lowering is CLOSED; behavioral exceptions remain below.

References

- [Microsoft MS-DOS Encyclopedia, system calls](https://www.pcjs.org/documents/books/mspl13/msdos/encyclopedia/section5/)
- [CP/M BDOS system calls](https://www.seasip.info/Cpm/bdos.html)
- Local CP/M-86 kernel, `cpm86-kernel/bdos.a86`, dispatch table `IXMAIN`
- Local IBM PC DOS 1.00 `IBMDOS.COM`, interrupt entry and dispatch table
- Local `pcdos11-hacking/dos.asm`, DOS 1.25-derived dispatch and service bodies.
  Use this for comparison and verify service availability against 1.00.

| BDOS decimal | Service | CP/M-86 1.1 lowering | PC DOS 1.00 lowering |
| --- | --- | --- | --- |
| 0 | Terminate | Implemented | Implemented via INT 20h |
| 1, 2, 9 | Console input, output, string | Implemented | Implemented |
| 3 | Reader input | Native lowering; all emitters assemble; device execution unverified | Native AH=03h; byte result copied to A/L; device execution unverified |
| 4, 5 | Punch/auxiliary and list output | Native lowering; all emitters assemble; device execution unverified | Native AH=04h/05h lowering; all emitters assemble; device execution unverified |
| 6 | Direct console I/O | Implemented; FF polls input, FE output uses function 2 | Implemented via AH=06h, result copied to A and L |
| 7, 8 | Get/set IOBYTE | Native calls; four emitters assemble, routing-state execution unverified | Port device selection explicitly |
| 10 | Buffered input | Implemented; empty/full-capacity input and guard byte tested | Native AH=0Ah buffer adapter for capacities 0..254; count/data copied back without CR; capacity 255 reports an error and exits; native editing/completion policy |
| 11 | Input status | Implemented; native status result | Implemented via AH=0Bh, result copied to A and L |
| 12 | BDOS version | Implemented | Reports CP/M 2.2 compatibility (A=L=22h, B=H=0). This does not query the DOS version. |
| 13 | Reset disks | Native reset/select A/DMA/search sequence; execution tested | Native reset/select A/DMA/search sequence; execution tested |
| 14 | Select drive | Implemented via native function 14 | Implemented via AH=0Eh; native drive count is not a CP/M status |
| 15, 16, 22 | Open/close/create | Implemented | Audited private or first-default FCB; safe create probe |
| 19, 23 | Delete/rename | Implemented; success/missing-file tests | Implemented through native name fields; success/missing/delete-wildcard tests; rename collision execution unverified |
| 17, 18 | Directory search | Implemented; wildcard/DMA entries/end-of-search tested | Name and first-extent record count. A=L=0 indexes DMA slot zero, FFh means failure or exhaustion |
| 20, 21 | Sequential read/write | Implemented; translated copies through 260 records, EOF and A=L checks | Audited private or first-default FCB; padded partial-read status handled |
| 24 | Login vector | Implemented; native BX maps to source HL; low/high bitmap execution checks | Port drive enumeration explicitly |
| 25 | Current drive | Implemented | Implemented via AH=19h |
| 26 | Set DMA address | Implemented for the current DMA segment | Implemented via AH=1Ah (DTA) |
| 27, 31 | Allocation map, disk parameter block | Native ES:BX with automatic ES selection for proven indirect reads | [Optional DOS 1.x FAT12 adapter](#dos-fat12) for read-only allocation bits and BSH, BLM, DSM |
| 28, 29 | Write-protect drive, read-only vector | Native lowering; zero bitmap executed; stateful protection execution unverified | Port write-protection policy explicitly |
| 30 | Set file attributes | Native lowering; read-only set/clear and missing file tested; system/archive execution unverified | Port attribute operations explicitly |
| 32 | Get/set user area | Native lowering and assembly tested; user-state execution unverified | E=FFh queries user 0 in A and L. E=0 selects it. Other requests print an error and terminate before another file access. |
| 33, 36 | Random read, set random record | Implemented; position and EOF tested | Audited private or first-default FCB; bookmarks, extent crossing, repeat reads, partial-record padding and EOF tested; sequential continuation execution unverified |
| 34, 35 | Random write, file size | Implemented; extent crossing and size tested | Audited private or first-default FCB; random overwrite and rounded 24-bit size tested; allocation-error execution unverified |
| 37 | Reset selected drives | Native bitmap reset; all emitters assemble; state execution unverified | Port selected-drive reset behavior explicitly |
| 38, 39 | Reserved in CP/M 2.2 | Reserved | Reserved source calls |
| 40 | Random write with zero fill | Native lowering and emission tested; execution blocked by installed emulator | Audited private or first-default FCB. Writes zero records between rounded EOF and the requested record, then writes the caller's DMA. |

## Native contracts and limits

CP/M-86 uses native FCBs: 33 bytes sequential, 36 bytes random (R0–R2 at
33–35). Byte results map A=L; ordinary calls preserve ES. Functions 27/31
return ES:BX. Proven M and LDAX reads use ES across pair increments, XCHG,
saved pairs and agreeing joins. Review writes, escaped pointers, indirect
entries, dynamic selectors and calls that lose provenance. Function 6
adapts FE output; function 13 composes reset/select A/DMA/search. Version and
OS structures remain native. Unknown/extension selectors pass through with
warnings; this does not add automatic source-service coverage.

The default DOS path audits CP/M FCB uses before reusing storage. Private
storage must be dedicated and bounded; safe 33-byte declarations may grow to
36. Audited 12-byte name copies allow a literal caller count and optional
attribute masking. Register-only leaf helpers may return conditionally.
In programs using private FCBs, every possible function 26 call must load
DE from a dedicated reservation of at least 128 bytes. A branch that can
bypass the load invalidates the proof, including during service dispatch.
The first default FCB uses native PSP storage. Mixing it with private FCBs
and accessing incompatible fields remain unsupported. Computed addresses
refer to native memory.

Direct STA, SHLD and Z80 pair stores wholly inside R0..R2 are allowed for the
first default FCB and named private FCBs of at least 36 bytes. Function
40 accepts records 0 through 65535 and returns 6 for larger numbers.
It uses DOS random writes with a private 128-byte zero buffer and restores
the original record and DMA before returning or writing the caller's data.
A failed write can leave a partly filled gap. Disk-full behavior and
physical allocation were not tested. See [the file tests](tests/dosmore.py).

`--dos-sequential` keeps a separate 36-byte DOS FCB for each private CP/M
object. Use this mode only after reviewing the source. It checks each file
service and DE definition and requires a dedicated, unaliased DS reservation
of at least 33 bytes or a contiguous initialized DB run of the same minimum
size. A new label or a different directive ends a DB run. Function 35
requires 36 bytes. The default DOS path still requires DS for private FCBs.
Separate slots leave the source layout intact. The combined
limit is 255 native slots, including one scratch slot for size queries.

- Open and create clear S2 in the caller's FCB, import the drive and name,
  strip attribute bits and initialize native state. The caller sets EX and
  CR. Close uses the same slot. Create retains the existing-file check.
- Sequential I/O imports EX, S2 and CR before each transfer. Success advances
  the CP/M position. This includes a padded final read. EOF leaves it alone.
- Function 35 requires 36 source bytes. It returns R0..R2 through a scratch
  FCB so a size query cannot disturb an open file.
- Random I/O, default FCBs for these services and ambiguous file selectors
  are rejected. Directory search still uses its own private state.

The source must manage valid DMA buffers, open/close order and matching
names. Copying an open FCB does not duplicate its native state. RC and
allocation entries are not maintained. This mode does not audit arbitrary
subroutine accesses or prove dynamic DMA bounds. WASH15 exercises these
contracts in `tests/washfile.py`. See the [DOS DISK7 example](#dos-disk7-example).

DOS search uses a private FCB and DTA. Function 26 updates the saved DMA
offset and 13 restores 0080h and cancels the search. Only slot zero is written
on success, with user zero, an 11-byte name and RC at offset 15. RC counts
128-byte records rounded up and capped at 128. Other fields are zero.
Search Next ignores caller DE and retains the pattern. Wildcards follow DOS.
All-user searches, attributes, later extents and physical allocation need a port.

DOS BDOS 10 uses AH=0Ah and a private buffer: capacities 0..254, count/data
copied back without CR, caller bounds preserved. Capacity 255 reports an error
and exits. Editing and CR completion follow DOS. emu2's buffer-capacity behavior
differs from DOS, so native interactive overflow acceptance remains unverified.

At a code label referenced by DW, a direct predecessor alone cannot establish
the BDOS selector. If C remains unknown, CP/M-86 emits a native call with a
warning and DOS rejects translation. Setting C after entry restores the
usual service-specific lowering.

Dedicated memory selector candidates are runtime-guarded, not alias proofs.
An unmatched CP/M-86 selector passes through; DOS terminates. Known services
retain their adaptations. DOS also recognizes bounded loops that save BC
around CALL 5 and restore it before repeating, including simple counter
updates. This recovery applies only to guarded memory selectors.

### Free space extension

[BDOS 46](https://seasip.info/Cpm/bdos.html) is outside the 39 CP/M 2.2
entries. CP/M-86 passes the native call through. On DOS the translation
checks the [version](https://fd.lod.bz/rbil/interrup/dos_kernel/2130.html),
maps E=0..15 to A..P, obtains [free clusters and geometry](https://fd.lod.bz/rbil/interrup/dos_kernel/2136.html)
and writes the count of free 128-byte records to the [current DTA](https://fd.lod.bz/rbil/interrup/dos_kernel/212f.html)
as three little-endian bytes. Success sets A and L to zero. DOS 1,
invalid drives, unsupported geometry and counts above FFFFFFh return
A=L=FFh and B=H=1 with the DMA unchanged. The error is generic.
Programs must check the result before reading the count.

Strict state tests require a capable runner: CPM_IOBYTE=1, CPM_PROT=1,
CPM_USER=1, CPM_RESET=1 and CPM_ZFILL=1. Default assembly-only checks are not
runtime passes. Auxiliary/list devices, system/archive attributes, media,
disk-full and device errors remain unverified. Native entry closure does not
mean complete automatic CP/M-80 semantics. See [status](status.md).

## DOS FAT12

`--dos-fat12` enables a limited adapter for BDOS 27 and 31 on DOS 1.x.
Without it these functions still require a port. Review every consumer
before enabling the option. Each call refreshes a snapshot of the current
drive using [INT 21h AH=1Bh](https://fd.lod.bz/rbil/interrup/dos_kernel/211b.html).

| Function | Read-only result at the address returned in HL |
| --- | --- |
| 27 | One bit per cluster starting at cluster 2, high bit first. Any nonzero FAT entry counts as allocated, including bad clusters. |
| 31 | Block shift (BSH at +2), record mask (BLM at +3) and last block number (DSM at +5, two bytes). Other fields are unsupported. |

Supported media have 512-byte sectors, 2, 4, 8, 16 or 32 sectors per
cluster and 1 to 4,084 clusters. DOS 2+ and rejected geometry or FAT
headers cause the program to print `DOS FAT12 unavailable` and exit.
No writes to the FAT or handling of CP/M directory allocation are provided.

[Tests](tests/fat12.py) substitute controlled FAT data for the DOS query
in four accepted and five rejected cases. All four assemblers passed the
DOS 3.3 rejection test. The DOS 1 emulator supplied no usable FAT pointer.
Physical media and a live DOS 1.x FAT remain unverified.

## DOS DISK7 example

The original source assembles with NASM after translation with
`--dialect=mac --dos-sequential --dos-fat12`. Its CP/M memory assumptions
and behavior on live media remain unverified. For the tested DOS scenarios
use the separate source port below.

[The port](tests/diskdos.py) emits a separate MAC source file. The original
[DISK7](examples/disk7.mac) and the translation rules remain independent.
The port rejects nonzero user areas, dispatches tab output to console or
printer, reserves space for 256 directory entries and uses a 4 KiB copy
buffer. It initializes CRC and buffer capacity even for a single file.
Lengths round to logical KiB. No CP/M allocation vector or disk parameter
block is synthesized. The original tab loop now translates unchanged.
Free space displays in KiB or, above 65535 KiB, whole MiB. On DOS 1 or
a failed query the port explicitly reports that free space is unavailable.

[Tests](tests/dosdisk.py) exercise exit, browsing, length, tabbed text, DOS 3.3 free space, user
rejection and two cross-drive copies per assembler. Other interactive
commands and physical printers remain unverified.
