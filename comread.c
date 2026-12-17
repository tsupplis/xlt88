#include <stdlib.h>
#include <string.h>
#include "comread.h"
#include "comhint.h"
#include "zcom.h"
#include "sccz80.h"

enum { com_origin = 0x100, com_limit = 0x10000 };

typedef struct com_image {
	unsigned char bytes[com_limit];
	unsigned char kind[com_limit]; /* 1: code, 2: bytes, 3: pointers, 4: unknown, 5: gap. */
	unsigned char pointer[com_limit]; /* Reviewed or inferred LXI pointer sites. */
	unsigned char width[com_limit]; /* Nonzero only at record boundaries. */
	unsigned char label[com_limit + 1];
	unsigned char word_use[com_limit]; /* Distinguish dispatch slots from data pointers. */
	unsigned char examined[com_limit]; /* Bound provenance walks to one per decoded site. */
	const char *note[com_limit];
	unsigned char hazard[com_limit]; /* Direct writes to code/pointer slots, or CP/M vectors. */
	unsigned end;
} com_image_t;

typedef struct com_instruction {
	char text[48];
	unsigned width;
	int reference;
} com_instruction_t;

/* Keep port hazards separate from discovery notes: one must not hide the
 * other. Check reviewed maps too, since classification is not a native port. */
static void
port_hazards(com_image_t *image)
{
	for (unsigned pc = com_origin; pc < image->end; ++pc) {
		unsigned op = image->bytes[pc], address, size;
		if (image->kind[pc] != 1) continue;
		if (image->width[pc] == 4) {
			zcom_instruction_t z;
			if (!zcom_decode(image->bytes+pc, image->end-pc, pc, &z) || !z.store) continue;
			address = z.address;
			op = 0x22;
		} else if (image->width[pc] == 3)
			address = image->bytes[pc+1] | (image->bytes[pc+2] << 8);
		else continue;
		if (op == 0x2a && (address == 1 || address == 6)) image->hazard[pc] |= 4;
		if (op != 0x22 && op != 0x32) continue;
		size = op == 0x22 ? 2 : 1;
		for (unsigned i = 0; i < size; ++i) {
			unsigned at = (address+i) & 65535;
			if (at < com_origin || at >= image->end) continue;
			if (image->kind[at] == 1) image->hazard[pc] |= 1;
			if (image->kind[at] == 3) image->hazard[pc] |= 2;
		}
	}
}

static void
write_hazards(FILE *out, const com_image_t *image, unsigned pc, const char *prefix)
{
	unsigned last = pc + image->width[pc] - 1;
	unsigned address = image->bytes[last-1] | (image->bytes[last] << 8);
	if (image->hazard[pc] & 1)
		fprintf(out, "%sCOM %04x: store at %04x overlaps decoded code; rewriting instruction bytes requires an explicit native port\n", prefix, pc, address);
	if (image->hazard[pc] & 2)
		fprintf(out, "%sCOM %04x: indirect pointer at %04x is writable; its initial destination is not exhaustive\n", prefix, pc, address);
	if (image->hazard[pc] & 4)
		fprintf(out, "%sCOM %04x: reads CP/M-80 vector at %04x; BIOS addresses and memory limits require a native port\n", prefix, pc, address);
}

/* Decode only documented 8080 opcodes; undocumented NOP/JMP/RET/CALL aliases
 * are rejected rather than silently assigning a processor-specific meaning. */
static int
decode(const unsigned char *bytes, com_instruction_t *out)
{
	static const char *const reg[] = {"b", "c", "d", "e", "h", "l", "m", "a"};
	static const char *const pair[] = {"b", "d", "h", "sp"};
	static const char *const stack[] = {"b", "d", "h", "psw"};
	static const char *const alu[] = {"add", "adc", "sub", "sbb", "ana", "xra", "ora", "cmp"};
	static const char *const immediate[] = {"adi", "aci", "sui", "sbi", "ani", "xri", "ori", "cpi"};
	static const char *const condition[] = {"nz", "z", "nc", "c", "po", "pe", "p", "m"};
	unsigned op = bytes[0], row = (op >> 3) & 7;
	const char *name = NULL;
	memset(out, 0, sizeof(*out));
	out->width = 1;
	if (op >= 0x40 && op < 0x80) {
		if (op == 0x76) strcpy(out->text, "hlt");
		else snprintf(out->text, sizeof(out->text), "mov %s,%s", reg[row], reg[op & 7]);
	} else if (op >= 0x80 && op < 0xc0) {
		snprintf(out->text, sizeof(out->text), "%s %s", alu[row], reg[op & 7]);
	} else if (op < 0x40 && (op & 7) >= 4 && (op & 7) <= 6) {
		unsigned form = op & 7;
		snprintf(out->text, sizeof(out->text), "%s %s", form == 4 ? "inr" : form == 5 ? "dcr" : "mvi", reg[row]);
		if (form == 6) { strcat(out->text, ","); out->width = 2; }
	} else if (op < 0x40 && ((op & 15) == 1 || (op & 15) == 3 || (op & 15) == 9 || (op & 15) == 11)) {
		unsigned form = op & 15;
		snprintf(out->text, sizeof(out->text), "%s %s", form == 1 ? "lxi" : form == 3 ? "inx" : form == 9 ? "dad" : "dcx", pair[op >> 4]);
		if (form == 1) { strcat(out->text, ","); out->width = 3; }
	} else if (op >= 0xc0 && ((op & 7) == 0 || (op & 7) == 2 || (op & 7) == 4)) {
		unsigned form = op & 7;
		snprintf(out->text, sizeof(out->text), "%c%s", form == 0 ? 'r' : form == 2 ? 'j' : 'c', condition[row]);
		if (form != 0) { out->width = 3; out->reference = 1; }
	} else if (op >= 0xc0 && ((op & 15) == 1 || (op & 15) == 5)) {
		snprintf(out->text, sizeof(out->text), "%s %s", (op & 15) == 1 ? "pop" : "push", stack[(op >> 4) & 3]);
	} else if (op >= 0xc0 && (op & 7) == 6) {
		strcpy(out->text, immediate[row]); out->width = 2;
	} else if (op >= 0xc0 && (op & 7) == 7) {
		snprintf(out->text, sizeof(out->text), "rst %u", row);
	} else {
		switch (op) {
		case 0x00: name = "nop"; break;
		case 0x02: name = "stax b"; break;
		case 0x12: name = "stax d"; break;
		case 0x0a: name = "ldax b"; break;
		case 0x1a: name = "ldax d"; break;
		case 0x07: name = "rlc"; break;
		case 0x0f: name = "rrc"; break;
		case 0x17: name = "ral"; break;
		case 0x1f: name = "rar"; break;
		case 0x27: name = "daa"; break;
		case 0x2f: name = "cma"; break;
		case 0x37: name = "stc"; break;
		case 0x3f: name = "cmc"; break;
		case 0x22: name = "shld"; out->width = 3; break;
		case 0x2a: name = "lhld"; out->width = 3; break;
		case 0x32: name = "sta"; out->width = 3; break;
		case 0x3a: name = "lda"; out->width = 3; break;
		case 0xc3: name = "jmp"; out->width = 3; break;
		case 0xcd: name = "call"; out->width = 3; break;
		case 0xc9: name = "ret"; break;
		case 0xd3: name = "out"; out->width = 2; break;
		case 0xdb: name = "in"; out->width = 2; break;
		case 0xe3: name = "xthl"; break;
		case 0xe9: name = "pchl"; break;
		case 0xeb: name = "xchg"; break;
		case 0xf3: name = "di"; break;
		case 0xf9: name = "sphl"; break;
		case 0xfb: name = "ei"; break;
		default: return 0;
		}
		strcpy(out->text, name);
		out->reference = out->width == 3;
	}
	return 1;
}

static int
hex_address(const char *text, unsigned *value)
{
	unsigned number = 0;
	size_t length = strlen(text);
	if (!length || length > 5) return 0;
	for (size_t i = 0; i < length; ++i) {
		unsigned digit;
		if (text[i] >= '0' && text[i] <= '9') digit = (unsigned)(text[i] - '0');
		else if (text[i] >= 'a' && text[i] <= 'f') digit = (unsigned)(text[i] - 'a' + 10);
		else if (text[i] >= 'A' && text[i] <= 'F') digit = (unsigned)(text[i] - 'A' + 10);
		else return 0;
		number = number * 16 + digit;
	}
	if (number > com_limit) return 0;
	*value = number;
	return 1;
}

static int
read_map(FILE *map, com_image_t *image, FILE *diagnostics)
{
	char line[256], command[16], start[32], end[32], extra;
	unsigned first, last, number = 0;
	for (;;) {
		char *comment;
		size_t length = 0;
		int fields, ch;
		++number;
		while ((ch = fgetc(map)) != EOF && ch != '\n') {
			if (!ch || length == sizeof(line)-1) goto invalid;
			line[length++] = (char)ch;
		}
		if (ch == EOF && !length) break;
		line[length] = 0;
		comment = strchr(line, '#');
		if (comment) *comment = 0;
		fields = sscanf(line, "%15s %31s %31s %c", command, start, end, &extra);
		if (fields == EOF) continue;
		if (fields < 2 || !hex_address(start, &first)) goto invalid;
		if (!strcmp(command, "unknown")) {
			fprintf(diagnostics, "xlt88: COM map line %u: unresolved unknown range; review the recovered output and classify it as code, data or word\n", number);
			return 0;
		}
		if (fields == 2 && !strcmp(command, "ptr")) {
			if (first < com_origin || first >= image->end || image->pointer[first]) goto invalid;
			image->pointer[first] = 1;
		} else if (fields == 3 && (!strcmp(command, "code") || !strcmp(command, "data") || !strcmp(command, "word") || !strcmp(command, "gap"))) {
			unsigned kind = !strcmp(command, "code") ? 1 : !strcmp(command, "data") ? 2 : !strcmp(command, "word") ? 3 : 5;
			if (!hex_address(end, &last) || first < com_origin || first >= last || last > image->end || (kind == 3 && (last-first) % 2)) goto invalid;
			for (unsigned address = first; address < last; ++address) {
				if (image->kind[address] || (kind == 5 && image->bytes[address])) goto invalid;
				image->kind[address] = kind;
			}
		} else goto invalid;
	}
	return !ferror(map);
invalid:
	fprintf(diagnostics, "xlt88: COM map line %u: invalid, overlapping or out-of-range annotation\n", number);
	return 0;
}

