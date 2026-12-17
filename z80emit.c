/* Native Z80 extensions. AL, CX, DX and BX retain their 8080 assignments.
 * SI and DI are scratch, never assumed live across a source instruction.
 * Native PF holds Z80 P/V and AF holds H. Store N separately because
 * SAHF cannot represent it. Only documented flag bits are synthesized. */
#include <string.h>
#include "z80emit.h"

#define reg(r) operand(operand_register, r)
#define slot(n) ((operand_t){ .kind = operand_memory, .text = "di", .value = (n) })
#define octet(n) ((operand_t){ .kind = operand_byte_memory, .text = "di", .value = (n) })
#define imm(n) value(operand_immediate, n)
#define none no_operand

static void
step(const emitter_t *out, const char *op, operand_t a, operand_t b)
{
	instruction(out, op, a, b);
	emit(out, output_line_end, NULL, none, none);
}

static void
branch(const emitter_t *out, const char *op, const char *name, unsigned long site)
{
	step(out, op, operand(operand_internal_label, name), imm(site));
}

static void
label(const emitter_t *out, const char *name, unsigned long site)
{
	emit(out, output_internal_definition, name, imm(site), none);
}

static const char *
literal(void *context, const char *name, int *equ, size_t *id)
{
	(void)context;
	*equ = 0;
	*id = 0;
	return name;
}

/* IX, IY, BC', DE', HL', AF', N, saved flags, word scratch. Keep
 * storage ahead of the user's final DS/free-memory marker. */
void
z80_storage(const emitter_t *out, int compact)
{
	operand_t space = { .kind = operand_expression, .text = "0,0,0,0,0,0,0,0", .resolve = literal };
	if (!compact) branch(out, "jmp", "zstart", 0);
	label(out, "zbank", 0);
	emit(out, output_data_words, NULL, space, none);
	emit(out, output_line_end, NULL, none, none);
	if (!compact) label(out, "zstart", 0);
}

static void
bank(const emitter_t *out)
{
	step(out, "mov", reg("di"), operand(operand_internal_label, "zbank"));
}

static void
subtract_flag(const emitter_t *out, int subtract)
{
	step(out, "mov", octet(12), imm(subtract ? 2 : 0));
}

/* LAHF leaves OF untouched. Select P/V before modifying any flags. */
static void
overflow(const emitter_t *out, unsigned long site, int subtract)
{
	step(out, "lahf", none, none);
	branch(out, "jno", "zno", site);
	step(out, "or", reg("ah"), imm(4));
	branch(out, "jmp", "zpv", site);
	label(out, "zno", site);
	step(out, "and", reg("ah"), imm(251));
	label(out, "zpv", site);
	step(out, "sahf", none, none);
	subtract_flag(out, subtract);
}

static void
pack(const emitter_t *out)
{
	step(out, "lahf", none, none);
	step(out, "and", reg("ah"), imm(0xd5));
	step(out, "or", reg("ah"), octet(12));
	step(out, "sahf", none, none);
	step(out, "xchg", reg("al"), reg("ah"));
}

static void
unpack(const emitter_t *out)
{
	step(out, "xchg", reg("al"), reg("ah"));
	step(out, "mov", octet(12), reg("ah"));
	step(out, "and", octet(12), imm(0x2a));
	step(out, "sahf", none, none);
}

/* Calculate the decimal correction from the original accumulator and
 * carry inputs. DH keeps the old A for H, DL holds the correction. */
