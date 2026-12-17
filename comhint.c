#include "comhint.h"

static int
pair_value(const com_hint_t *state, unsigned pair)
{
	unsigned reg = pair * 2;
	return pair < 3 && state->reg[reg] >= 0 && state->reg[reg+1] >= 0 ?
	    (state->reg[reg] << 8) | state->reg[reg+1] : -1;
}

static void
set_pair(com_hint_t *state, unsigned pair, int value)
{
	if (pair < 3) {
		state->reg[pair*2] = value < 0 ? -1 : (value >> 8) & 255;
		state->reg[pair*2+1] = value < 0 ? -1 : value & 255;
	}
}

void
com_hint_init(com_hint_t *state)
{
	for (unsigned i = 0; i < 8; ++i) state->reg[i] = -1;
	state->depth = 0;
}

/* Read literals only from the bounded inline argument window supplied by the
 * caller. This does not treat arbitrary program memory as immutable storage. */
int
com_hint_read(com_hint_t *state, const unsigned char *bytes,
    const unsigned char *image, unsigned first, unsigned last)
{
	unsigned op = bytes[0];
	int address = pair_value(state, 2);
	if (op >= 0x40 && op < 0x80 && op != 0x76 && (op & 7) == 6 &&
	    address >= (int)first && address < (int)last) {
		state->reg[(op >> 3) & 7] = image[address];
		return 1;
	}
	return 0;
}

/* Called only for a validated, complete 8080 instruction. Keep literal values
 * through straight-line code and tail jumps. Indirect memory is never read as
 * a constant: writes, relocation and runtime OS state may change it. */
int
com_hint_step(com_hint_t *state, const unsigned char *bytes)
{
	unsigned op = bytes[0], reg = (op >> 3) & 7, pair = (op >> 4) & 3;
	int value;
	if (op == 0xc9 || (op >= 0xc0 && (op & 7) == 0))
		return state->depth ? state->stack[state->depth-1] : -1;
	if (op == 0xe9) return pair_value(state, 2);
	if (op == 0xcd || (op >= 0xc0 && (op & 7) == 4)) {
		for (unsigned i = 0; i < 8; ++i) state->reg[i] = -1;
	} else if (op == 0xf9 || op == 0x31 || op == 0x33 || op == 0x3b) state->depth = 0;
	else if (op < 0x40 && (op & 15) == 1) set_pair(state, pair, bytes[1] | (bytes[2] << 8));
	else if (op < 0x40 && ((op & 15) == 3 || (op & 15) == 11)) {
		value = pair_value(state, pair);
		set_pair(state, pair, value < 0 ? -1 : (value + ((op & 15) == 3 ? 1 : -1)) & 65535);
	} else if (op < 0x40 && (op & 15) == 9) {
		value = pair_value(state, pair);
		int hl = pair_value(state, 2);
		set_pair(state, 2, value < 0 || hl < 0 ? -1 : (value + hl) & 65535);
	} else if (op >= 0x40 && op < 0x80 && op != 0x76) {
		if (reg != 6) state->reg[reg] = (op & 7) == 6 ? -1 : state->reg[op & 7];
	} else if (op < 0x40 && (op & 7) == 6) {
		if (reg != 6) state->reg[reg] = bytes[1];
	} else if (op < 0x40 && ((op & 7) == 4 || (op & 7) == 5)) {
		if (reg != 6 && state->reg[reg] >= 0)
			state->reg[reg] = (state->reg[reg] + ((op & 7) == 4 ? 1 : -1)) & 255;
	} else if (op >= 0xc0 && (op & 15) == 5) {
		if (state->depth == 16) state->depth = 0;
		else state->stack[state->depth++] = pair_value(state, pair);
	} else if (op >= 0xc0 && (op & 15) == 1) {
		value = state->depth ? state->stack[--state->depth] : -1;
		if (pair == 3) state->reg[7] = -1;
		else set_pair(state, pair, value);
	} else if (op == 0xeb) {
		value = pair_value(state, 1);
		set_pair(state, 1, pair_value(state, 2)); set_pair(state, 2, value);
	} else if (op == 0xe3) {
		value = state->depth ? state->stack[state->depth-1] : -1;
		if (state->depth) state->stack[state->depth-1] = pair_value(state, 2);
		set_pair(state, 2, value);
	} else if (op == 0x2a) set_pair(state, 2, -1);
	else if ((op >= 0x80 && op < 0xc0) || (op >= 0xc0 && (op & 7) == 6) ||
	    op == 0x0a || op == 0x1a || op == 0x3a || op == 0xdb ||
	    op == 7 || op == 15 || op == 23 || op == 31 || op == 0x27 || op == 0x2f)
		state->reg[7] = -1;
	return -1;
}