static int
direct_transfer(unsigned op)
{
	return op == 0xc3 || op == 0xcd || (op >= 0xc0 && ((op & 7) == 2 || (op & 7) == 4));
}

static int
address_text(const com_image_t *image, unsigned address, int byte_read, char text[32])
{
	if (address >= com_origin && address <= image->end) {
		/* LD A,(nn) can inspect the high byte of a relocated pointer.
		 * Keep the word intact and name its existing low-byte label. */
		if (byte_read && address > com_origin && address < image->end &&
		    image->kind[address] == 3 && !image->width[address] && image->width[address-1] == 2) {
			snprintf(text, 32, "l%04x+1", address-1);
			return 1;
		}
		if (address != image->end && (!image->width[address] || image->kind[address] == 5)) return 0;
		snprintf(text, 32, "l%04x", address);
	} else snprintf(text, 32, "%u", address);
	return 1;
}

enum { return_unknown = -65536, return_stack = 16 };

typedef struct return_state {
	int pair[3]; /* BC, DE, HL: offsets from the original return address. */
	int stack[return_stack];
	unsigned depth;
} return_state_t;

/* Prove a callee's return-address adjustment, rather than recognizing an
 * instruction string or a program address. Only affine return-address values
 * are tracked. Every branch must return the same adjustment with balanced
 * stack. Unresolved control flow, memory writes, SP reassignment, recursion
 * and exhausted budgets make the proof unknown, never a guessed summary. */
static int return_adjust(const com_image_t *, unsigned, unsigned, unsigned *);

static int
return_path(const com_image_t *image, unsigned pc, return_state_t state,
    unsigned nesting, unsigned *budget)
{
	while (*budget && pc >= com_origin && pc < image->end) {
		com_instruction_t instruction;
		unsigned op = image->bytes[pc], next, destination = 0, pair = (op >> 4) & 3;
		int conditional_jump = op >= 0xc0 && (op & 7) == 2;
		int conditional_return = op >= 0xc0 && (op & 7) == 0;
		--*budget;
		if (!decode(image->bytes + pc, &instruction) || instruction.width > image->end-pc)
			return return_unknown;
		next = pc + instruction.width;
		if (instruction.width == 3) destination = image->bytes[pc+1] | (image->bytes[pc+2] << 8);
		if (op == 0xc9 || conditional_return) {
			int result = state.depth == 1 ? state.stack[0] : return_unknown;
			if (result < 0 || result > 64) return return_unknown;
			if (conditional_return && return_path(image, next, state, nesting, budget) != result)
				return return_unknown;
			return result;
		}
		if (op == 0xc3 || conditional_jump) {
			if (conditional_jump) {
				int taken = return_path(image, destination, state, nesting, budget);
				if (taken == return_unknown || return_path(image, next, state, nesting, budget) != taken)
					return return_unknown;
				return taken;
			}
			pc = destination;
			continue;
		}
		if (op == 0xcd || (op >= 0xc0 && (op & 7) == 4)) {
			int advance = return_adjust(image, destination, nesting+1, budget);
			if (advance < 0 || (op != 0xcd && advance)) return return_unknown;
			next += (unsigned)advance;
			for (unsigned i = 0; i < 3; ++i) state.pair[i] = return_unknown;
		} else if (op == 0xe3) {
			int old;
			if (!state.depth) return return_unknown;
			old = state.stack[state.depth-1];
			state.stack[state.depth-1] = state.pair[2];
			state.pair[2] = old;
		} else if (op >= 0xc0 && (op & 15) == 5) {
			if (state.depth == return_stack) return return_unknown;
			state.stack[state.depth++] = pair < 3 ? state.pair[pair] : return_unknown;
		} else if (op >= 0xc0 && (op & 15) == 1) {
			if (!state.depth) return return_unknown;
			--state.depth;
			if (pair < 3) state.pair[pair] = state.stack[state.depth];
		} else if (op == 0xeb) {
			int old = state.pair[1];
			state.pair[1] = state.pair[2]; state.pair[2] = old;
		} else if (op == 0xe9 || op == 0xf9 || op == 0x76 ||
		    (op >= 0xc0 && (op & 7) == 7)) return return_unknown;
		else if (op < 0x40 && ((op & 15) == 1 || (op & 15) == 3 || (op & 15) == 11)) {
			if (pair == 3) return return_unknown;
			if ((op & 15) == 1) state.pair[pair] = return_unknown;
			else if (state.pair[pair] != return_unknown) state.pair[pair] += (op & 15) == 3 ? 1 : -1;
		} else if (op == 0x2a || (op < 0x40 && (op & 15) == 9)) state.pair[2] = return_unknown;
		else if (op == 0x02 || op == 0x12 || op == 0x22 || op == 0x32)
			return return_unknown; /* Unproved store could alias the stack. */
		else if ((op >= 0x40 && op < 0x80) ||
		    (op < 0x40 && (op & 7) >= 4 && (op & 7) <= 6)) {
			unsigned reg = (op >> 3) & 7;
			if (reg == 6) return return_unknown;
			if (reg < 6) state.pair[reg/2] = return_unknown;
		}
		pc = next;
	}
	return return_unknown;
}

static int
return_adjust(const com_image_t *image, unsigned pc, unsigned nesting, unsigned *budget)
{
	return_state_t state = { .pair = {return_unknown, return_unknown, return_unknown},
	    .stack = {0}, .depth = 1 };
	if (nesting > 8) return return_unknown;
	return return_path(image, pc, state, nesting, budget);
}

/* Some runtime helpers pop the return address, read an inline target, push
 * the adjusted continuation, and jump to that target. Evaluate a bounded
 * straight-line helper using the same literal/stack domain as discovery.
 * This is a candidate summary, requiring the same no-stack-alias review. */
static int
inline_target(const com_image_t *image, unsigned pc, unsigned resume, unsigned *advance, int *word)
{
	com_hint_t state;
	/* Tags 1 and 2 follow the low and high bytes independently. Only
	 * accept a cursor popped from the return stack and advanced twice. */
	unsigned char tag[8] = {0};
	int cursor = -1, reads = 0, saved = 0, trace = 1;
	unsigned last = image->end - resume < 64 ? image->end : resume + 64;
	com_hint_init(&state);
	state.stack[state.depth++] = (int)resume;
	for (unsigned steps = 0; steps < 64 && pc >= com_origin && pc < image->end; ++steps) {
		com_instruction_t instruction;
		unsigned op = image->bytes[pc];
		int destination;
		if (!decode(image->bytes+pc, &instruction) || instruction.width > image->end-pc) break;
		if (op == 0xe9 || op == 0xc9) {
			destination = com_hint_step(&state, image->bytes+pc);
			if (state.depth == 1 && state.stack[0] > (int)resume && state.stack[0] <= (int)last &&
			    (op == 0xc9 || (destination >= com_origin && (unsigned)destination < image->end))) {
				*advance = (unsigned)state.stack[0] - resume;
				*word = op == 0xe9 && trace && saved && *advance == 2 &&
				    reads == 2 && tag[4] == 2 && tag[5] == 1;
				return op == 0xc9 ? -2 : destination;
			}
			break;
		}
		if (op == 0xc3 || op == 0x76 ||
		    (op >= 0xc0 && ((op & 7) == 0 || (op & 7) == 2 || (op & 7) == 4 || (op & 7) == 7))) break;
		if (com_hint_read(&state, image->bytes+pc, image->bytes, resume, last)) {
			unsigned reg = (op >> 3) & 7;
			if (cursor != reads || reads >= 2 || reg == 4 || reg == 5) trace = 0;
			else tag[reg] = (unsigned char)++reads;
		} else {
			if (op == 0xe1 && cursor == -1) cursor = 0;
			else if (op == 0x23 && cursor >= 0 && !saved) ++cursor;
			else if (op == 0xe5 && cursor == 2 && !saved) saved = 1;
			else if (op == 0xeb && saved) {
				for (int k = 2; k < 4; ++k) {
					unsigned char old = tag[k];
					tag[k] = tag[k+2];
					tag[k+2] = old;
				}
			} else if (op >= 0x40 && op < 0x80 && (op & 7) != 6 && ((op >> 3) & 7) != 6) {
				unsigned reg = (op >> 3) & 7;
				if (!saved && (reg == 4 || reg == 5)) trace = 0;
				tag[reg] = tag[op & 7];
			} else if (op != 0) trace = 0;
			com_hint_step(&state, image->bytes+pc);
		}
		pc += instruction.width;
	}
	return -1;
}

typedef struct com_entry { unsigned pc; com_hint_t hint; } com_entry_t;

/* A word is an entry only if an actual transfer consumes it. Check both
 * bytes of the slot and the first instruction before changing either region. */
static int
valid_entry(const com_image_t *image, unsigned entry, unsigned slot)
{
	com_instruction_t target;
	if (entry < com_origin || entry >= image->end ||
	    !decode(image->bytes+entry, &target) || target.width > image->end-entry) return 0;
	if (slot && entry < slot+2 && entry+target.width > slot) return 0;
	if (image->kind[entry]) return image->kind[entry] == 1 && image->width[entry] == target.width;
	for (unsigned i = 1; i < target.width; ++i)
		if (image->kind[entry+i]) return 0;
	return 1;
}

static void
enqueue(com_entry_t *queue, unsigned *tail, unsigned char *queued, unsigned entry, int via_hl)
{
	if (queued[entry]) return;
	queue[*tail].pc = entry;
	com_hint_init(&queue[*tail].hint);
	if (via_hl) {
		queue[*tail].hint.reg[4] = entry >> 8;
		queue[*tail].hint.reg[5] = entry & 255;
	}
	++*tail;
	queued[entry] = 1;
}

/* Follow word loads, including two separate byte loads, after all current
 * direct paths have been decoded. A later pass can discover further entries
 * exposed by the newly reached code. */