static void
decimal(const emitter_t *out, unsigned long site)
{
	step(out, "push", reg("dx"), none);
	step(out, "lahf", none, none);
	step(out, "mov", reg("dh"), reg("al"));
	step(out, "mov", reg("dl"), imm(0));
	step(out, "test", reg("ah"), imm(16));
	branch(out, "jnz", "zlow", site);
	step(out, "and", reg("al"), imm(15));
	step(out, "cmp", reg("al"), imm(9));
	branch(out, "jbe", "zhigh", site);
	label(out, "zlow", site);
	step(out, "mov", reg("dl"), imm(6));
	label(out, "zhigh", site);
	step(out, "mov", reg("al"), reg("dh"));
	step(out, "test", reg("ah"), imm(1));
	branch(out, "jnz", "zsixty", site);
	step(out, "cmp", reg("al"), imm(0x99));
	branch(out, "jbe", "zadjust", site);
	label(out, "zsixty", site);
	step(out, "or", reg("dl"), imm(0x60));
	label(out, "zadjust", site);
	step(out, "test", octet(12), imm(2));
	branch(out, "jz", "zplus", site);
	step(out, "sub", reg("al"), reg("dl"));
	branch(out, "jmp", "zresult", site);
	label(out, "zplus", site);
	step(out, "add", reg("al"), reg("dl"));
	label(out, "zresult", site);
	step(out, "lahf", none, none);
	step(out, "and", reg("ah"), imm(0xc4));
	step(out, "xor", reg("dh"), reg("al"));
	step(out, "and", reg("dh"), imm(16));
	step(out, "or", reg("ah"), reg("dh"));
	step(out, "test", reg("dl"), imm(0x60));
	branch(out, "jz", "zfinish", site);
	step(out, "or", reg("ah"), imm(1));
	label(out, "zfinish", site);
	step(out, "sahf", none, none);
	step(out, "pop", reg("dx"), none);
}

/* ADC on the high byte exposes the carry from bit 11 as native AF.
 * Snapshot the source first, including the doubling and SP cases. */
static void
add_word(const emitter_t *out, operand_t src)
{
	step(out, "mov", slot(14), src);
	step(out, "lahf", none, none);
	step(out, "and", reg("ah"), imm(0xc4));
	step(out, "mov", octet(13), reg("ah"));
	step(out, "add", reg("bl"), octet(14));
	step(out, "adc", reg("bh"), octet(15));
	step(out, "lahf", none, none);
	step(out, "and", reg("ah"), imm(0x11));
	step(out, "or", reg("ah"), octet(13));
	step(out, "sahf", none, none);
	subtract_flag(out, 0);
}

static void
exchange_bank(const emitter_t *out, int af)
{
	bank(out);
	if (af) {
		pack(out);
		step(out, "xchg", reg("ax"), slot(10));
		unpack(out);
	} else {
		step(out, "xchg", reg("cx"), slot(4));
		step(out, "xchg", reg("dx"), slot(6));
		step(out, "xchg", reg("bx"), slot(8));
	}
}

enum z80_helper
z80_helper_for(const statement_t *s)
{
	if (s->index_reg) return z80_inline;
	if (!strcmp(s->opcode,"dad")) return z80_add;
	if (!strcmp(s->opcode,"exx")) return z80_exx;
	if (!strcmp(s->opcode,"exaf")) return z80_exaf;
	return z80_inline;
}

/* Snapshot the addend before CALL changes SP. MOV, CALL and RET leave
 * the original S/Z/PV and the computed H/C undisturbed. */
void
z80_shared_call(const emitter_t *out, enum z80_helper id, operand_t src)
{
	if (id == z80_add) step(out, "mov", reg("si"), src);
	branch(out, "call", "zhelp", id);
}

void
z80_helpers(const emitter_t *out, const unsigned counts[z80_helper_count])
{
	int started = 0;
	for (unsigned i = z80_add; i < z80_helper_count; ++i) {
		if (counts[i] < 2) continue;
		if (!started) branch(out, "jmp", "zbody", 0);
		started = 1;
		label(out, "zhelp", i);
		if (i == z80_add) {
			bank(out);
			add_word(out, reg("si"));
		} else exchange_bank(out, i == z80_exaf);
		step(out, "ret", none, none);
	}
	if (started) label(out, "zbody", 0);
}

static void
carry_word(const emitter_t *out, operand_t src, unsigned long site, int subtract)
{
	const char *op = subtract ? "sbb" : "adc";
	/* The high byte gives S, H (bit 11), V and C. Z covers both bytes. */
	step(out, "mov", slot(14), src);
	step(out, op, reg("bl"), octet(14));
	step(out, op, reg("bh"), octet(15));
	overflow(out, site, subtract);
	step(out, "test", reg("bl"), reg("bl"));
	branch(out, "jz", "zword", site);
	step(out, "and", reg("ah"), imm(0xbf));
	label(out, "zword", site);
	step(out, "sahf", none, none);
}