static int
bdos_pointer(int fn)
{
	return fn == 9 || fn == 10 || fn == 26 || (fn >= 15 && fn <= 23) ||
	    fn == 30 || (fn >= 33 && fn <= 36) || fn == 40;
}

/* Replay from literal definitions so a previously decoded branch target
 * is also checked with the incoming values of later paths. Inspect the
 * address before an instruction such as MOV H,M replaces its own base. */
static int
gap_path(const unsigned char *bytes, const unsigned char *kind,
    const unsigned char *width, unsigned end, unsigned pc, com_hint_t state,
    int sp, unsigned *budget)
{
	while (*budget && pc >= 0x100 && pc < end && kind[pc] == 1 && width[pc]) {
		unsigned op = bytes[pc], reg = (op >> 3) & 7;
		int call = op == 0xcd || (op & 0xc7) == 0xc4;
		int address = -1;
		--*budget;
		if (op == 0x76) break;
		/* The saved-register history is not a physical stack pointer.
		 * A call lowers SP only on the path into the callee. */
		if (op == 0x31) sp = bytes[pc+1] | (bytes[pc+2] << 8);
		else if (op == 0xf9) sp = pair_value(&state, 2);
		else if (sp >= 0 && (op == 0x33 || op == 0x3b))
			sp = (sp + (op == 0x33 ? 1 : -1)) & 65535;
		int taken_sp = sp;
		if (sp >= 0) {
			int push = (op & 0xcf) == 0xc5, pop = (op & 0xcf) == 0xc1;
			int store = push || call || (op & 0xc7) == 0xc7;
			int ret = op == 0xc9 || (op & 0xc7) == 0xc0;
			if (store || pop || ret || op == 0xe3) {
				if (store) taken_sp = (sp - 2) & 65535;
				for (unsigned i = 0; i < 2; ++i) {
					unsigned at = (taken_sp + i) & 65535;
					if (at >= 0x100 && at < end && kind[at] == 5) return (int)pc;
				}
				if (push) sp = taken_sp;
				if (pop) sp = (sp + 2) & 65535;
			}
		}
		if ((op >= 0x40 && op < 0xc0 && ((op & 7) == 6 || (op < 0x80 && reg == 6))) ||
		    op == 0x34 || op == 0x35 || op == 0x36 || op == 0xf9 || op == 0xe9)
			address = pair_value(&state, 2);
		else if (op == 2 || op == 0x0a || op == 0x12 || op == 0x1a)
			address = pair_value(&state, op >> 4);
		if (op == 0xc3 || call || (op & 0xc7) == 0xc2) {
			unsigned dest = bytes[pc+1] | (bytes[pc+2] << 8);
			if (dest == 5) {
				if (bdos_pointer(state.reg[1])) address = pair_value(&state, 1);
			} else if (op == 0xc3) {
				pc = dest;
				continue;
			} else {
				com_hint_t taken = state;
				if (call) taken.depth = 0;
				/* A taken loop must leave budget for its exit. */
				unsigned share = *budget / 2, left = share;
				int use = gap_path(bytes, kind, width, end, dest, taken, taken_sp, &left);
				*budget -= share - left;
				if (use >= 0) return use;
			}
		}
		if (address >= 0x100 && (unsigned)address < end && kind[address] == 5) return (int)pc;
		if (op == 0xc3 || op == 0xc9 || op == 0xe9 || (op >= 0xc0 && (op & 7) == 7)) break;
		com_hint_step(&state, bytes+pc);
		pc += width[pc];
	}
	return -1;
}