static unsigned
indirect_entries(com_image_t *image, com_entry_t *queue, unsigned *tail, unsigned char *queued)
{
	unsigned data = 0;
	for (unsigned pc = com_origin; pc+2 < image->end; ++pc) {
		unsigned op = image->bytes[pc], consumer = 0;
		if (image->kind[pc] != 1 || image->width[pc] != 3 ||
		    (op != 0x2a && (op & 0xcf) != 1) || image->examined[pc]) continue;
		image->examined[pc] = 1;
		unsigned addr = image->bytes[pc+1] | (image->bytes[pc+2] << 8);
		if (addr < com_origin || addr >= image->end) continue;
		if (op != 0x2a && com_ptr_used(image->bytes, image->kind, image->width,
		    image->end, pc, &consumer) == com_jump && valid_entry(image, addr, 0)) {
			image->pointer[pc] = image->label[addr] = 1;
			image->note[consumer] = "candidate indirect entry from LXI; review stack and storage aliases";
			enqueue(queue, tail, queued, addr, image->bytes[consumer] == 0xe9);
		}
		if (addr+1 >= image->end || (op != 0x2a && op != 0x21)) continue;
		int known = image->word_use[addr];
		if (!known && (image->kind[addr] || image->kind[addr+1] ||
		    queued[addr] || queued[addr+1])) continue;
		int use = com_word_used(image->bytes, image->kind, image->width, image->end, pc, &consumer);
		if (use != com_jump && use != com_message && use != com_memory) continue;
		unsigned entry = image->bytes[addr] | (image->bytes[addr+1] << 8);
		if (use == com_jump) {
			if (!valid_entry(image, entry, addr)) continue;
			enqueue(queue, tail, queued, entry, image->bytes[consumer] == 0xe9);
		} else if (entry < com_origin || entry >= image->end ||
		    image->kind[entry] || entry == addr || entry == addr+1) continue;
		/* A later jump through a previously dereferenced slot still
		 * reaches code. Classify the slot and count its bytes once. */
		if (use == com_jump)
			image->note[consumer] = "candidate indirect entry from a loaded pointer; review runtime writes";
		if (!known || use == com_jump || (known == com_memory && use == com_message))
			image->word_use[addr] = use;
		if (known) continue;
		image->kind[addr] = image->kind[addr+1] = 3;
		image->width[addr] = 2;
		image->label[addr] = image->label[entry] = 1;
		image->note[addr] = "initial indirect pointer; review runtime writes and additional destinations";
		data += 2;
	}
	return data;
}

/* Never let a data candidate hide a competing decode or its diagnostics.
 * Do this only after indirect destinations have been explored. */
static unsigned
data_range(com_image_t *image, unsigned first, unsigned end, int message)
{
	if (message) {
		end = first;
		while (end < image->end && end-first < 4096 && image->bytes[end] != '$') ++end;
		if (end == image->end || end-first >= 4096) return 0;
		++end;
	}
	if (end <= first || end > image->end) return 0;
	for (unsigned i = first; i < end; ++i)
		if (image->kind[i] || image->note[i]) return 0;
	for (unsigned i = first; i < end; ++i) {
		image->kind[i] = 2;
		image->width[i] = 1;
	}
	image->note[first] = message ? "candidate BDOS 9 string; check delimiter and runtime writes" :
	    "candidate sentinel scan; check loop stride, terminator and runtime writes";
	return end-first;
}

/* Recognize a zero-filled final variable page after a terminating RET.
 * ANI mask / ADD A / ADI 0 / MOV L,A / MVI H,page constructs an even
 * offset without propagating carry. Require an independent write at the
 * end of storage and reject competing uses of the proposed padding. */
static unsigned
variable_page(com_image_t *image)
{
	unsigned page = (image->end - 1) & ~255u, first = image->end;
	int indexed = 0, written = 0;
	while (first > com_origin && !image->kind[first-1]) {
		if (image->bytes[first-1] || image->note[first-1]) return 0;
		--first;
	}
	if (first <= com_origin || first >= page || image->width[first-1] != 1 ||
	    image->kind[first-1] != 1 || image->bytes[first-1] != 0xc9) return 0;
	for (unsigned at = first; at < page; ++at)
		if (image->label[at]) return 0;
	for (unsigned pc = com_origin; pc < first; ++pc) {
		if (image->kind[pc] != 1 || !image->width[pc]) continue;
		const unsigned char *p = image->bytes + pc;
		if (image->width[pc] == 3) {
			unsigned addr = p[1] | (p[2] << 8);
			/* Include unclassified LXI literals and high-byte overlaps. */
			int word = *p == 0x22 || *p == 0x2a;
			if (addr < page && addr + word >= first) return 0;
			if ((*p == 0x32 || *p == 0x22) && addr + word + 1 == image->end)
				written = 1;
		}
		if (pc + 8 <= first && *p == 0xe6 && p[1] && 2u*p[1]+2 <= image->end-page &&
		    p[2] == 0x87 && p[3] == 0xc6 && !p[4] && p[5] == 0x6f &&
		    p[6] == 0x26 && p[7] == page/256 && image->width[pc+2] == 1 &&
		    image->width[pc+3] == 2 && image->width[pc+5] == 1 && image->width[pc+6] == 2)
			indexed = 1;
	}
	if (!indexed || !written) return 0;
	memset(image->kind + first, 5, page-first);
	int use = com_gap_use(image->bytes, image->kind, image->width, image->end);
	if (use >= 0) {
		memset(image->kind + first, 0, page-first);
		if (!image->note[use]) image->note[use] = "computed address reaches zero-filled storage; review layout";
		return 0;
	}
	memset(image->kind + page, 2, image->end-page);
	memset(image->width + first, 1, image->end-first);
	image->note[page] = "candidate indexed variable page; verify preceding zero padding and computed addresses";
	return page-first;
}

static int
write_map(com_image_t *image, FILE *map, FILE *diagnostics, unsigned code, unsigned data, unsigned padding)
{
	fputs("# Draft discovery, not a verified layout. Addresses are hexadecimal.\n"
	    "# Review code, replace unknown ranges with code/data/word, add ptr at pointer loads.\n"
	    "# Indirect entries are candidates; runtime writes and additional targets need review.\n", map);
	for (unsigned pc = com_origin; pc < image->end;) {
		unsigned end = pc + 1;
		while (end < image->end && image->kind[end] == image->kind[pc]) ++end;
		static const char *const names[] = {"unknown", "code", "data", "word", "unknown", "gap"};
		fprintf(map, "%s %04x %04x\n", names[image->kind[pc]], pc, end);
		pc = end;
	}
	for (unsigned pc = com_origin; pc < image->end; ++pc) {
		if (image->pointer[pc]) fprintf(map, "ptr %04x\n", pc);
		if (image->note[pc]) fprintf(map, "# %04x: %s\n", pc, image->note[pc]);
		if (image->hazard[pc]) write_hazards(map, image, pc, "# ");
		if (!image->kind[pc]) {
			image->width[pc] = 1;
			/* Kind 4 is unknown; DB is only its lossless review representation. */
			image->kind[pc] = 4;
		}
	}
	fprintf(diagnostics, "xlt88: COM analysis: %u candidate code bytes, %u candidate data bytes, %u padding bytes, %u unknown bytes; review required\n",
	    code, data, padding, image->end - com_origin - code - data - padding);
	return !ferror(map);
}

/* A direct call to LD C,0 / CALL (or JP) 5 does not resume.
 * Keep independent incoming edges to its continuation discoverable. */
static int
exit_stub(const com_image_t *image, unsigned at)
{
	const unsigned char *b = image->bytes;
	return at >= com_origin && at+5 <= image->end && b[at] == 0x0e && !b[at+1] &&
	    (b[at+2] == 0xcd || b[at+2] == 0xc3) && b[at+3] == 5 && !b[at+4];
}

/* Keep competing decodes intact and count overlapping references once. */
static int
z80_data(com_image_t *image, unsigned first, unsigned end, unsigned *data)
{
	if (first < com_origin || end > image->end) return 0;
	for (unsigned i = first; i < end; ++i)
		if (image->note[i] || (image->kind[i] && image->kind[i] != 2)) return 0;
	for (unsigned i = first; i < end; ++i) {
		if (!image->kind[i]) ++*data;
		image->kind[i] = 2;
		image->width[i] = 1;
	}
	return 1;
}

/* A direct store identifies storage. Reads alone do not rule out code,
 * but their operands must stay addressable across speculative decoding. */
static unsigned
z80_storage(com_image_t *image)
{
	unsigned data = 0;
	for (unsigned pc = com_origin; pc < image->end; ++pc) {
		zcom_instruction_t s;
		if (image->kind[pc] != 1 || image->width[pc] < 3 ||
		    !zcom_decode(image->bytes+pc, image->end-pc, pc, &s)) continue;
		if (!s.word && image->bytes[pc] != 0x32 && image->bytes[pc] != 0x3a) continue;
		if (s.address < com_origin || s.address >= image->end) continue;
		image->label[s.address] = 1;
		if (s.store) z80_data(image, s.address, s.address+1+s.word, &data);
	}
	return data;
}

/* A BDOS parameter can establish both the type and the extent of an
 * object. Limit file blocks to initialized names with clear metadata. */
static unsigned
z80_parameter(const com_image_t *image, unsigned at, unsigned service)
{
	const unsigned char *b = image->bytes;
	if (at < com_origin || at >= image->end) return 0;
	if (service == 9) {
		for (unsigned i = at; i < image->end && i-at < 4096; ++i) {
			unsigned c = b[i];
			if (c == '$') return i+1;
			if ((c < 32 || c > 126) && c != 9 && c != 10 && c != 13) break;
		}
		return 0;
	}
	if (!((service >= 15 && service <= 17) || (service >= 19 && service <= 22) ||
	    (service >= 33 && service <= 36) || service == 40)) return 0;
	if (at+36 > image->end || b[at] > 16 || b[at+1] == ' ') return 0;
	for (unsigned i = 1; i < 12; ++i) {
		unsigned c = b[at+i];
		if (c < 32 || c > 126 || strchr("<>.,;:=[]*/", c)) return 0;
		if (i != 9 && i > 1 && b[at+i-1] == ' ' && c != ' ') return 0;
	}
	for (unsigned i = 12; i < 36; ++i)
		if (b[at+i]) return 0;
	return at+36;
}

/* Accept either setup order and a direct call to a selector wrapper.
 * The second load and service must have no independent incoming edge. */
