/* Documented Z80 encodings supported by the Zilog reader. No fallback
 * to 8080 aliases, ignored prefixes or undocumented register forms. */
#include <stdio.h>
#include <string.h>
#include "zcom.h"

static const char *const reg[] = {"b","c","d","e","h","l","(hl)","a"};
static const char *const pair[] = {"bc","de","hl","sp"};
static const char *const alu[] = {"add a,","adc a,","sub ","sbc a,","and ","xor ","or ","cp "};

static int
bits(unsigned op, const char *target, zcom_instruction_t *s)
{
	static const char *const shift[] = {"rlc","rrc","rl","rr","sla","sra",NULL,"srl"};
	static const char *const bit[] = {NULL,"bit","res","set"};
	unsigned row = (op >> 3) & 7;
	if (op >= 64) snprintf(s->text, sizeof(s->text), "%s %u,%s", bit[op >> 6], row, target);
	else if (!shift[row]) return 0;
	else snprintf(s->text, sizeof(s->text), "%s %s", shift[row], target);
	return 1;
}

static int
extended(unsigned op, zcom_instruction_t *s)
{
	static const char *const block[] = {
		"ldi","cpi","ini","outi","ldd","cpd","ind","outd",
		"ldir","cpir","inir","otir","lddr","cpdr","indr","otdr"
	};
	unsigned r = (op >> 3) & 7, p = (op >> 4) & 3;
	s->width = 2;
	if ((op & 0xe4) == 0xa0) strcpy(s->text, block[((op >> 1) & 12) | (op & 3)]);
	else if (op == 0x44) strcpy(s->text, "neg");
	else if (op == 0x67 || op == 0x6f) strcpy(s->text, op == 0x67 ? "rrd" : "rld");
	else if ((op & 0xc6) == 0x40 && r != 6)
		snprintf(s->text, sizeof(s->text), op & 1 ? "out (c),%s" : "in %s,(c)", reg[r]);
	else if ((op & 0xc7) == 0x42)
		snprintf(s->text, sizeof(s->text), "%s hl,%s", op & 8 ? "adc" : "sbc", pair[p]);
	else if ((op & 0xc7) == 0x43 && p != 2) {
		s->width = 4;
		s->word = 1;
		s->store = !(op & 8);
		snprintf(s->text, sizeof(s->text), s->store ? "ld (@),%s" : "ld %s,(@)", pair[p]);
	} else return 0;
	return 1;
}

static int
indexed(const unsigned char *b, zcom_instruction_t *s)
{
	unsigned op = b[1], r = (op >> 3) & 7, p = (op >> 4) & 3;
	const char *ix = *b == 0xdd ? "ix" : "iy";
	char mem[16], *t = s->text;
	size_t n = sizeof(s->text);
	snprintf(mem, sizeof(mem), "(%s%+d)", ix, (int)(signed char)b[2]);
	s->width = 2;
	switch (op) {
	case 0x21: s->width = 4; s->literal = 1; snprintf(t,n,"ld %s,@",ix); break;
	case 0x22: case 0x2a:
		s->width = 4; s->word = 1; s->store = op == 0x22;
		snprintf(t,n,s->store ? "ld (@),%s" : "ld %s,(@)",ix); break;
	case 0x23: case 0x2b: snprintf(t,n,op == 0x23 ? "inc %s" : "dec %s",ix); break;
	case 0xe1: case 0xe5: snprintf(t,n,op == 0xe1 ? "pop %s" : "push %s",ix); break;
	case 0xe3: snprintf(t,n,"ex (sp),%s",ix); break;
	case 0xe9: s->stop = s->indirect = 1; snprintf(t,n,"jp (%s)",ix); break;
	case 0xf9: snprintf(t,n,"ld sp,%s",ix); break;
	case 0x34: case 0x35: s->width = 3; snprintf(t,n,op == 0x34 ? "inc %s" : "dec %s",mem); break;
	case 0x36: s->width = 4; snprintf(t,n,"ld %s,%u",mem,b[3]); break;
	case 0xcb: s->width = 4; return (b[3] & 7) == 6 && bits(b[3],mem,s);
	default:
		if ((op & 0xcf) == 9) snprintf(t,n,"add %s,%s",ix,p == 2 ? ix : pair[p]);
		else {
			s->width = 3;
			if (op == 0x76) return 0;
			if ((op & 0xc7) == 0x46) snprintf(t,n,"ld %s,%s",reg[r],mem);
			else if ((op & 0xf8) == 0x70) snprintf(t,n,"ld %s,%s",mem,reg[op & 7]);
			else if ((op & 0xc7) == 0x86) snprintf(t,n,"%s%s",alu[r],mem);
			else return 0;
		}
	}
	return 1;
}