int
com_gap_use(const unsigned char *bytes, const unsigned char *kind,
    const unsigned char *width, unsigned end)
{
	for (unsigned pc = 0x100; pc < end; ++pc) {
		unsigned op = bytes[pc], budget = 64;
		if (kind[pc] != 1 || !width[pc] || op >= 0x40 ||
		    ((op & 7) != 6 && (op & 15) != 1)) continue;
		com_hint_t state;
		com_hint_init(&state);
		int use = gap_path(bytes, kind, width, end, pc, state, -1, &budget);
		if (use >= 0) return use;
	}
	return -1;
}

typedef struct pointer_use {
	unsigned char reg[8]; /* High/low tags 1/2 for the base, 3/4 for an offset. */
	unsigned char stack[16][2];
	unsigned depth;
	com_hint_t literals;
	unsigned slot; /* One exact two-byte SHLD spill, zero if lost. */
	unsigned char saved[2];
} pointer_use_t;

/* Arithmetic on a copy must not downgrade the original pointer. */
static int
pointer_kind(const unsigned char *tags, int exact)
{
	if (tags[0] == 1 && tags[1] == 2) return exact;
	return tags[0] == 3 && tags[1] == 4 ? com_address : com_none;
}

/* Search for an address use, not a numeric resemblance to a label. Copies and
 * whole-pair increments retain provenance; byte arithmetic and overwrites do
 * not. Calls are examined with an unknown return frame. Their continuation
 * loses register provenance, retaining only explicitly saved caller values.
 * This is bounded candidate discovery, not a whole-program alias proof. */