static unsigned
z80_parameters(com_image_t *image)
{
	const unsigned char *b = image->bytes, *w = image->width;
	unsigned data = 0;
	for (unsigned pc = com_origin; pc+6 <= image->end; ++pc) {
		if (image->kind[pc] != 1 || !w[pc]) continue;
		unsigned load = pc, selector = pc+3, call = pc+5;
		if (b[pc] == 0x0e) {
			load = pc+2;
			selector = pc;
		} else if (b[pc] == 0x11 && w[pc+3] == 3 &&
		    (b[pc+3] == 0xcd || b[pc+3] == 0xc3)) {
			selector = b[pc+4] | b[pc+5]<<8;
			if (selector < com_origin) continue;
			call = selector+2;
		}
		if (call+3 > image->end || b[load] != 0x11 || w[load] != 3 ||
		    b[selector] != 0x0e || w[selector] != 2 || w[call] != 3 ||
		    (b[call] != 0xcd && b[call] != 0xc3) || b[call+1] != 5 || b[call+2] ||
		    image->label[pc+w[pc]] || image->label[call] || image->pointer[load]) continue;
		unsigned at = b[load+1] | b[load+2]<<8;
		unsigned end = z80_parameter(image, at, b[selector+1]);
		if (!end || !z80_data(image, at, end, &data)) continue;
		image->pointer[load] = 1;
		image->note[load] = b[selector+1] == 9 ?
		    "candidate BDOS message; verify delimiter" : "candidate BDOS FCB; verify 36-byte extent";
	}
	return data;
}

/* Dual entry: the 8086 jumps over the Z80 JP and prints a message
 * before exiting. Keep the whole DOS-only body opaque on the Z80. */
static unsigned
z80_dos_stub(com_image_t *image)
{
	const unsigned char *b = image->bytes + com_origin;
	unsigned first = com_origin+6, data = 0;
	if (first+9 >= image->end || memcmp(b,"\xeb\x04\xeb\xc3",4) ||
	    image->width[com_origin+3] != 3 || memcmp(b+6,"\xb4\x09\xba",3) ||
	    memcmp(b+11,"\xcd\x21\xcd\x20",4)) return 0;
	unsigned target = b[4] | b[5]<<8, message = b[9] | b[10]<<8;
	if (message != first+9 || target <= message || target >= image->end ||
	    image->kind[target] != 1 || !image->width[target] ||
	    z80_parameter(image,message,9) != target) return 0;
	for (unsigned i = first; i < target; ++i)
		if (image->label[i] || image->kind[i]) return 0;
	if (!z80_data(image,first,target,&data)) return 0;
	image->note[first] = "DOS-only print and exit stub; preserve as bytes";
	return data;
}

/* XOR A / LD HL,base / LD BC,size-1 / LD DE,base+1 / LD (HL),A /
 * LDIR clears an entire area. Require an actual zero-filled image tail
 * and one entry through the setup. The BC operand is never a pointer. */
static unsigned
z80_workspace(com_image_t *image)
{
	const unsigned char *b = image->bytes;
	unsigned data = 0, first = 0, setup = 0;
	for (unsigned pc = com_origin; pc+13 <= image->end; ++pc) {
		if (image->width[pc] != 1 || b[pc] != 0xaf || b[pc+1] != 0x21 ||
		    b[pc+4] != 1 || b[pc+7] != 0x11 || b[pc+10] != 0x77 ||
		    b[pc+11] != 0xed || b[pc+12] != 0xb0) continue;
		unsigned base = b[pc+2] | (b[pc+3]<<8), n = b[pc+5] | (b[pc+6]<<8);
		if (base < pc+13 || !n || base+n+1 != image->end ||
		    base+1 != (unsigned)(b[pc+8] | (b[pc+9]<<8))) continue;
		unsigned i = pc+1;
		while (i < pc+13 && image->kind[i] == 1 && !image->label[i]) ++i;
		if (i != pc+13) continue;
		for (i = base; i < image->end && !b[i]; ++i) {}
		if (i != image->end || !z80_data(image, base, image->end, &data)) return 0;
		first = base;
		setup = pc;
		break;
	}
	if (!first) return 0;
	image->pointer[setup+1] = image->pointer[setup+7] = 1;
	image->note[setup+1] = "candidate zero-initialized storage; check LDIR bounds";
	image->note[setup+4] = image->note[setup+7] = NULL;

	/* SCCZ80 places a NUL-terminated literal pool immediately before
	 * storage. Only grow it back to a string actually passed on the stack. */
	unsigned pool = first, start = first;
	if (!b[first-1]) while (pool > com_origin && !image->kind[pool-1] && !image->note[pool-1]) {
		unsigned c = b[pool-1];
		if (c && (c < 32 || c > 126) && c != 9 && c != 10 && c != 13) break;
		--pool;
	}
	for (unsigned pc = com_origin; pc+3 < first; ++pc) {
		unsigned op = b[pc];
		if (image->kind[pc] != 1 || image->width[pc] != 3 ||
		    (op != 1 && op != 0x11 && op != 0x21) || pc == setup+4 ||
		    image->kind[pc+3] != 1) continue;
		unsigned at = b[pc+1] | (b[pc+2]<<8);
		int pushed = b[pc+3] == op+0xc4;
		if (at >= image->end || at < pool) continue;
		if (at < first) {
			/* A literal's terminating NUL also represents the empty string. */
			if (!pushed || (at > pool && b[at-1] && b[at])) continue;
			if (start > at) start = at;
		} else if (!pushed && !(op == 0x21 && (b[pc+3] == 0x36 || b[pc+3] == 0x7e ||
		    (pc+7 <= first && !memcmp(b+pc+3, "\xeb\xa7\xed\x52", 4)))) &&
		    !(op == 0x11 && pc+10 <= first && b[pc+3] == 0x2a &&
		    !memcmp(b+pc+6, "\x26\0\x19\x6e", 4))) continue;
		image->pointer[pc] = 1;
		image->note[pc] = "candidate storage or string pointer; verify use";
	}
	if (start < first) z80_data(image, start, first, &data);
	return data;
}

/* Look for a callee reading (HL), testing for zero and stepping by one
 * on the nonzero path. Allow register saves and a saved-HL BDOS call. */
static int
z80_reader(const com_image_t *image, unsigned pc)
{
	const unsigned char *b = image->bytes;
	if (pc < com_origin || pc >= image->end || image->kind[pc] != 1 || !image->width[pc]) return 0;
	for (unsigned n = 0; n < 4 && pc < image->end && (b[pc] & 0xcf) == 0xc5; ++n) ++pc;
	unsigned loop = pc;
	if (pc+7 > image->end || b[pc++] != 0x7e) return 0;
	if (b[pc] == 0xb7 || b[pc] == 0xa7) ++pc;
	else if ((b[pc] == 0xf6 || b[pc] == 0xfe) && !b[pc+1]) pc += 2;
	else return 0;
	if (pc+2 > image->end || b[pc] != 0x28 || image->width[pc] != 2) return 0;
	unsigned exit = pc+2+b[pc+1];
	pc += 2;
	if (exit >= image->end || exit > pc+32 || image->kind[exit] != 1 || !image->width[exit]) return 0;
	while (pc+3 < exit) {
		if (!image->width[pc]) return 0;
		if (b[pc] == 0x5f || b[pc] == 0x0e || b[pc] == 0x00) pc += image->width[pc];
		else if (pc+5 <= exit && !memcmp(b+pc, "\xe5\xcd\x05\x00\xe1", 5)) pc += 5;
		else return 0;
	}
	return pc+3 == exit && b[pc] == 0x23 && b[pc+1] == 0x18 &&
	    (int)exit + (signed char)b[pc+2] == (int)loop;
}

/* A formatter may write through HL before the following string reader.
 * Require the save, a witnessed write and a restore immediately before RET. */
static int
z80_writer(const com_image_t *image, unsigned pc)
{
	const unsigned char *b = image->bytes;
	if (pc < com_origin || pc >= image->end || image->kind[pc] != 1 ||
	    b[pc] != 0xe5 || image->width[pc] != 1) return 0;
	unsigned depth = 1, skip = 0;
	int write = 0;
	++pc;
	for (unsigned n = 0; n < 32 && pc < image->end; ++n) {
		if (image->kind[pc] != 1 || !image->width[pc]) return 0;
		unsigned op = b[pc];
		if (pc == skip && depth != 1) return 0;
		if (op == 0xe5) ++depth;
		else if (op == 0xe1) {
			if (--depth == 0) return write && pc >= skip && pc+1 < image->end &&
			    image->width[pc+1] == 1 && b[pc+1] == 0xc9;
		} else if (op == 0x28 && !skip && depth == 1) {
			skip = pc+2+b[pc+1];
			if (skip >= image->end || !image->width[skip]) return 0;
		} else if (op == 0x77) write = 1;
		else if (write) {
			if (op != 0xcd && op != 0x23 && !(op >= 0x40 && op <= 0x7f && op != 0x76))
				return 0;
		} else if ((op & 0xf8) != 0x78 && op != 0xe6 && op != 0x3e) return 0;
		pc += image->width[pc];
	}
	return 0;
}

/* Find LD HL,nn followed by a call consuming the pointer. The caller
 * may still be a tentative routine, so bound every read by its end. */
static unsigned
z80_string(const com_image_t *image, unsigned pc, unsigned end, int *writable)
{
	const unsigned char *b = image->bytes;
	*writable = 0;
	if (pc+6 > end || b[pc] != 0x21) return 0;
	unsigned at = b[pc+1] | (b[pc+2] << 8);
	if (at < com_origin || at >= image->end) return 0;
	pc += 3;
	for (unsigned i = 0; i < 4 && pc+3 <= end; ++i) {
		if (b[pc] == 0x3e) pc += 2;
		else if (b[pc] == 0x32) pc += 3;
		else if (b[pc] == 0xcd) {
			unsigned dest = b[pc+1] | (b[pc+2] << 8);
			if (z80_reader(image, dest)) return at;
			if (*writable || !z80_writer(image, dest)) return 0;
			*writable = 1;
			pc += 3;
		} else return 0;
	}
	return 0;
}

/* Try a complete run of skipped routines between a RET and known code.
 * Each must call established code. Keep tentative widths local until
 * every relative edge lands at the same stack depth on a boundary.
 * A string argument to a known reader can delimit a trailing data pool. */