static void
block_memory(const emitter_t *out, unsigned long site, operand_t src,
    const char *move, int repeat, int compare)
{
	/* Compare preserves C. Transfer also preserves S and Z. */
	step(out, "lahf", none, none);
	step(out, "and", reg("ah"), imm(compare ? 1 : 0xc1));
	step(out, "mov", octet(13), reg("ah"));
	if (repeat) label(out, "zloop", site);
	if (compare) {
		step(out, "cmp", reg("al"), src);
		step(out, "lahf", none, none);
		step(out, "and", reg("ah"), imm(0xd0));
		step(out, "or", reg("ah"), octet(13));
	} else {
		step(out, "mov", reg("ah"), src);
		step(out, "mov", reg("si"), reg("dx"));
		step(out, "mov", operand(operand_byte_memory, "si"), reg("ah"));
		step(out, move, reg("dx"), none);
		step(out, "mov", reg("ah"), octet(13));
	}
	step(out, move, reg("bx"), none);
	step(out, "dec", reg("cx"), none);
	branch(out, "jz", "zdone", site);
	step(out, "or", reg("ah"), imm(4)); /* P/V means BC remains nonzero. */
	if (repeat) {
		if (compare) step(out, "test", reg("ah"), imm(64));
		branch(out, compare ? "jz" : "jmp", "zloop", site);
	}
	label(out, "zdone", site);
	step(out, "sahf", none, none);
	subtract_flag(out, compare);
}

static void
block_io(const emitter_t *out, unsigned long site, operand_t mem,
    const char *move, int repeat, int input)
{
	step(out, "mov", octet(13), reg("al"));
	step(out, "mov", slot(14), reg("dx"));
	if (repeat) label(out, "zloop", site);
	/* The high port byte is B before decrement on IN and after on OUT. */
	if (!input) step(out, "dec", reg("ch"), none);
	step(out, "mov", reg("dx"), reg("cx"));
	if (input) {
		step(out, "in", reg("al"), reg("dx"));
		step(out, "mov", mem, reg("al"));
		step(out, "dec", reg("ch"), none);
	} else {
		step(out, "mov", reg("al"), mem);
		step(out, "out", reg("dx"), reg("al"));
	}
	step(out, move, reg("bx"), none);
	step(out, "test", reg("ch"), reg("ch"));
	if (repeat) branch(out, "jnz", "zloop", site);
	step(out, "lahf", none, none);
	step(out, "and", reg("ah"), imm(0xc0));
	subtract_flag(out, 0);
	step(out, "test", reg("al"), imm(128));
	branch(out, "jz", "zpos", site);
	subtract_flag(out, 1);
	label(out, "zpos", site);
	/* H and C are carry from data + (C +/- 1) for input, data + new L
	 * for output. P/V is parity of the low three sum bits XOR new B. */
	if (input) {
		step(out, "mov", reg("dl"), reg("cl"));
		step(out, move, reg("dl"), none);
	}
	step(out, "add", reg("al"), reg(input ? "dl" : "bl"));
	branch(out, "jnc", "znc", site);
	step(out, "or", reg("ah"), imm(17));
	label(out, "znc", site);
	step(out, "and", reg("al"), imm(7));
	step(out, "xor", reg("al"), reg("ch"));
	branch(out, "jnp", "zodd", site);
	step(out, "or", reg("ah"), imm(4));
	label(out, "zodd", site);
	step(out, "sahf", none, none);
	step(out, "mov", reg("al"), octet(13));
	step(out, "mov", reg("dx"), slot(14));
}

static void
parity_carry(const emitter_t *out, operand_t saved)
{
	/* Derive SZP from AL and retain only the incoming carry. */
	step(out, "test", reg("al"), reg("al"));
	step(out, "lahf", none, none);
	step(out, "and", reg("ah"), imm(0xc4));
	step(out, "and", saved, imm(1));
	step(out, "or", reg("ah"), saved);
	step(out, "sahf", none, none);
	subtract_flag(out, 0);
}