static int
pointer_path(const unsigned char *bytes, const unsigned char *kind,
    const unsigned char *width, unsigned end, unsigned pc, pointer_use_t state,
    unsigned nesting, unsigned *budget, unsigned *consumer)
{
	while (*budget && pc >= 0x100 && pc < end && kind[pc] == 1 && width[pc]) {
		unsigned op = bytes[pc], next = pc+width[pc], pair = (op >> 4) & 3, reg = (op >> 3) & 7;
		unsigned destination = width[pc] == 3 ? bytes[pc+1] | (bytes[pc+2] << 8) : 0;
		--*budget;
		*consumer = pc;
		unsigned char *hl = state.reg+4, *other = state.reg+pair*2;
		if (op == 0xe9) return pointer_kind(hl, com_jump);
		if ((op == 0xc9 || (op >= 0xc0 && (op & 7) == 0)) && state.depth) {
			int use = pointer_kind(state.stack[state.depth-1], com_jump);
			if (use) return use;
		}
		if (destination == 5 && (op == 0xc3 || op == 0xcd ||
		    (op >= 0xc0 && ((op & 7) == 2 || (op & 7) == 4))) && pointer_kind(state.reg+2, com_address)) {
			int service = state.literals.reg[1];
			if (service == 9) return pointer_kind(state.reg+2, com_message);
			if (bdos_pointer(service)) return com_address;
		}
		/* Preserve the spill only while no intervening store can
		 * overlap it. An unknown indirect store may alias either byte. */
		if (op == 0x22 && destination >= 0x100 && destination+1 < end && pointer_kind(hl, com_address)) {
			state.slot = destination;
			state.saved[0] = hl[0]; state.saved[1] = hl[1];
		} else if (state.slot && (((op == 0x32 || op == 0x22) &&
		    (destination == state.slot || destination == state.slot+1 ||
		    (op == 0x22 && destination+1 == state.slot))) ||
		    op == 2 || op == 0x12 || op == 0x34 || op == 0x35 || op == 0x36 ||
		    (op >= 0x70 && op <= 0x77) || op == 0xcd || (op >= 0xc0 && (op & 7) == 4)))
			state.slot = 0;
		if (op < 0x40 && ((op & 15) == 3 || (op & 15) == 11) && pair < 3 &&
		    (other[0] || other[1])) {
			int known = pointer_kind(other, com_address);
			other[0] = known ? 3 : 0;
			other[1] = known ? 4 : 0;
		}
		/* Either addend can be the base. Only a known byte-sized
		 * offset preserves provenance, never an exact entry. */
		if ((op == 0x09 || op == 0x19) &&
		    ((pointer_kind(hl, com_address) && (unsigned)pair_value(&state.literals, pair) <= 255) ||
		    (pointer_kind(other, com_address) && (unsigned)pair_value(&state.literals, 2) <= 255))) {
			hl[0] = 3;
			hl[1] = 4;
			com_hint_step(&state.literals, bytes+pc);
			pc = next;
			continue;
		}
		int call = op == 0xcd || (op >= 0xc0 && (op & 7) == 4);
		if (!call) com_hint_step(&state.literals, bytes+pc);
		if ((op >= 0x40 && op < 0x80 && op != 0x76 && ((op & 7) == 6 || reg == 6)) ||
		    (op >= 0x80 && op < 0xc0 && (op & 7) == 6) ||
		    op == 0x34 || op == 0x35 || op == 0x36 || op == 0xf9) {
			int use = pointer_kind(hl, op == 0xf9 ? com_address : com_memory);
			if (use) return use;
		}
		if (op == 2 || op == 0x0a || op == 0x12 || op == 0x1a) {
			int use = pointer_kind(other, com_memory);
			if (use) return use;
		}
		if (op == 0xc3 || (op >= 0xc0 && (op & 7) == 2)) {
			if (op == 0xc3) { pc = destination; continue; }
			/* Reserve part of the bounded search for the loop exit. */
			unsigned share = *budget / 2, left = share;
			int use = pointer_path(bytes, kind, width, end, destination, state, nesting, &left, consumer);
			*budget -= share - left;
			if (use) return use;
		} else if (call) {
			if (nesting < 8 && state.depth < 16) {
				pointer_use_t callee = state;
				callee.literals.depth = 0;
				callee.stack[callee.depth][0] = callee.stack[callee.depth][1] = 0;
				++callee.depth;
				int use = pointer_path(bytes, kind, width, end, destination, callee, nesting+1, budget, consumer);
				if (use) return use;
			}
			com_hint_step(&state.literals, bytes+pc);
			for (unsigned i = 0; i < 8; ++i) state.reg[i] = 0;
		} else if (op == 0xc9 || op == 0xe9 || op == 0x76 || (op >= 0xc0 && (op & 7) == 7)) return 0;
		else if (op >= 0x40 && op < 0x80) {
			if (reg != 6) state.reg[reg] = state.reg[op & 7];
		} else if (op < 0x40 && (op & 15) == 1) {
			if (pair < 3) state.reg[pair*2] = state.reg[pair*2+1] = 0;
			else state.depth = 0;
		} else if (op < 0x40 && (op & 7) >= 4 && (op & 7) <= 6) {
			state.reg[reg] = 0;
		} else if (op == 0xf9 || op == 0x33 || op == 0x3b) state.depth = 0;
		else if (op == 0xeb) {
			for (unsigned i = 0; i < 2; ++i) {
				unsigned char old = state.reg[2+i]; state.reg[2+i] = state.reg[4+i]; state.reg[4+i] = old;
			}
		} else if (op >= 0xc0 && (op & 15) == 5) {
			if (state.depth == 16) return 0;
			for (unsigned i = 0; i < 2; ++i) state.stack[state.depth][i] = pair < 3 ? state.reg[pair*2+i] : 0;
			++state.depth;
		} else if (op >= 0xc0 && (op & 15) == 1) {
			if (state.depth) --state.depth;
			else return 0;
			if (pair < 3) for (unsigned i = 0; i < 2; ++i) state.reg[pair*2+i] = state.stack[state.depth][i];
			else state.reg[7] = 0;
		} else if (op == 0xe3) {
			if (!state.depth) return 0;
			for (unsigned i = 0; i < 2; ++i) {
				unsigned char old = state.reg[4+i]; state.reg[4+i] = state.stack[state.depth-1][i]; state.stack[state.depth-1][i] = old;
			}
		} else if (op == 0x2a && state.slot && destination == state.slot) {
			hl[0] = state.saved[0];
			hl[1] = state.saved[1];
		} else if (op == 0x2a || (op < 0x40 && (op & 15) == 9)) state.reg[4] = state.reg[5] = 0;
		else if ((op >= 0x80 && op < 0xc0) || (op >= 0xc0 && (op & 7) == 6) ||
		    op == 0x0a || op == 0x1a || op == 0x3a || op == 0xdb ||
		    op == 7 || op == 15 || op == 23 || op == 31 || op == 0x27 || op == 0x2f) state.reg[7] = 0;
		pc = next;
	}
	return 0;
}

