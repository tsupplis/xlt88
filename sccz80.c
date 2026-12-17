/* Identify the CP/M console ABI by its linked instruction sequences.
 * No application identity or placement information is required. */
#include <string.h>
#include "sccz80.h"

static unsigned
word(const unsigned char *p)
{
	return p[0] | p[1] << 8;
}

int
sccz80_match(sccz80_t *crt, const unsigned char *b, const unsigned char *width,
    const unsigned char *kind, unsigned start, unsigned end)
{
	static const unsigned char gateway[] = {0xdd,0xe5,0xcd,5,0,0xdd,0xe1,0xc9};
	static const unsigned char restore[] = {
		0x31,0,0,0x0e,12,0xcd,5,0,0xfe,0x30,0xda,0,0,0x7d,0xe6,0x7f,
		0x5f,0x7c,0xb5,0x28,2,0x3e,0xff,0x57,0x0e,108,0xcd,5,0,0xc7
	};
	*crt = (sccz80_t){0};
	/* Follow the initial straight-line stub and its direct jump. The
	 * startup saves SP into the immediate operand of its own exit. */
	unsigned pc = start;
	for (unsigned i = 0; i < 16 && pc < end && kind[pc] == 1 && width[pc]; ++i) {
		if (b[pc] == 0xc3) {
			pc = word(b+pc+1);
			if (pc < start) return 0;
		} else if (b[pc] == 0 || b[pc] == 0xeb || b[pc] == 4) ++pc;
		else break;
	}
	if (pc+11 > end || width[pc] != 3 || memcmp(b+pc,"\x21\0\0\x39\x22",5) ||
	    memcmp(b+pc+7,"\xed\x7b\x06\0",4)) return 0;
	crt->stack = pc;
	unsigned slot = word(b+pc+5);
	if (slot <= pc+12 || slot-1+sizeof restore > end) return 0;
	crt->restore = slot-1;
	crt->resume = crt->restore + sizeof restore;
	if (memcmp(b+crt->restore, restore, sizeof restore) ||
	    memcmp(b+crt->restore-5,"\xe5\xcd",2) || b[crt->restore-1] != 0xe1) return 0;

	/* Find the command-tail reader and the two mode strings skipped
	 * by its JR. The empty program name aliases the final NUL. */
	while (pc < crt->restore) {
		if (kind[pc] != 1 || !width[pc]) return 0;
		if (pc+6 <= crt->restore && !memcmp(b+pc,"\x21\x80\0\x7e\x44\xa7",6)) {
			if (crt->tail) return 0;
			crt->tail = pc;
		}
		if (crt->tail && pc+6 <= crt->restore && !memcmp(b+pc,"\x18\x04w\0r\0",6)) {
			if (crt->modes) return 0;
			crt->modes = pc+2;
			pc += 6;
			continue;
		}
		if (crt->modes && width[pc] == 3 && (b[pc] == 0x11 || b[pc] == 0x21)) {
			unsigned dest = word(b+pc+1);
			if (dest == crt->modes || dest == crt->modes+2 || dest == crt->modes+3) {
				unsigned index = dest == crt->modes ? 0 : dest == crt->modes+2 ? 1 : 2;
				if (crt->pointers[index] || pc+6 > crt->restore) return 0;
				if (index == 2) {
					if (b[pc] != 0x21 || memcmp(b+pc+3,"\xe5\x04\x21",3)) return 0;
				} else if (b[pc] != 0x11 || (index == 0 ?
				    memcmp(b+pc+3,"\x20\x04\x3e",3) : memcmp(b+pc+3,"\xc5\xe5\xd5",3))) return 0;
				crt->pointers[index] = pc;
			}
		}
		pc += width[pc];
	}
	if (pc != crt->restore || !crt->pointers[0] || !crt->pointers[1] || !crt->pointers[2]) return 0;
	for (pc = crt->resume; pc+sizeof gateway <= end; ++pc) {
		if (width[pc] != 2 || width[pc+2] != 3 || width[pc+5] != 2 ||
		    kind[pc+7] != 1 || width[pc+7] != 1 || memcmp(b+pc, gateway, sizeof gateway)) continue;
		if (crt->gateway) return 0;
		crt->gateway = pc+2;
	}
	return crt->gateway != 0;
}

/* Library entry variants share suffixes. Require a terminating operation
 * immediately before the gap and a decoded, compatible body after it. */