static unsigned
z80_routines(com_image_t *image, unsigned first, unsigned end)
{
	enum { limit = 512 };
	unsigned char widths[limit] = {0}, depth[limit] = {0}, expected[limit] = {0};
	const unsigned char *b = image->bytes;
	if (end-first > limit || end == image->end || image->kind[end] != 1 ||
	    first == com_origin || image->kind[first-1] != 1 || image->width[first-1] != 1 ||
	    b[first-1] != 0xc9) return 0;
	unsigned pc = first, start = first, level = 1, farthest = first;
	int called = 0;
	while (pc < end) {
		zcom_instruction_t s;
		unsigned op = b[pc], offset = pc-first;
		if (pc == start && op != 0xcd && (op & 0xcf) != 0xc5) return 0;
		if (!zcom_decode(b+pc, end-pc, pc, &s)) return 0;
		for (unsigned i = 0; i < s.width; ++i)
			if (image->note[pc+i] || image->label[pc+i]) return 0;
		widths[offset] = (unsigned char)s.width;
		depth[offset] = (unsigned char)level;
		if (op == 0xcd) {
			if (s.address < com_origin || s.address >= image->end ||
			    image->kind[s.address] != 1 || !image->width[s.address]) return 0;
			called = 1;
		} else if (op == 0x10 || (op & 0xe7) == 0x20) {
			if (s.address < start || s.address >= end) return 0;
			unsigned at = s.address-first;
			if (expected[at] && expected[at] != level) return 0;
			expected[at] = (unsigned char)level;
			if (s.address > farthest) farthest = s.address;
		} else if (op == 0xc9) {
			if (level != 1 || !called) return 0;
			if (pc >= farthest) {
				start = pc+1;
				called = 0;
			} else if (!expected[offset+1]) return 0;
		} else if ((op & 0xcf) == 0xc5) {
			if (++level > 17) return 0;
		} else if ((op & 0xcf) == 0xc1) {
			if (--level == 0) return 0;
		} else if (op == 0x21) {
			int writable;
			unsigned at = z80_string(image, pc, end, &writable);
			if (at > pc && at < end) end = at;
		} else if (s.stop || s.transfer || s.store || (op & 0xc7) == 0xc0 ||
		    op == 0x2a || op == 0x3a ||
		    op == 0x31 || op == 0x33 || op == 0x3b || op == 0xf9 || op == 0xe3 ||
		    op == 0xdd || op == 0xfd || op == 0xed) return 0;
		pc += s.width;
	}
	if (start != end || farthest >= end) return 0;
	for (unsigned i = 0; i < end-first; ++i)
		if (expected[i] && expected[i] != depth[i]) return 0;
	memcpy(image->width+first, widths, end-first);
	memset(image->kind+first, 1, end-first);
	image->note[first] = "candidate uncalled routines; verify entries and stack balance";
	return end-first;
}

static unsigned
z80_strings(com_image_t *image)
{
	unsigned data = 0;
	for (unsigned pc = com_origin; pc < image->end; ++pc) {
		if (image->kind[pc] != 1 || image->width[pc] != 3 || image->bytes[pc] != 0x21) continue;
		int writable;
		unsigned at = z80_string(image, pc, image->end, &writable);
		if (!at) continue;
		unsigned end = at;
		for (; end < image->end && end-at < 4096; ++end) {
			unsigned c = image->bytes[end];
			if (!c || ((c < 32 || c > 126) && c != 10 && c != 13 && c != 9)) break;
		}
		if (end == at || end == image->end || image->bytes[end]) continue;
		++end;
		/* Count spare zero bytes only in a writable buffer bounded
		 * by a separately identified storage location. */
		if (writable) {
			unsigned next = end;
			while (next < image->end && next-end < 16 && !image->kind[next] &&
			    !image->bytes[next]) ++next;
			if (next < image->end && image->kind[next] == 2) end = next;
		}
		if (!z80_data(image, at, end, &data)) continue;
		image->pointer[pc] = 1;
		image->note[pc] = writable ? "candidate writable text buffer; verify capacity" :
		    "candidate zero-terminated string; verify reader and delimiter";
	}
	return data;
}

/* Match a complete single-entry sequence ending at JP (HL). The mask
 * bounds the doubled byte index to at most 32 two-byte entries. */
static unsigned
z80_table(const com_image_t *image, unsigned pc)
{
	if (pc < com_origin+14) return 0;
	unsigned first = pc-14;
	const unsigned char *b = image->bytes+first;
	static const unsigned char offsets[] = {0,2,3,4,6,9,10,11,12,13,14};
	if (b[0] != 0xe6 || !b[1] || b[1] > 31 || (b[1] & (b[1]+1)) ||
	    b[2] != 0x87 || b[3] != 0x6f || b[4] != 0x26 || b[5] ||
	    b[6] != 0x11 || b[9] != 0x19 || b[10] != 0x5e || b[11] != 0x23 ||
	    b[12] != 0x56 || b[13] != 0xeb) return 0;
	for (size_t j = 0; j < sizeof(offsets); ++j) {
		unsigned at = first+offsets[j];
		if (image->kind[at] != 1 || !image->width[at] || (j && image->label[at])) return 0;
	}
	return b[1]+1;
}

enum { z80_max_cases = 64 };

/* Validate all destinations before committing any pointer words. A
 * zero count denotes the address operand of an immediate pair load. */
static int
z80_entries(com_image_t *image, unsigned slot, unsigned stride, unsigned count,
    unsigned literal, unsigned *queue, unsigned *tail)
{
	unsigned dest[z80_max_cases], width[z80_max_cases];
	const unsigned char *b = image->bytes;
	/* A three-byte record starts with the key. Wider switch records
	 * start with the destination. Both formats end with a zero sentinel. */
	unsigned key = stride == 3;
	unsigned end = slot+stride*count+(stride > 3 ? 2 : key);
	if (count > z80_max_cases) return 0;
	if (count && (slot < com_origin || end > image->end)) return 0;
	for (unsigned at = slot; at < end; ++at)
		if (image->kind[at] || image->label[at] || image->note[at] || image->word_use[at]) return 0;
	for (unsigned j = 0; j < (count ? count : 1); ++j) {
		unsigned at = count ? slot+stride*j+key : literal;
		unsigned d = dest[j] = b[at] | (b[at+1]<<8);
		zcom_instruction_t s;
		if (d < com_origin || d >= image->end ||
		    !zcom_decode(b+d, image->end-d, d, &s) || (d < end && d+s.width > slot)) return 0;
		width[j] = s.width;
		if (image->kind[d]) {
			if (image->kind[d] != 1 || image->width[d] != s.width) return 0;
		} else for (unsigned k = 1; k < s.width; ++k)
			if (image->kind[d+k] || image->label[d+k]) return 0;
		for (unsigned k = 0; k < j; ++k)
			if (dest[k] != d && dest[k] < d+s.width && d < dest[k]+width[k]) return 0;
	}
	for (unsigned i = slot; i < end; ++i) {
		image->kind[i] = 2;
		image->width[i] = 1;
	}
	for (unsigned at = slot+key; at < slot+stride*count; at += stride) {
		image->kind[at] = image->kind[at+1] = 3;
		image->width[at] = 2;
		image->width[at+1] = 0;
	}
	for (unsigned j = 0; j < (count ? count : 1); ++j) {
		if (!image->label[dest[j]]) queue[(*tail)++] = dest[j];
		image->label[dest[j]] = 1;
	}
	return 1;
}

/* SCCZ80 switch helpers consume the return address. Each record holds
 * a destination and a 16- or 32-bit key. A zero destination falls through
 * to default code. Match the entire helper, including both loop edges. */
static unsigned
z80_switch(const com_image_t *image, unsigned dest)
{
	static const unsigned char word[] = {
		0xeb,0xe1,0x4e,0x23,0x46,0x23,0x78,0xb1,0x28,0x0c,0x7e,0x23,
		0xbb,0x7e,0x23,0x20,0xf1,0xba,0x20,0xee,0x60,0x69,0xe9
	};
	static const unsigned char longword[] = {
		0x4d,0x44,0xe1,0x7e,0x23,0xb6,0x23,0x28,0x1c,0x7e,0x23,0xb9,
		0x20,0x18,0x7e,0x23,0xb8,0x20,0x14,0x7e,0x23,0xbb,0x20,0x10,
		0x7e,0x23,0xba,0x20,0xe6,0x01,0xfb,0xff,0x09,0x7e,0x2b,0x6e,
		0x67,0xe9,0x23,0x23,0x23,0x18,0xd8
	};
	if (dest < com_origin || dest >= image->end) return 0;
	if (dest+sizeof(word) <= image->end && !memcmp(image->bytes+dest, word, sizeof(word))) return 4;
	if (dest+sizeof(longword) <= image->end &&
	    !memcmp(image->bytes+dest, longword, sizeof(longword))) return 6;
	return 0;
}

/* SCCZ80 format lookup compares a byte key and dispatches through the
 * following word with PUSH BC / RET. Recognize the complete search loop,
 * including the miss stride and the zero test, before reading any slots. */