static void
prefix(const unsigned char *bytes, const unsigned char *kind,
    const unsigned char *width, unsigned site, com_hint_t *literals)
{
	/* Replay a bounded straight-line prefix so the selector can precede
	 * the pointer. Never carry it across a transfer or a data boundary. */
	unsigned start = site;
	com_hint_init(literals);
	for (unsigned i = 0; i < 16 && start > 0x100; ++i) {
		unsigned prev = start - 1;
		while (prev > 0x100 && !width[prev] && start-prev < 3) --prev;
		if (kind[prev] != 1 || prev + width[prev] != start) break;
		unsigned op = bytes[prev];
		if (op == 0x76 || op == 0xe9 || op == 0xc3 || op == 0xc9 || op == 0xcd ||
		    (op >= 0xc0 && ((op & 7) == 0 || (op & 7) == 2 || (op & 7) == 4 || (op & 7) == 7))) break;
		start = prev;
	}
	for (unsigned pc = start; pc <= site; pc += width[pc]) {
		com_hint_step(literals, bytes+pc);
		if (bytes[pc] == 0xaf || bytes[pc] == 0x97) literals->reg[7] = 0;
	}
}

int
com_ptr_used(const unsigned char *bytes, const unsigned char *kind,
    const unsigned char *width, unsigned end, unsigned site, unsigned *consumer)
{
	pointer_use_t state = {0};
	unsigned budget = 512, pair = (bytes[site] >> 4) & 3;
	if (pair == 3) return com_address; /* LXI SP explicitly loads a stack address. */
	prefix(bytes, kind, width, site, &state.literals);
	state.reg[pair*2] = 1; state.reg[pair*2+1] = 2;
	return pointer_path(bytes, kind, width, end, site+3, state, 0, &budget, consumer);
}

/* Seed provenance from a word load, or two ordered byte reads through
 * an HL cursor. No literal is read from the slot until a use is found. */
int
com_word_used(const unsigned char *bytes, const unsigned char *kind,
    const unsigned char *width, unsigned end, unsigned site, unsigned *consumer)
{
	pointer_use_t state = {0};
	unsigned budget = 512, pc = site+3;
	prefix(bytes, kind, width, site, &state.literals);
	if (bytes[site] == 0x2a) {
		state.reg[4] = 1;
		state.reg[5] = 2;
	} else {
		if (bytes[site] != 0x21 || pc+2 >= end) return com_none;
		for (unsigned i = pc; i < pc+3; ++i)
			if (kind[i] != 1 || width[i] != 1) return com_none;
		if ((bytes[pc] & 0xc7) != 0x46 || bytes[pc+1] != 0x23 ||
		    (bytes[pc+2] & 0xc7) != 0x46) return com_none;
		unsigned low = (bytes[pc] >> 3) & 7, high = (bytes[pc+2] >> 3) & 7;
		if (low == high || (low >= 4 && low <= 6) || high == 6) return com_none;
		state.reg[low] = 2;
		state.reg[high] = 1;
		for (unsigned i = pc; i < pc+3; ++i) com_hint_step(&state.literals, bytes+i);
		pc += 3;
	}
	return pointer_path(bytes, kind, width, end, pc, state, 0, &budget, consumer);
}

/* A loop may start with saves and copies before the first read.
 * Do not treat a cursor reset or a branch into an operand as a scan. */
static int
scan_head(const unsigned char *bytes, const unsigned char *kind,
    const unsigned char *width, unsigned dest, unsigned first)
{
	if (dest > first || first-dest > 32) return 0;
	for (; dest < first; ++dest) {
		unsigned op = bytes[dest];
		if (kind[dest] != 1 || width[dest] != 1) return 0;
		if (op == 0 || (op & 0xcf) == 0xc5) continue;
		if (op < 0x40 || op >= 0x60 || (op & 7) == 6) return 0;
	}
	return 1;
}