int
zcom_decode(const unsigned char *bytes, unsigned left, unsigned pc, zcom_instruction_t *s)
{
	static const char *const cond[] = {"nz","z","nc","c","po","pe","p","m"};
	static const char *const single[] = {"rlca","rrca","rla","rra","daa","cpl","scf","ccf"};
	static const char *const memory[] = {"ld (bc),a","ld a,(bc)","ld (de),a","ld a,(de)",
	    "ld (@),hl","ld hl,(@)","ld (@),a","ld a,(@)"};
	/* Pad only the local decode window. Reject any missing operand below. */
	unsigned char b[4] = {0};
	memcpy(b, bytes, left < 4 ? left : 4);
	unsigned op = b[0], row = (op >> 3) & 7, col = op & 7, p = row >> 1;
	char *t = s->text;
	size_t n = sizeof(s->text);
	*s = (zcom_instruction_t){.width = 1};
	if (op == 0xcb) {
		s->width = 2;
		if (!bits(b[1], reg[b[1]&7], s)) return 0;
	} else if (op == 0xed) {
		if (!extended(b[1], s)) return 0;
	} else if (op == 0xdd || op == 0xfd) {
		if (!indexed(b, s)) return 0;
	} else if (op < 64) {
		switch (col) {
		case 0:
			if (row < 2) strcpy(t, row ? "ex af,af'" : "nop");
			else {
				s->width = 2; s->transfer = 1; s->stop = row == 3;
				s->address = (pc + 2 + (signed char)b[1]) & 65535;
				if (row < 4) strcpy(t,row == 2 ? "djnz @" : "jr @");
				else snprintf(t,n,"jr %s,@",cond[row-4]);
			}
			break;
		case 1:
			if (!(row & 1)) { s->width = 3; s->literal = 1; }
			snprintf(t,n,s->literal ? "ld %s,@" : "add hl,%s",pair[p]); break;
		case 2:
			if (row >= 4) { s->width = 3; s->word = row < 6; s->store = !(row & 1); }
			strcpy(t,memory[row]); break;
		case 3: snprintf(t,n,row & 1 ? "dec %s" : "inc %s",pair[p]); break;
		case 4: case 5: snprintf(t,n,col == 4 ? "inc %s" : "dec %s",reg[row]); break;
		case 6: s->width = 2; snprintf(t,n,"ld %s,%u",reg[row],b[1]); break;
		case 7: strcpy(t,single[row]); break;
		}
	} else if (op == 0x76) { s->stop = 1; strcpy(t,"halt"); }
	else if (op < 128) snprintf(t,n,"ld %s,%s",reg[row],reg[col]);
	else if (op < 192) snprintf(t,n,"%s%s",alu[row],reg[col]);
	else if (!col) snprintf(t,n,"ret %s",cond[row]);
	else if (col == 2 || col == 4 || op == 0xc3 || op == 0xcd) {
		s->width = 3; s->transfer = 1; s->stop = op == 0xc3;
		if (op == 0xc3 || op == 0xcd) strcpy(t,s->stop ? "jp @" : "call @");
		else snprintf(t,n,"%s %s,@",col == 2 ? "jp" : "call",cond[row]);
	} else if ((op & 0xcb) == 0xc1)
		snprintf(t,n,col == 1 ? "pop %s" : "push %s",p == 3 ? "af" : pair[p]);
	else if (col == 6) { s->width = 2; snprintf(t,n,"%s%u",alu[row],b[1]); }
	else if (col == 7) { s->stop = 1; snprintf(t,n,"rst %u",row*8); }
	else switch (op) {
	case 0xc9: s->stop = 1; strcpy(t,"ret"); break;
	case 0xd3: case 0xdb: s->width = 2; snprintf(t,n,op == 0xd3 ? "out (%u),a" : "in a,(%u)",b[1]); break;
	case 0xd9: strcpy(t,"exx"); break;
	case 0xe3: strcpy(t,"ex (sp),hl"); break;
	case 0xe9: s->stop = s->indirect = 1; strcpy(t,"jp (hl)"); break;
	case 0xeb: strcpy(t,"ex de,hl"); break;
	case 0xf3: strcpy(t,"di"); break;
	case 0xf9: strcpy(t,"ld sp,hl"); break;
	case 0xfb: strcpy(t,"ei"); break;
	default: return 0;
	}
	if (s->width > left) return 0;
	if (s->width >= 3 && strchr(t,'@'))
		s->address = b[s->width-2] | (b[s->width-1] << 8);
	return 1;
}