int
sccz80_prefix(const unsigned char *b, const unsigned char *kind, const unsigned char *width,
    unsigned first, unsigned next, unsigned end)
{
	if (first < 3 || next <= first || next >= end || kind[first-1] != 1 ||
	    !width[next] || kind[next] != 1 ||
	    !((width[first-1] == 1 && (b[first-1] == 0xc9 || b[first-1] == 0xe9)) ||
	    (width[first-2] == 2 && b[first-2] == 0x18) ||
	    (width[first-3] == 3 && b[first-3] == 0xc3))) return 0;
	unsigned n = next-first, at = next;
	while (at < end && at-next < 10 && kind[at] == 1) ++at;
	unsigned length = at-next;
	/* Discard a positive frame size and return, or skip a byte and
	 * pop whole argument words into BC before returning. */
	const unsigned char *p = b+first;
	if (n == 6 && p[0] == 0x21 && p[1] && !p[2] &&
	    p[3] == 0x39 && p[4] == 0xf9 && p[5] == 0xc9) return 1;
	if (n >= 4 && p[0] == 0x33 && p[n-1] == 0xc9) {
		unsigned j = 1;
		while (j < n-1 && p[j] == 0xc1) ++j;
		if (j == n-1) return 1;
	}
	/* Register-pair argument adapters ending in a tail call. */
	if (n == 5 && (p[0] == 0x60 || p[0] == 0x62) && p[1] == p[0]+9 && p[2] == 0xc3) {
		unsigned dest = word(p+3);
		return dest < end && kind[dest] == 1 && width[dest];
	}
	/* Carry-clear entry skips the carry-set instruction. */
	if (n == 3 && p[0] == 0xa7 && p[1] == 0x18 && p[2] == 1 && length >= 2 &&
	    b[next] == 0x37 && width[next+1]) return 1;
	/* Exchange the dividend and test the divisor before the common
	 * division loop. Require an existing zero-divisor destination. */
	if (n == 5 && p[0] == 0xeb && p[1] == 0x1c && p[2] == 0x1d && p[3] == 0x28 &&
	    length >= 5 && !memcmp(b+next,"\xaf\x57\x06\x10\x29",5)) {
		unsigned dest = next+p[4];
		return p[4] && p[4] < 128 && dest < end && kind[dest] == 1 && width[dest];
	}
	/* Read an extra level of indirection before a long load. */
	if (n == 4 && !memcmp(b+first,"\x7e\x23\x66\x6f",4))
		return length >= 8 && !memcmp(b+next,"\x5e\x23\x56\x23\x7e\x23\x66\x6f",8);
	/* Peek at the argument below the return address, then test H. */
	if (n == 4 && !memcmp(b+first,"\xd1\xe1\xe5\xd5",4))
		return length >= 2 && b[next] == 0x24 && b[next+1] == 0x25;
	if (n > 4) return 0;
	if (b[first] == 0x23) {
		while (first < next && b[first] == 0x23) ++first;
		if (first != next) return 0;
		while (next < at && b[next] == 0x23) ++next;
		return (at-next >= 4 && !memcmp(b+next,"\x7e\x23\x66\x6f",4)) ||
		    (at-next >= 6 && !memcmp(b+next,"\x7e\x6f\x07\x9f\x67\xc9",6));
	}
	/* Discard argument words on the way to a shared result or RET. */
	while (first < next && b[first] == 0xe1) ++first;
	if (first != next) return 0;
	if (length >= 6 && !memcmp(b+next,"\x11\0\0\xc3",4)) {
		unsigned dest = word(b+next+4);
		return dest < end && kind[dest] == 1 && width[dest];
	}
	if (n < 2) return 0;
	return b[next] == 0xc9 || (length >= 5 &&
	    (!memcmp(b+next,"\x21\0\0\x37\x3f",5) ||
	     !memcmp(b+next,"\x21\0\0\x37\xc9",5) ||
	     !memcmp(b+next,"\x21\xff\xff\x37\xc9",5) ||
	     !memcmp(b+next,"\x2e\xff\x26\0\x22",5)));
}

/* Replace complete instruction sequences only. Leave the old exit bytes
 * available as data and terminate after the original library cleanup. */
unsigned
sccz80_replace(FILE *out, unsigned pc, const sccz80_t *crt)
{
	if (pc == crt->stack) {
		fputs(" ld sp,stacktop\n", out);
		return pc+11;
	}
	if (pc == crt->tail) {
		/* CRT expects a leading space and writes a trailing NUL below 0100h. */
		fputs(
		    " ld a,(128)\n"
		    " or a\n"
		    " jr z,tailok\n"
		    " cp 127\n"
		    " jp nc,toolong\n"
		    " ld c,a\n"
		    " ld b,0\n"
		    " ld a,(129)\n"
		    " cp 32\n"
		    " jr z,tailok\n"
		    " ld a,c\n"
		    " cp 126\n"
		    " jp nc,toolong\n"
		    " ld hl,128\n"
		    " add hl,bc\n"
		    " ld d,h\n"
		    " ld e,l\n"
		    " inc de\n"
		    " lddr\n"
		    " ld a,32\n"
		    " ld (129),a\n"
		    " ld hl,128\n"
		    " inc (hl)\n"
		    "tailok: ld hl,128\n"
		    " ld a,(hl)\n"
		    " ld b,h\n", out);
		return pc+5;
	}
	if (pc == crt->restore) fputs(" jp 0\n", out);
	if (pc == crt->gateway) {
		fputs(" call gateway\n", out);
		return pc+3;
	}
	return pc;
}

void
sccz80_finish(FILE *out)
{
	fputs(
	    "gateway: push bc\n"
	    " push de\n"
	    " push hl\n"
	    " ld a,c\n"
	    " cp 2\n"
	    " jr z,outchar\n"
	    " cp 6\n"
	    " jr z,inchar\n"
	    " cp 12\n"
	    " jr z,version\n"
	    " ld de,noport\n"
	    " ld c,9\n"
	    " call 5\n"
	    " jp 0\n"
	    "version: ld a,34\n"
	    " jr done\n"
	    "outchar: ld c,2\n"
	    " call 5\n"
	    " jr done\n"
	    "inchar: ld c,6\n"
	    " call 5\n"
	    "done: pop hl\n"
	    " pop de\n"
	    " pop bc\n"
	    " ret\n"
	    "noport: db 'Unsupported console port service$'\n"
	    "toolong: ld de,tailmsg\n"
	    " ld c,9\n"
	    " call 5\n"
	    " jp 0\n"
	    "tailmsg: db 'Command tail too long$'\n"
	    " ds 4096\n"
	    "stacktop: db 0\n", out);
}