/* Recover a bounded sentinel scan through an LXI H cursor. Require a
 * contiguous sequence of reads, a comparison of the last byte, and a
 * back edge covering those reads. A saved cursor can survive a call.
 * These are initial-image candidates, never a promise about later writes. */
unsigned
com_scan_end(const unsigned char *bytes, const unsigned char *kind,
    const unsigned char *width, unsigned end, unsigned site)
{
	com_hint_t state;
	unsigned pc = site+3, start = bytes[site+1] | (bytes[site+2] << 8);
	unsigned first = 0, used = 0, calls = 0, recent = 8;
	if (bytes[site] != 0x21 || start < 0x100 || start >= end || kind[start]) return 0;
	prefix(bytes, kind, width, site, &state);
	for (unsigned step = 0; step < 64 && pc < end && pc >= 0x100 && kind[pc] == 1 && width[pc]; ++step) {
		unsigned op = bytes[pc], next = pc+width[pc];
		if ((op & 0xc7) == 0x46 && op != 0x76) {
			if (start+used >= end || pair_value(&state, 2) != (int)(start+used)) return 0;
			if (!used) first = pc;
			++used;
			recent = (op >> 3) & 7;
		} else if (op == 0xcd && !used && calls++ < 8) {
			pc = bytes[pc+1] | (bytes[pc+2] << 8);
			state.depth = 0;
			continue;
		} else if (op == 0xc3 || op == 0xc9 || op == 0xe9 || op == 0x76 ||
		    (op >= 0xc0 && ((op & 7) == 0 || (op & 7) == 2 || (op & 7) == 4 || (op & 7) == 7))) return 0;
		else if (recent < 4 && op == 0x78 + recent) recent = 7; /* MOV A,r */
		else if (op == 0xcd && recent == 3 && state.reg[1] == 2 &&
		    bytes[pc+1] == 5 && !bytes[pc+2]) {
			/* Output loops may rely on BDOS 2 retaining E. Keep only
			 * this byte tag. Literal registers are clobbered as usual. */
		} else if (op != 0 && op != 0xe5 && op != 0xe1 && op != 0x23 &&
		    !(op == 0x0e && recent != 1)) recent = 8;
		com_hint_step(&state, bytes+pc);
		if (op == 0xaf || op == 0x97) state.reg[7] = 0;
		pc = next;
		if (recent != 7 || pc >= end || kind[pc] != 1 || !width[pc]) continue;

		unsigned test = bytes[pc], branch = pc+width[pc];
		int stop;
		if (test == 0xfe) stop = bytes[pc+1];
		else if (test >= 0xb8 && test <= 0xbb) stop = state.reg[test & 7];
		else if (test == 0xb7 || test == 0xa7) stop = 0;
		else continue;
		if (stop < 0 || branch >= end || kind[branch] != 1 || width[branch] != 3) return 0;
		unsigned dest = bytes[branch+1] | (bytes[branch+2] << 8);
		int cursor = pair_value(&state, 2);
		if (cursor <= (int)start || (unsigned)cursor < start+used-1 || (unsigned)cursor > start+used) return 0;
		unsigned stride = (unsigned)cursor-start;
		if (bytes[branch] == 0xc2) {
			if (dest < site+3 || !scan_head(bytes, kind, width, dest, first)) return 0;
		} else if (bytes[branch] == 0xca && dest > branch+3 && stride == 1) {
			/* A character output helper can precede the back edge. */
			unsigned back = branch+3;
			if (back < end && bytes[back] == 0xcd && width[back] == 3) back += 3;
			if (back+2 >= end || back+3 > dest || kind[back] != 1 ||
			    width[back] != 3 || bytes[back] != 0xc3 ||
			    (unsigned)(bytes[back+1] | (bytes[back+2] << 8)) != first) return 0;
		} else return 0;
		for (unsigned i = start+used-1; i < end && i-start < 4096; i += stride)
			if (bytes[i] == stop) return i+1;
		return 0;
	}
	return 0;
}