static unsigned
z80_handler(com_image_t *image, unsigned pc, unsigned *queue, unsigned *tail)
{
	static const unsigned char output[] = {
		0x4f,0x7e,0xa7,0x28,0x0f,0xb9,0x20,0x07,0x23,0x4e,
		0x23,0x46,0xe1,0xc5,0xc9,0x23,0x23,0x23,0x18,0xed
	};
	static const unsigned char input[] = {
		0xeb,0x7e,0xa7,0x28,0x0f,0xb9,0x28,0x05,0x23,0x23,
		0x23,0x18,0xf4,0x23,0x4e,0x23,0x46,0xeb,0xc5,0xc9
	};
	const unsigned char *b = image->bytes;
	unsigned dest = b[pc+1] | (b[pc+2]<<8);
	if (b[pc] == 1) {
		/* The output callback removes two arguments, saves IX and
		 * invokes the worker with its stream argument in IX. */
		static const unsigned char args[] = {
			0xc5,0x01,0x01,0x00,0xc5,0x5e,0x23,0x56,0xd5,0x2b,0x2b,0x2b,0xe5,0xcd
		};
		static const unsigned char callee[] = {0xd1,0xe1,0xc1,0xd5,0xdd,0xe5,0xe5,0xdd,0xe1,0xcd};
		if (pc+3+sizeof(args)+2 > image->end || dest+sizeof(callee)+2 > image->end ||
		    memcmp(b+pc+3, args, sizeof(args)) || memcmp(b+dest, callee, sizeof(callee)) ||
		    !z80_entries(image, 0, 2, 0, pc+1, queue, tail)) return 0;
		image->pointer[pc] = 1;
		image->note[pc] = "candidate output callback; verify calling convention";
		return 0;
	}
	if (pc+3+sizeof(output) > image->end ||
	    !((b[pc] == 0x21 && !memcmp(b+pc+3, output, sizeof(output))) ||
	      (b[pc] == 0x11 && !memcmp(b+pc+3, input, sizeof(input))))) return 0;
	unsigned end = dest;
	while (end < image->end && b[end] && end-dest < 3*z80_max_cases) end += 3;
	if (end == dest || end >= image->end || b[end] ||
	    !z80_entries(image, dest, 3, (end-dest)/3, 0, queue, tail)) return 0;
	image->pointer[pc] = 1;
	image->note[pc] = "candidate keyed handler table; verify format dispatch";
	return end-dest+1;
}

/* Finish direct discovery before considering indirect edges. Validate
 * every slot and every first instruction before committing a table. */
static unsigned
z80_dispatch(com_image_t *image, unsigned pc, unsigned *queue, unsigned *tail)
{
	unsigned prefix = image->width[pc]-1;
	unsigned count = 0, slot = 0, load = pc-3-prefix;
	const unsigned char *b = image->bytes;
	if (image->label[pc]) return 0;
	/* LD BC,return / PUSH BC / LD L,(IX+n) / LD H,(IX+n+1) / JP (HL).
	 * Only the continuation is known. The callback remains indirect. */
	if (!prefix && pc >= com_origin+10 && image->width[pc-10] == 3 &&
	    b[pc-10] == 1 && b[pc-7] == 0xc5 && (b[pc-6] == 0xdd || b[pc-6] == 0xfd) &&
	    b[pc-5] == 0x6e && b[pc-3] == b[pc-6] && b[pc-2] == 0x66 &&
	    b[pc-4] != 127 && b[pc-1] == (unsigned char)(b[pc-4]+1) &&
	    (b[pc-9] | ((unsigned)b[pc-8]<<8)) == pc+1) {
		for (unsigned i = pc-9; i < pc; ++i)
			if (image->kind[i] != 1 || image->label[i]) return 0;
		if (!z80_entries(image, 0, 2, 0, pc-9, queue, tail)) return 0;
		image->pointer[pc-10] = 1;
		image->note[pc-10] = "candidate callback return address; verify stack balance";
		return 0;
	}
	if (load >= com_origin && image->kind[load] == 1 && image->width[load] == 3+prefix &&
	    (!prefix || b[load] == b[pc]) && (b[pc-3] == 0x21 || b[pc-3] == 0x2a)) {
		count = b[pc-3] == 0x2a;
		if (count) slot = b[pc-2] | (b[pc-1]<<8);
	} else {
		if (prefix || !(count = z80_table(image, pc))) return 0;
		load = pc-8;
		slot = b[load+1] | (b[load+2]<<8);
	}
	if (!z80_entries(image, slot, 2, count, pc-2, queue, tail)) return 0;
	if (count != 1) {
		image->pointer[load] = 1;
		image->note[load] = NULL;
	}
	image->note[pc] = "candidate indirect destinations; review runtime changes";
	return 2*count;
}

static int
discover_z80(com_image_t *image, FILE *map, FILE *diagnostics)
{
	unsigned *queue = malloc(2 * com_limit * sizeof(*queue));
	unsigned head = 0, tail = 0, code = 0, data = 0, pending = 0;
	if (!queue) return 0;
	unsigned *indirect = queue + com_limit;
	queue[tail++] = com_origin;
	image->label[com_origin] = 1;
	while (head < tail || pending) {
		if (head == tail) {
			unsigned at = indirect[--pending];
			data += image->width[at] == 3 ? z80_handler(image, at, queue, &tail) :
			    z80_dispatch(image, at, queue, &tail);
			continue;
		}
		unsigned pc = queue[head++], previous = 0;
		while (pc < image->end) {
			zcom_instruction_t s;
			if (image->kind[pc]) {
				if (image->kind[pc] != 1) image->note[pc] = "control flow conflicts with a candidate pointer table";
				else if (!image->width[pc]) image->note[pc] = "control flow enters a Z80 operand";
				/* A newly discovered entry at CALL 5 can bypass a
				 * previously decoded LD C,0. Resume after the call. */
				else if (!previous && image->width[pc] == 3 &&
				    !memcmp(image->bytes+pc, "\xcd\x05\0", 3)) {
					previous = pc;
					pc += 3;
					continue;
				}
				break;
			}
			if (!zcom_decode(image->bytes+pc, image->end-pc, pc, &s)) {
				image->note[pc] = "unsupported or truncated Z80 instruction; review CPU and boundary";
				break;
			}
			unsigned i = 0;
			while (i < s.width && !image->kind[pc+i]) ++i;
			if (i != s.width) {
				image->note[pc] = "overlapping Z80 instructions; review code boundary";
				break;
			}
			memset(image->kind+pc, 1, s.width);
			image->width[pc] = (unsigned char)s.width;
			code += s.width;
			if (s.transfer) {
				unsigned dest = s.address;
				if (dest >= com_origin && dest < image->end) {
					if (!image->label[dest]) queue[tail++] = dest;
					image->label[dest] = 1;
				} else if (dest && dest != 5)
					image->note[pc] = "external transfer; review entry";
			}
			unsigned stride = image->bytes[pc] == 0xcd ? z80_switch(image, s.address) : 0;
			if (stride) {
				unsigned first = pc+s.width, end = first;
				while (end+2 <= image->end && end-first < z80_max_cases*stride &&
				    (image->bytes[end] || image->bytes[end+1])) end += stride;
				zcom_instruction_t next;
				if (end == first || end+2 >= image->end || image->bytes[end] || image->bytes[end+1] ||
				    !zcom_decode(image->bytes+end+2, image->end-end-2, end+2, &next) ||
				    !z80_entries(image, first, stride, (end-first)/stride, 0, queue, &tail)) {
					image->note[pc] = "unresolved inline switch; review table and default code";
					break;
				}
				image->note[pc] = "candidate inline switch; verify keys and destinations";
				data += end+2-first;
				pc = end+2;
				previous = 0;
				continue;
			}
			if (s.literal && s.address >= com_origin && s.address <= image->end) {
				image->note[pc] = "possible pointer load; add ptr only for addresses";
				if (s.width == 3 && image->bytes[pc] != 0x31)
					indirect[pending++] = pc;
			}
			if (s.store) {
				image->word_use[s.address] = 1;
				if (s.word) image->word_use[(s.address+1)&65535] = 1;
			}
			if (s.indirect) {
				image->note[pc] = "indirect jump; review targets";
				indirect[pending++] = pc;
			}
			if (s.stop || (image->bytes[pc] == 0xcd &&
			    (!s.address || exit_stub(image, s.address) ||
			    (!image->label[pc] && exit_stub(image, previous))))) break;
			previous = pc;
			pc += s.width;
			if (pc == image->end) image->note[pc-s.width] = "execution falls beyond image";
		}
	}
	free(queue);
	port_hazards(image);
	data += z80_storage(image);
	data += z80_dos_stub(image);
	data += z80_parameters(image);
	data += z80_workspace(image);
	for (unsigned pc = com_origin; pc < image->end;) {
		if (image->kind[pc]) { ++pc; continue; }
		unsigned first = pc;
		while (pc < image->end && !image->kind[pc]) ++pc;
		code += z80_routines(image, first, pc);
	}
	data += z80_strings(image);
	sccz80_t crt;
	if (sccz80_match(&crt, image->bytes, image->width, image->kind, com_origin, image->end) &&
	    z80_data(image, crt.modes, crt.modes+4, &data)) {
		for (unsigned pc = crt.resume; pc < image->end;) {
			if (image->kind[pc]) { ++pc; continue; }
			unsigned first = pc;
			while (pc < image->end && !image->kind[pc]) ++pc;
			if (pc == image->end || image->kind[pc] != 1 || !image->width[pc] ||
			    pc-first > 6 || memchr(image->label+first,1,pc-first)) continue;
			unsigned j = first;
			while (j < pc && !image->note[j]) ++j;
			if (j != pc || !sccz80_prefix(image->bytes, image->kind, image->width,
			    first, pc, image->end)) continue;
			unsigned char widths[6] = {0};
			for (j = first; j < pc;) {
				zcom_instruction_t op;
				if (!zcom_decode(image->bytes+j, pc-j, j, &op)) break;
				widths[j-first] = (unsigned char)op.width;
				j += op.width;
			}
			if (j != pc) continue;
			memcpy(image->width+first, widths, pc-first);
			memset(image->kind+first, 1, pc-first);
			image->note[first] = "candidate SCCZ80 helper; verify entry and calling convention";
			code += pc-first;
		}
		for (unsigned i = 0; i < 3; ++i) {
			image->pointer[crt.pointers[i]] = 1;
			image->note[crt.pointers[i]] = "SCCZ80 startup pointer; verify mode strings and argv";
		}
		fprintf(diagnostics, "xlt88: SCCZ80 console candidate; review exit bytes %04x..%04x as data before --sccz80-console\n",
		    crt.restore, crt.resume-1);
	}
	return write_map(image, map, diagnostics, code, data, 0);
}

/* A bounded work list follows direct transfers and literal/initial-pointer
 * candidates. Bytes not reached remain unknown: they may contain indirect
 * entries or tables. Call continuations and inferred data need review too;
 * balanced calls and unchanged initial pointers are not whole-program proofs. */