static void
digit_rotate(const emitter_t *out, operand_t mem, int left)
{
	step(out, "lahf", none, none);
	step(out, "mov", octet(13), reg("ah"));
	step(out, "mov", octet(14), reg("dl"));
	step(out, "mov", reg("ah"), mem);
	/* Exchange the low nibbles. RLD swaps memory nibbles before
	 * the exchange, RRD afterwards. 8086 has no immediate count 4. */
	if (left)
		for (int i = 0; i < 4; ++i) step(out, "rol", reg("ah"), imm(1));
	step(out, "mov", reg("dl"), reg("al"));
	step(out, "xor", reg("dl"), reg("ah"));
	step(out, "and", reg("dl"), imm(15));
	step(out, "xor", reg("al"), reg("dl"));
	step(out, "xor", reg("ah"), reg("dl"));
	if (!left)
		for (int i = 0; i < 4; ++i) step(out, "rol", reg("ah"), imm(1));
	step(out, "mov", mem, reg("ah"));
	step(out, "mov", reg("dl"), octet(14));
	parity_carry(out, octet(13));
}

static void
register_port(const emitter_t *out, operand_t byte, int input)
{
	/* Snapshot the source before DX becomes the port. Restore DE
	 * before writing an input result that may itself target D or E. */
	step(out, "mov", slot(14), reg("dx"));
	step(out, "mov", octet(13), reg("al"));
	if (input) {
		step(out, "lahf", none, none);
		step(out, "mov", octet(12), reg("ah"));
	} else step(out, "mov", reg("al"), byte);
	step(out, "mov", reg("dx"), reg("cx"));
	if (input) {
		step(out, "in", reg("al"), reg("dx"));
		parity_carry(out, octet(12));
	} else step(out, "out", reg("dx"), reg("al"));
	step(out, "mov", reg("dx"), slot(14));
	if (input) step(out, "mov", byte, reg("al"));
	if (!input || strcmp(byte.text, "al")) step(out, "mov", reg("al"), octet(13));
}

static void
bit_op(const emitter_t *out, const char *op, operand_t dst, unsigned bit, unsigned long site)
{
	unsigned mask = 1u << bit;
	step(out, "lahf", none, none);
	if (!strcmp(op, "bit")) {
		step(out, "and", reg("ah"), imm(1));
		step(out, "or", reg("ah"), imm(16));
		step(out, "test", dst, imm(mask));
		branch(out, "jnz", "zset", site);
		step(out, "or", reg("ah"), imm(0x44));
		if (bit == 7) branch(out, "jmp", "zbit", site);
		label(out, "zset", site);
		if (bit == 7) {
			step(out, "or", reg("ah"), imm(0x80));
			label(out, "zbit", site);
		}
		subtract_flag(out, 0);
	} else if (!strcmp(op, "res")) step(out, "and", dst, imm(255 ^ mask));
	else step(out, "or", dst, imm(mask));
	step(out, "sahf", none, none);
}

static void
shift(const emitter_t *out, const char *op, operand_t dst)
{
	step(out, op, dst, imm(1));
	step(out, "lahf", none, none);
	step(out, "and", reg("ah"), imm(1));
	step(out, "mov", octet(13), reg("ah"));
	step(out, "test", dst, imm(255));
	step(out, "lahf", none, none);
	step(out, "and", reg("ah"), imm(0xc4));
	step(out, "or", reg("ah"), octet(13));
	step(out, "sahf", none, none);
	subtract_flag(out, 0);
}