static int
discover(com_image_t *image, FILE *map, FILE *diagnostics)
{
	com_entry_t *queue = malloc(com_limit * sizeof(*queue));
	unsigned char *queued = calloc(com_limit, 1);
	unsigned head = 0, tail = 0, code = 0, data = 0;
	if (!queue || !queued) { free(queue); free(queued); return 0; }
	queue[tail].pc = com_origin;
	com_hint_init(&queue[tail++].hint);
	queued[com_origin] = 1;
	while (head < tail) {
		unsigned pc = queue[head].pc;
		com_hint_t hint = queue[head++].hint;
		while (pc < image->end) {
			com_instruction_t instruction;
			unsigned op = image->bytes[pc], width, i, destination = 0;
			int transfer = direct_transfer(op);
			if (image->kind[pc]) {
				if (!image->width[pc]) image->note[pc] = "control flow enters an instruction operand; resolve overlapping code";
				else if (image->kind[pc] == 2 || image->kind[pc] == 3) image->note[pc] = "control flow conflicts with inferred data; review the classification";
				break;
			}
			if (!decode(image->bytes + pc, &instruction) || instruction.width > image->end - pc) {
				image->note[pc] = "reachable invalid or truncated 8080 instruction; check CPU dialect and code boundary";
				break;
			}
			width = instruction.width;
			for (i = 0; i < width && !image->kind[pc+i]; ++i) {}
			if (i != width) {
				image->note[pc] = "instruction overlaps another discovered path; resolve code boundary";
				break;
			}
			image->width[pc] = (unsigned char)width;
			for (i = 0; i < width; ++i) image->kind[pc+i] = 1;
			code += width;
			if (width == 3) destination = image->bytes[pc+1] | (image->bytes[pc+2] << 8);
			if (transfer && op != 0xc3 && destination >= com_origin && destination < image->end && !queued[destination]) {
				queue[tail].pc = destination;
				if (op == 0xcd || (op & 7) == 4) com_hint_init(&queue[tail].hint);
				else queue[tail].hint = hint;
				++tail;
				queued[destination] = 1;
			}
			if (transfer && destination != 0 && destination != 5 &&
			    (destination < com_origin || destination >= image->end))
				image->note[pc] = "transfer outside image; supply missing code or port the external entry";
			if ((op & 0xcf) == 1 && destination >= com_origin)
				image->note[pc] = "LXI may load an address; add ptr here if it is a pointer, otherwise retain the numeric constant";
			if (op == 0xe9) image->note[pc] = "PCHL destination unknown; classify indirect entries and pointer tables";
			if (op == 0xe3) image->note[pc] = "XTHL may access inline return-address data; review call fall-through classification";
			if (op >= 0xcf && (op & 7) == 7) image->note[pc] = "RST monitor service requires a manual port";
			int candidate = com_hint_step(&hint, image->bytes + pc);
			if (candidate >= com_origin && (unsigned)candidate < image->end) {
				image->label[candidate] = 1;
				if (!queued[candidate]) {
					queue[tail].pc = (unsigned)candidate;
					queue[tail].hint = hint;
					if (op != 0xe9 && queue[tail].hint.depth) --queue[tail].hint.depth;
					++tail;
					queued[candidate] = 1;
				}
				image->note[pc] = "candidate indirect entry recovered from literals/stack; verify balanced calls and absence of stack aliasing";
			}
			if (op == 0xcd) {
				unsigned budget = 256;
				int advance = return_adjust(image, destination, 0, &budget);
				unsigned skipped = 0;
				int word = 0, indirect = inline_target(image, destination, pc+width, &skipped, &word);
				int inferred = indirect != -1 && advance < 0;
				if (inferred) advance = (int)skipped;
				if (advance > 0 && (unsigned)advance <= image->end-pc-width) {
					unsigned end = pc + width + (unsigned)advance;
					for (i = pc+width; i < end && !image->kind[i] && !queued[i]; ++i) {}
					if (i == end) {
						for (i = pc+width; i < end; ++i) { image->kind[i] = 2; image->width[i] = 1; }
						if (word && advance == 2 && ((unsigned)indirect < pc+width || (unsigned)indirect >= end) &&
						    (!image->kind[indirect] || (image->kind[indirect] == 1 && image->width[indirect]))) {
							image->kind[end-2] = image->kind[end-1] = 3;
							image->width[end-2] = 2;
							image->width[end-1] = 0;
						}
						data += (unsigned)advance;
						image->note[pc] = "callee advances its return address; inline bytes follow and require a native port";
						if (inferred) image->note[pc] = "candidate inline arguments inferred assuming balanced calls; review continuation and native port";
						if (indirect >= 0) {
							image->note[pc] = "callee reads an inline jump target; candidate entry and continuation require a native port";
							image->label[indirect] = 1;
							if (!queued[indirect]) {
								queue[tail].pc = (unsigned)indirect;
								com_hint_init(&queue[tail++].hint);
								queued[indirect] = 1;
							}
						}
						width += (unsigned)advance;
					}
				}
			}
			if (op == 0xc3 && destination >= com_origin && destination < image->end) {
				pc = destination;
				continue;
			}
			if (op == 0xc3 || op == 0xc9 || op == 0xe9 || op == 0x76 ||
			    (op >= 0xc7 && (op & 7) == 7) || (op == 0xcd && !destination)) break;
			pc += width;
			if (pc == image->end) image->note[pc-width] = "execution falls beyond image; review missing code or termination";
		}
		/* An initialized dispatch slot may be replaced before it is used.
		 * Follow explicit LXI H / SHLD writes to proven indirect words, not
		 * arbitrary constants that merely resemble code addresses. Repeat
		 * after newly reached paths, with each entry queued at most once. */
		if (head == tail) {
			data += indirect_entries(image, queue, &tail, queued);
			for (unsigned at = com_origin; at+5 < image->end; ++at) {
				unsigned entry, slot;
				if (image->kind[at] != 1 || image->width[at] != 3 || image->bytes[at] != 0x21 ||
				    image->kind[at+3] != 1 || image->width[at+3] != 3 || image->bytes[at+3] != 0x22) continue;
				entry = image->bytes[at+1] | (image->bytes[at+2] << 8);
				slot = image->bytes[at+4] | (image->bytes[at+5] << 8);
				if (image->word_use[slot] != com_jump || !valid_entry(image, entry, slot)) continue;
				image->pointer[at] = 1;
				image->label[entry] = 1;
				image->note[at] = "address stored into indirect pointer; candidate destination recovered, review other writes";
				enqueue(queue, &tail, queued, entry, 0);
			}
		}
	}
	free(queue);
	free(queued);
	/* Add candidate relocations only for values actually used as addresses.
	 * Unknown out-of-image storage remains numeric until layout is supplied. */
	for (unsigned pc = com_origin; pc+2 < image->end; ++pc) {
		unsigned address, consumer = 0;
		if (image->kind[pc] != 1 || image->width[pc] != 3) continue;
		if ((image->bytes[pc] & 0xcf) != 1) continue;
		address = image->bytes[pc+1] | (image->bytes[pc+2] << 8);
		if (address < com_origin || address > image->end ||
		    (address < image->end && image->kind[address] == 1 && !image->width[address])) continue;
		int use = com_ptr_used(image->bytes, image->kind, image->width, image->end, pc, &consumer);
		if (use) {
			if (use == com_message) data += data_range(image, address, 0, 1);
			else if (use == com_memory)
				data += data_range(image, address, com_scan_end(image->bytes, image->kind,
				    image->width, image->end, pc), 0);
			image->pointer[pc] = 1;
			image->label[address] = 1;
			image->note[pc] = "LXI used as address; candidate ptr annotation added, review other uses and aliasing";
		}
	}
	/* A high-byte reference requires its own label. A single DW cannot
	 * express it. Leave both bytes for review instead of emitting a map
	 * that rejects its own address when supplied back to the reader. */
	for (unsigned pc = com_origin; pc < image->end; ++pc) {
		if (image->kind[pc] != 1 || image->width[pc] != 3 ||
		    (image->bytes[pc] & 0xcf) == 1) continue;
		unsigned address = image->bytes[pc+1] | (image->bytes[pc+2] << 8);
		image->label[address] = 1;
	}
	for (unsigned slot = com_origin; slot < image->end; ++slot) {
		if (!image->word_use[slot]) continue;
		if (image->label[slot+1]) {
			image->kind[slot] = image->kind[slot+1] = 0;
			image->width[slot] = 0;
			image->note[slot] = "pointer high byte separately referenced; review split relocation";
			data -= 2;
		} else if (image->word_use[slot] == com_message) {
			unsigned address = image->bytes[slot] | (image->bytes[slot+1] << 8);
			data += data_range(image, address, 0, 1);
		}
	}
	unsigned padding = variable_page(image);
	if (padding) data += image->end - ((image->end - 1) & ~255u);
	port_hazards(image);
	return write_map(image, map, diagnostics, code, data, padding);
}

/* Text is a lossless presentation choice, never evidence of data ownership.
 * Require four printable ASCII bytes; controls and quotes remain numeric so
 * the recovered source is portable across the supported assembler dialects. */
static void
write_bytes(FILE *output, const unsigned char *bytes, unsigned size)
{
	for (unsigned i = 0; i < size;) {
		unsigned end = i;
		while (end < size && bytes[end] >= 32 && bytes[end] <= 126 && bytes[end] != '\'') ++end;
		if (i) fputc(',', output);
		if (end-i >= 4) {
			fputc('\'', output);
			while (i < end) fputc(bytes[i++], output);
			fputc('\'', output);
		} else fprintf(output, "%u", bytes[i++]);
	}
}

static int
read_image(FILE *binary, FILE *map, FILE *draft, source_program_t *source, FILE *diagnostics, int z80, int console)
{
	sccz80_t crt;
	com_image_t *image = calloc(1, sizeof(*image));
	FILE *flat = NULL;
	int result = 0;
	unsigned pc = com_origin;
	size_t size;
	if (!image) return 0;
	size = fread(image->bytes + com_origin, 1, com_limit - com_origin, binary);
	image->end = com_origin + (unsigned)size;
	if (!size || ferror(binary) || fgetc(binary) != EOF || ferror(binary)) {
		fputs("xlt88: COM image must contain 1..65280 bytes\n", diagnostics);
		goto done;
	}
	if (draft) {
		if (!(z80 ? discover_z80(image, draft, diagnostics) : discover(image, draft, diagnostics))) goto done;
	} else if (!read_map(map, image, diagnostics)) goto done;
	/* Establish every boundary before resolving direct addresses. Never decode
	 * bytes marked as data, and never let an instruction cross an annotation. */
	for (; !draft && pc < image->end;) {
		com_instruction_t instruction;
		unsigned width = image->kind[pc] == 3 ? 2 : 1;
		if (!image->kind[pc]) goto invalid;
		if (image->kind[pc] == 1 && z80) {
			zcom_instruction_t z;
			if (!zcom_decode(image->bytes+pc, image->end-pc, pc, &z)) {
				fprintf(diagnostics, "xlt88: COM %04x: unsupported or truncated Z80 instruction\n", pc);
				goto done;
			}
			if (image->pointer[pc] && !z.literal) goto invalid;
			width = z.width;
		} else if (image->kind[pc] == 1) {
			if (!decode(image->bytes + pc, &instruction)) goto invalid;
			width = instruction.width;
		}
		if (width > image->end - pc) goto invalid;
		for (unsigned i = 0; i < width; ++i) {
			if (image->kind[pc+i] != image->kind[pc] || (i && image->pointer[pc+i])) goto invalid;
		}
		if (image->pointer[pc] && (image->kind[pc] != 1 || (!z80 && (image->bytes[pc] & 0xcf) != 1))) goto invalid;
		image->width[pc] = (unsigned char)width;
		pc += width;
	}
	if (!draft && image->kind[com_origin] != 1) { pc = com_origin; goto invalid; }
	if (console) {
		if (!sccz80_match(&crt, image->bytes, image->width, image->kind, com_origin, image->end)) {
			fputs("xlt88: SCCZ80 console startup, exit or unique gateway not recognized\n", diagnostics);
			goto done;
		}
		for (pc = crt.modes; pc < crt.modes+4; ++pc) if (image->kind[pc] != 2) goto invalid;
		for (pc = crt.restore; pc < crt.resume; ++pc) if (image->kind[pc] != 2) goto invalid;
		for (unsigned i = 0; i < 3; ++i) image->pointer[crt.pointers[i]] = 1;
	}
	if (!draft && memchr(image->kind, 5, image->end)) {
		if (z80) {
			fputs("xlt88: Z80 COM maps require explicit storage instead of gaps\n", diagnostics);
			goto done;
		}
		int use = com_gap_use(image->bytes, image->kind, image->width, image->end);
		if (use >= 0) {
			fprintf(diagnostics, "xlt88: COM %04x: computed address reaches a mapped gap; review storage\n",
			    (unsigned)use);
			goto done;
		}
	}
	port_hazards(image);
	image->label[com_origin] = 1;
	/* Label referenced code boundaries only. Inventing a label at every
	 * instruction would introduce false entry points for existing analyses. */
	for (pc = com_origin; pc < image->end; pc += image->width[pc]) {
		int reference = image->kind[pc] == 3 || image->pointer[pc];
		unsigned operand = pc, address = 0;
		int transfer = 0, word = 0;
		if (image->kind[pc] == 1 && z80) {
			zcom_instruction_t z;
			if (!zcom_decode(image->bytes+pc, image->end-pc, pc, &z)) goto invalid;
			reference |= !z.literal && strchr(z.text, '@') != NULL;
			address = z.address;
			transfer = z.transfer;
			word = z.word;
		} else {
			if (image->kind[pc] == 1) {
				com_instruction_t instruction;
				decode(image->bytes + pc, &instruction);
				reference |= instruction.reference;
				++operand;
				transfer = direct_transfer(image->bytes[pc]);
				word = image->bytes[pc] == 0x22 || image->bytes[pc] == 0x2a;
			}
			if (reference) address = image->bytes[operand] | (image->bytes[operand+1] << 8);
		}
		if (reference) {
			char text[32];
			if (z80 && !draft && transfer && address != 0 && address != 5 &&
			    (address < com_origin || address >= image->end)) goto invalid;
			if (!draft && image->kind[pc] == 1 && !image->pointer[pc] &&
			    address >= com_origin && address <= image->end) {
				if (address == image->end || (transfer && image->kind[address] != 1)) goto invalid;
				if (word && (address + 1 >= image->end || image->kind[address+1] == 5)) goto invalid;
			}
			int byte_read = z80 && image->kind[pc] == 1 && image->bytes[pc] == 0x3a;
			if (!address_text(image, address, byte_read, text)) {
				if (!draft) goto invalid;
				image->note[pc] = "address points inside an instruction; numeric operand retained for review";
				continue;
			}
			if (address >= com_origin && address <= image->end) image->label[address] = 1;
		}
	}
	if (console && (memchr(image->label+crt.stack, 1, 11) ||
	    memchr(image->label+crt.tail, 1, 5) || image->label[crt.gateway])) {
		fputs("xlt88: reference enters replaced SCCZ80 startup or gateway\n", diagnostics);
		goto done;
	}
	flat = tmpfile();
	if (!flat) goto done;
	fputs(" org 100h\n", flat);
	if (draft) fputs(" ; XLT88 TODO: discovery draft only; review map, pointers and code/data boundaries before translation\n", flat);
	for (pc = com_origin; pc < image->end;) {
		char operand[32];
		unsigned width = image->width[pc];
		if (console) {
			unsigned next = sccz80_replace(flat, pc, &crt);
			if (next != pc) { pc = next; continue; }
		}
		/* A reviewed zero-filled gap expresses an original fixed origin.
		 * Do not carry its padding into expanded native code. */
		if (image->kind[pc] == 5) {
			while (pc < image->end && image->kind[pc] == 5) ++pc;
			fprintf(flat, " org %u\n", pc);
			continue;
		}
		int bytes = image->kind[pc] == 2 || image->kind[pc] == 4;
		/* Keep byte runs compact without hiding any referenced address, note
		 * or classification boundary. Per-byte labels burden all downstream
		 * analyses and add no information for unreferenced literal storage. */
		if (bytes) {
			while (width < 16 && pc + width < image->end &&
			    image->kind[pc+width] == image->kind[pc] &&
			    !image->label[pc+width] && !image->note[pc+width]) ++width;
			/* Continue a printable run rather than cutting words every sixteen
			 * bytes. Bound line length for the original CP/M assemblers. */
			while (width >= 16 && width < 64 && pc+width < image->end &&
			    image->bytes[pc+width-1] >= 32 && image->bytes[pc+width-1] <= 126 &&
			    image->bytes[pc+width] >= 32 && image->bytes[pc+width] <= 126 &&
			    image->kind[pc+width] == image->kind[pc] &&
			    !image->label[pc+width] && !image->note[pc+width]) ++width;
		}
		/* Include notes on operand bytes too when a competing path lands there. */
		for (unsigned i = 0; i < width; ++i)
			if (image->note[pc+i]) fprintf(flat, " ; XLT88 TODO: COM %04x: %s\n", pc+i, image->note[pc+i]);
		if (image->hazard[pc]) write_hazards(flat, image, pc, " ; XLT88 TODO: ");
		if (image->kind[pc] == 4 && (pc == com_origin || image->kind[pc-1] != 4))
			fprintf(flat, " ; XLT88 TODO: COM %04x: unknown region follows; DB preserves bytes without classifying them as data\n", pc);
		if (image->label[pc] || (image->kind[pc] != 1 &&
		    (pc == com_origin || image->kind[pc-1] != image->kind[pc] ||
		    image->kind[pc] == 3 || image->note[pc]))) fprintf(flat, "l%04x: ", pc);
		else fputc(' ', flat);
		if (bytes) {
			fputs("db ", flat);
			write_bytes(flat, image->bytes+pc, width);
		}
		else if (image->kind[pc] == 3) {
			unsigned address = image->bytes[pc] | (image->bytes[pc+1] << 8);
			if (!address_text(image, address, 0, operand)) goto invalid;
			fprintf(flat, "dw %s", operand);
		} else if (z80) {
			zcom_instruction_t z;
			if (!zcom_decode(image->bytes+pc, image->end-pc, pc, &z)) goto invalid;
			char *at = strchr(z.text, '@');
			if (!at) fputs(z.text, flat);
			else {
				*at = 0;
				if ((z.literal && !image->pointer[pc]) ||
				    !address_text(image, z.address, image->bytes[pc] == 0x3a, operand))
					snprintf(operand, sizeof(operand), "%u", z.address);
				fprintf(flat, "%s%s%s", z.text, operand, at+1);
			}
		} else {
			com_instruction_t instruction;
			decode(image->bytes + pc, &instruction);
			fputs(instruction.text, flat);
			if (width > 1) {
				unsigned value = image->bytes[pc+1];
				if (width == 3) value |= image->bytes[pc+2] << 8;
				if (instruction.reference || image->pointer[pc]) {
					if (!address_text(image, value, 0, operand)) {
						if (!draft) goto invalid;
						snprintf(operand, sizeof(operand), "%u", value);
					}
				} else snprintf(operand, sizeof(operand), "%u", value);
				fprintf(flat, "%s%s", instruction.text[strlen(instruction.text)-1] == ',' ? "" : " ", operand);
			}
		}
		fputc('\n', flat);
		pc += width;
	}
	if (image->label[image->end]) fprintf(flat, "l%04x:\n", image->end);
	if (console) sccz80_finish(flat);
	fputs(" end\n", flat);
	if (ferror(flat)) goto done;
	rewind(flat);
	result = source_read(z80 ? &z80_dialect : &asm80_dialect, flat, NULL, source);
	goto done;
invalid:
	fprintf(diagnostics, "xlt88: COM address %04x: unclassified byte, invalid opcode, split instruction or invalid pointer boundary\n", pc);
done:
	if (flat) fclose(flat);
	free(image);
	return result;
}

int
com_read(FILE *binary, FILE *map, source_program_t *source, FILE *diagnostics)
{
	return read_image(binary, map, NULL, source, diagnostics, 0, 0);
}

int
com_analyze(FILE *binary, FILE *draft, source_program_t *source, FILE *diagnostics)
{
	return read_image(binary, NULL, draft, source, diagnostics, 0, 0);
}

int
zcom_read(FILE *binary, FILE *map, FILE *draft, source_program_t *source, FILE *diagnostics)
{
	return read_image(binary, map, draft, source, diagnostics, 1, 0);
}

int
sccz80_read(FILE *binary, FILE *map, source_program_t *source, FILE *diagnostics)
{
	return read_image(binary, map, NULL, source, diagnostics, 1, 1);
}