int
z80_emit(const emitter_t *out, const statement_t *s, unsigned long site,
    operand_t (*regop)(const char *, int), operand_t literal_arg, int far_read,
    const backend_t *backend)
{
	static const struct { const char *regop, *immediate, *native; int subtract; } alu[] = {
		{ "add", "adi", "add", 0 }, { "adc", "aci", "adc", 0 },
		{ "sub", "sui", "sub", 1 }, { "sbb", "sbi", "sbb", 1 },
		{ "cmp", "cpi", "cmp", 1 }, { "ana", "ani", "and", -1 },
		{ "ora", "ori", "or", -1 }, { "xra", "xri", "xor", -1 }
	};
	static const struct { const char *source, *native; } shifts[] = {
		{ "rlc", "rol" }, { "rrc", "ror" }, { "rl", "rcl" }, { "rr", "rcr" },
		{ "sla", "shl" }, { "sra", "sar" }, { "srl", "shr" }
	};
	const char *op = s->opcode;
	operand_t index = slot(s->index_reg == 'X' ? 0 : 2);
	operand_t dst = regop(s->first, 0);
	if (s->index_reg) {
		bank(out);
		if (!strcmp(op, "pchl")) {
			step(out, "mov", reg("si"), index);
			step(out, "jmp", reg("si"), none);
		} else if (!strcmp(op, "ixload")) {
			step(out, "mov", reg("si"), literal_arg);
			step(out, "mov", index, reg("si"));
		} else if (!strcmp(op, "ixread") || !strcmp(op, "ixwrite")) {
			literal_arg.kind = operand_memory;
			int load = !strcmp(op, "ixread");
			step(out, "mov", reg("si"), load ? literal_arg : index);
			step(out, "mov", load ? index : literal_arg, reg("si"));
		} else if (!strcmp(op, "ixpush")) {
			step(out, "mov", reg("si"), index);
			step(out, "push", reg("si"), none);
		} else if (!strcmp(op, "ixpop") || !strcmp(op, "ixex")) {
			step(out, "pop", reg("si"), none);
			if (!strcmp(op, "ixpop")) step(out, "mov", index, reg("si"));
			else {
				step(out, "xchg", reg("si"), index);
				step(out, "push", reg("si"), none);
			}
		} else if (!strcmp(op, "ixsp")) {
			/* The segment setup may use SI. Load SP directly from DS. */
			if (backend->stack_segment) backend->stack_segment(out);
			step(out, "mov", reg("sp"), index);
		} else if (!strcmp(op, "ixadd")) {
			step(out, "xchg", reg("bx"), index);
			add_word(out, regop(s->first, 1));
			step(out, "xchg", reg("bx"), index);
		} else if (!strcmp(op, "ixinc") || !strcmp(op, "ixdec")) {
			step(out, "mov", reg("si"), index);
			step(out, "lahf", none, none);
			step(out, !strcmp(op, "ixinc") ? "inc" : "dec", reg("si"), none);
			step(out, "sahf", none, none);
			step(out, "mov", index, reg("si"));
		} else {
			step(out, "mov", reg("si"), index);
			dst = operand(operand_byte_memory, "si");
			dst.value = s->displacement;
			dst.use_es = far_read && strcmp(op, "ixstore") && strcmp(op, "iximm");
			if (!strcmp(op, "ixstore")) step(out, "mov", dst, regop(s->first, 0));
			else if (!strcmp(op, "ixget")) step(out, "mov", regop(s->first, 0), dst);
			else if (!strcmp(op, "iximm")) step(out, "mov", dst, literal_arg);
			else goto indexed_alu;
		}
		return 1;
	}
	if (dst.kind == operand_byte_memory) dst.use_es = far_read;
indexed_alu:
	for (size_t i = 0; i < sizeof(alu)/sizeof(*alu); ++i) {
		int immediate = !strcmp(op, alu[i].immediate);
		if (!immediate && strcmp(op, alu[i].regop)) continue;
		if (!s->index_reg) bank(out);
		step(out, alu[i].native, reg("al"), immediate ? literal_arg : dst);
		if (alu[i].subtract >= 0) overflow(out, site, alu[i].subtract);
		else {
			step(out, "lahf", none, none);
			step(out, "and", reg("ah"), imm(0xc4));
			if (!strcmp(alu[i].native, "and")) step(out, "or", reg("ah"), imm(16));
			step(out, "sahf", none, none);
			subtract_flag(out, 0);
		}
		return 1;
	}
	if (s->zsize) {
		for (size_t i = 0; i < sizeof(shifts)/sizeof(*shifts); ++i) {
			if (strcmp(op, shifts[i].source)) continue;
			if (!s->index_reg) bank(out);
			shift(out, shifts[i].native, dst);
			return 1;
		}
	}
	if (!strcmp(op, "inr") || !strcmp(op, "dcr")) {
		int dec = !strcmp(op, "dcr");
		if (!s->index_reg) bank(out);
		step(out, dec ? "dec" : "inc", dst, none);
		overflow(out, site, dec);
	} else if (!strcmp(op, "bit") || !strcmp(op, "res") || !strcmp(op, "setbit")) {
		if (!s->index_reg) {
			bank(out);
			dst = regop(s->second, 0);
			if (dst.kind == operand_byte_memory) dst.use_es = far_read;
		}
		bit_op(out, op, dst, s->first[0] - '0', site);
	} else if (!strcmp(op, "rdpair") || !strcmp(op, "wrpair")) {
		int load = !strcmp(op, "rdpair");
		operand_t pair = regop(s->second, 1);
		literal_arg.kind = operand_memory;
		if (load && !strcmp(s->second, "sp") && backend->stack_segment)
			backend->stack_segment(out);
		step(out, "mov", load ? pair : literal_arg, load ? literal_arg : pair);
	} else if (!strcmp(op, "neg")) {
		bank(out);
		step(out, "mov", reg("ah"), reg("al"));
		step(out, "mov", reg("al"), imm(0));
		step(out, "sub", reg("al"), reg("ah"));
		overflow(out, site, 1);
	} else if (!strcmp(op, "rld") || !strcmp(op, "rrd")) {
		bank(out);
		operand_t mem = operand(operand_byte_memory, "bx");
		mem.use_es = far_read;
		digit_rotate(out, mem, op[1] == 'l');
	} else if (!strcmp(op, "inreg") || !strcmp(op, "outreg")) {
		bank(out);
		register_port(out, dst, *op == 'i');
	} else if (!strcmp(op, "exx") || !strcmp(op, "exaf")) {
		exchange_bank(out, !strcmp(op, "exaf"));
	} else if (!strcmp(op, "pushaf") || !strcmp(op, "popaf")) {
		bank(out);
		if (!strcmp(op, "pushaf")) {
			pack(out);
			step(out, "push", reg("ax"), none);
			step(out, "xchg", reg("al"), reg("ah"));
		} else {
			step(out, "pop", reg("ax"), none);
			unpack(out);
		}
	} else if (!strcmp(op, "daa")) {
		bank(out);
		decimal(out, site);
	} else if (!strcmp(op, "block")) {
		const char *name = s->first;
		size_t len = strlen(name);
		int repeat = name[len-1] == 'r';
		const char *move = name[len-1-repeat] == 'd' ? "dec" : "inc";
		operand_t mem = operand(operand_byte_memory, "bx");
		mem.use_es = far_read && *name != 'i';
		bank(out);
		if (*name == 'l' || *name == 'c')
			block_memory(out, site, mem, move, repeat, *name == 'c');
		else block_io(out, site, mem, move, repeat, *name == 'i');
	} else if (!strcmp(op, "adc16") || !strcmp(op, "sbc16")) {
		bank(out);
		carry_word(out, regop(s->first, 1), site, *op == 's');
	} else if (!strcmp(op, "dad")) {
		bank(out);
		add_word(out, regop(s->first, 1));
	} else if (!strcmp(op, "cma") || !strcmp(op, "cmc") || !strcmp(op, "stc")) {
		bank(out);
		step(out, "lahf", none, none);
		if (!strcmp(op, "cma")) {
			step(out, "not", reg("al"), none);
			step(out, "or", reg("ah"), imm(16));
		} else if (!strcmp(op, "stc")) {
			step(out, "and", reg("ah"), imm(0xc4));
			step(out, "or", reg("ah"), imm(1));
		} else {
			step(out, "and", reg("ah"), imm(0xc5));
			step(out, "test", reg("ah"), imm(1));
			branch(out, "jz", "zcc", site);
			step(out, "or", reg("ah"), imm(16));
			label(out, "zcc", site);
			step(out, "xor", reg("ah"), imm(1));
		}
		step(out, "sahf", none, none);
		subtract_flag(out, !strcmp(op, "cma"));
	} else if (!strcmp(op, "rlc") || !strcmp(op, "rrc") || !strcmp(op, "ral") || !strcmp(op, "rar")) {
		bank(out);
		step(out, !strcmp(op, "rlc") ? "rol" : !strcmp(op, "rrc") ? "ror" :
		    !strcmp(op, "ral") ? "rcl" : "rcr", reg("al"), imm(1));
		step(out, "lahf", none, none);
		step(out, "and", reg("ah"), imm(0xc5));
		step(out, "sahf", none, none);
		subtract_flag(out, 0);
	} else return 0;
	return 1;
}
