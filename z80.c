/* Zilog source forms that can use the existing 8080 translation pipeline.
 * Keep register operands distinct from expressions, especially for LD:
 * (HL), (BC) and (address) have three different encodings. */
#include <string.h>

#include "symbols.h"

static const char invalid[] = "unsupported or invalid Z80 operands";


static const char *
byte_reg(const char *name)
{
	static const char *const regs[] = { "a", "b", "c", "d", "e", "h", "l" };
	for (size_t i = 0; i < sizeof(regs)/sizeof(*regs); ++i)
		if (symbol_equal(name, regs[i])) return regs[i];
	return NULL;
}

static const char *
pair_reg(const char *name)
{
	if (symbol_equal(name, "bc")) return "b";
	if (symbol_equal(name, "de")) return "d";
	if (symbol_equal(name, "hl")) return "h";
	if (symbol_equal(name, "sp")) return "sp";
	return NULL;
}

/* Do not accidentally assemble an unsupported register as a user symbol,
 * including inside indexed expressions such as (IX+offset). */
static int
has_register(const expr_t *tree)
{
	static const char *const extra[] = {
		"af", "ix", "iy", "ixh", "ixl", "iyh", "iyl", "i", "r", "f", "pc"
	};
	if (!tree) return 0;
	if (tree->kind == expr_symbol) {
		if (byte_reg(tree->text) || pair_reg(tree->text)) return 1;
		for (size_t i = 0; i < sizeof(extra)/sizeof(*extra); ++i)
			if (symbol_equal(tree->text, extra[i])) return 1;
	}
	return has_register(tree->left) || has_register(tree->right);
}

static int
expression(const char *text)
{
	const char *error;
	expr_t *tree = expr_parse(text, NULL, NULL, 0, &error);
	int valid = tree && !has_register(tree);
	expr_destroy(tree);
	return valid;
}

typedef struct {
	char *text;
	const char *byte, *pair;
	int indirect;
} operand_t;

static operand_t
operand(char *text)
{
	size_t n = strlen(text);
	operand_t op = { .text = text };
	if (n > 1 && text[0] == '(' && text[n-1] == ')') {
		text[--n] = 0;
		while (n > 1 && strchr(" \t\f", text[n-1])) text[--n] = 0;
		op.text = text + 1 + strspn(text + 1, " \t\f");
		op.indirect = 1;
		if (symbol_equal(op.text, "hl")) op.byte = "m";
	} else {
		op.byte = byte_reg(text);
		op.pair = pair_reg(text);
	}
	return op;
}

static const char *
set(statement_t *s, const char *op, const char *a, const char *b)
{
	strcpy(s->opcode, op);
	strcpy(s->first, a);
	strcpy(s->second, b);
	return NULL;
}

/* A native-only record retains the original byte width even when it
 * reuses an 8080 ALU operation or branch in the common pipeline. */
static const char *
native(statement_t *s, unsigned size, const char *op, const char *a, const char *b)
{
	s->zsize = size;
	return set(s, op, a, b);
}

static char
index_name(const char *text)
{
	return symbol_equal(text, "ix") ? 'X' : symbol_equal(text, "iy") ? 'Y' : 0;
}

/* Return the displacement in the scratch operand. Keep unresolved expressions
 * in the second operand until forward EQU definitions are available. */
static const char *
indexed(statement_t *s, operand_t arg)
{
	char name[3];
	const char *p;
	if (!arg.indirect || strlen(arg.text) < 2) return NULL;
	memcpy(name, arg.text, 2);
	name[2] = 0;
	char index = index_name(name);
	if (!index) return NULL;
	p = arg.text + 2;
	p += strspn(p, " \t\f");
	if (*p) {
		const char *error;
		long value;
		if (*p != '+' && *p != '-') return NULL;
		expr_t *tree = expr_parse(p, NULL, NULL, 0, &error);
		int valid = tree && !has_register(tree);
		if (valid && expr_eval(tree, NULL, NULL, -1, &value)) {
			valid = value >= -128 && value <= 127;
			if (valid) s->displacement = (signed char)value;
			p = "";
		}
		expr_destroy(tree);
		if (!valid) return NULL;
	}
	s->index_reg = index;
	return p;
}

static const char *
load(statement_t *s, operand_t a, operand_t b)
{
	if ((symbol_equal(a.text, "a") && (symbol_equal(b.text, "i") || symbol_equal(b.text, "r"))) ||
	    (symbol_equal(b.text, "a") && (symbol_equal(a.text, "i") || symbol_equal(a.text, "r"))))
		return "Z80 interrupt vector and refresh registers require a hardware port";
	if (!a.indirect && (s->index_reg = index_name(a.text))) {
		if (!expression(b.text)) return invalid;
		return native(s, 4, b.indirect ? "ixread" : "ixload", b.text, "");
	}
	if (!b.indirect && (s->index_reg = index_name(b.text))) {
		if (a.indirect && expression(a.text)) return native(s, 4, "ixwrite", a.text, "");
		if (a.pair && !strcmp(a.pair, "sp")) return native(s, 2, "ixsp", "", "");
		return invalid;
	}
	if (a.indirect && b.indirect) return invalid;
	const char *offset = indexed(s, a);
	if (offset) {
		if (b.byte) return native(s, 3, "ixstore", b.byte, offset);
		if (expression(b.text)) return native(s, 4, "iximm", b.text, offset);
		return invalid;
	}
	offset = indexed(s, b);
	if (offset)
		return a.byte ? native(s, 3, "ixget", a.byte, offset) : invalid;
	if (a.byte && b.byte) return set(s, "mov", a.byte, b.byte);
	if (a.pair && b.pair && !strcmp(a.pair, "sp") && !strcmp(b.pair, "h"))
		return set(s, "sphl", "", "");
	if (b.indirect || (a.indirect && !a.byte)) {
		operand_t mem = a.indirect ? a : b, reg = a.indirect ? b : a;
		if (symbol_equal(reg.text, "a")) {
			if (symbol_equal(mem.text, "bc") || symbol_equal(mem.text, "de"))
				return set(s, a.indirect ? "stax" : "ldax", pair_reg(mem.text), "");
			if (expression(mem.text))
				return set(s, a.indirect ? "sta" : "lda", mem.text, "");
		}
		if (symbol_equal(reg.text, "hl") && expression(mem.text))
			return set(s, a.indirect ? "shld" : "lhld", mem.text, "");
		if (reg.pair && expression(mem.text))
			return native(s, 4, a.indirect ? "wrpair" : "rdpair", mem.text, reg.pair);
		return invalid;
	}
	if ((a.byte || a.pair) && expression(b.text))
		return set(s, a.byte ? "mvi" : "lxi", a.byte ? a.byte : a.pair, b.text);
	return invalid;
}

static const char *
branch(statement_t *s, const char *op, operand_t a, operand_t b)
{
	static const struct {
		const char *condition, *jump, *call, *ret;
	} forms[] = {
		{ "nz", "jnz", "cnz", "rnz" }, { "z", "jz", "cz", "rz" },
		{ "nc", "jnc", "cnc", "rnc" }, { "c", "jc", "cc", "rc" },
		{ "p", "jp", "cp", "rp" }, { "m", "jm", "cm", "rm" },
		{ "pe", "jpe", "cpe", "rpe" }, { "po", "jpo", "cpo", "rpo" }
	};
	int ret = !strcmp(op, "ret"), call = !strcmp(op, "call");
	s->relative = !strcmp(op, "jr");
	if (!strcmp(op, "jp") && a.indirect && a.byte && !*b.text && !b.indirect)
		return set(s, "pchl", "", "");
	if (!strcmp(op, "jp") && a.indirect && !*s->second && (s->index_reg = index_name(a.text)))
		return native(s, 2, "pchl", "", "");
	if (a.indirect || b.indirect) return invalid;
	if (ret && !*a.text) return NULL;
	if (ret && *b.text) return invalid;
	if (!ret && !*b.text)
		return expression(a.text) ? set(s, call ? "call" : "jmp", a.text, "") : invalid;
	if (!ret && !expression(b.text)) return invalid;
	for (size_t i = 0; i < sizeof(forms)/sizeof(*forms); ++i) {
		if (!symbol_equal(a.text, forms[i].condition)) continue;
		if (s->relative && i >= 4) return invalid;
		if (i >= 6) s->zsize = ret ? 1 : 3;
		return set(s, ret ? forms[i].ret : call ? forms[i].call : forms[i].jump,
		    b.text, "");
	}
	return invalid;
}

const char *
z80_translate(statement_t *s)
{
	static const char *const blocks[] = {
		"ldi", "ldd", "ldir", "lddr", "cpi", "cpd", "cpir", "cpdr",
		"ini", "ind", "inir", "indr", "outi", "outd", "otir", "otdr"
	};
	static const struct { const char *z80, *intel; } simple[] = {
		{ "nop", "nop" }, { "halt", "hlt" }, { "di", "di" }, { "ei", "ei" },
		{ "rlca", "rlc" }, { "rrca", "rrc" }, { "rla", "ral" }, { "rra", "rar" },
		{ "scf", "stc" }, { "ccf", "cmc" }, { "cpl", "cma" }
	};
	static const struct { const char *z80, *reg, *imm; int accumulator; } alu[] = {
		{ "add", "add", "adi", 1 }, { "adc", "adc", "aci", 1 },
		{ "sbc", "sbb", "sbi", 1 }, { "sub", "sub", "sui", 0 },
		{ "and", "ana", "ani", 0 }, { "xor", "xra", "xri", 0 },
		{ "or", "ora", "ori", 0 }, { "cp", "cmp", "cpi", 0 }
	};
	const char *op = s->opcode;
	if (!*op) return NULL;
	if (!strcmp(op, ".z80")) {
		if (*s->label || *s->first) return invalid;
		*s->opcode = 0;
		return NULL;
	}
	if (!strcmp(op, "db") || !strcmp(op, "dw")) return *s->first ? NULL : invalid;
	if (!strcmp(op, "org") || !strcmp(op, "equ") || !strcmp(op, "ds") ||
	    !strcmp(op, "align") || !strcmp(op, "end"))
		return !*s->second && (*s->first || !strcmp(op, "end")) ? NULL : invalid;
	if (!strcmp(op, "im") || !strcmp(op, "reti") || !strcmp(op, "retn"))
		return "Z80 interrupt modes and interrupt returns require a hardware port";
	if (!strcmp(op, "neg") || !strcmp(op, "rld") || !strcmp(op, "rrd")) {
		if (*s->first) return invalid;
		s->zsize = 2;
		return NULL;
	}
	/* Keep CPI distinct from the 8080 immediate compare used for CP n. */
	for (size_t i = 0; i < sizeof(blocks)/sizeof(*blocks); ++i)
		if (!strcmp(op, blocks[i]))
			return *s->first ? invalid : native(s, 2, "block", blocks[i], "");
	if (!strcmp(op, "daa") || !strcmp(op, "exx")) {
		if (*s->first) return invalid;
		s->zsize = 1;
		return NULL;
	}
	for (size_t i = 0; i < sizeof(simple)/sizeof(*simple); ++i) {
		if (!strcmp(op, simple[i].z80))
			return *s->first ? invalid : set(s, simple[i].intel, "", "");
	}

	/* Use independent scratch operands so rewriting cannot alias a source. */
	char left[256], right[256];
	operand_t a = operand(strcpy(left, s->first)), b = operand(strcpy(right, s->second));
	if (!strcmp(op, "ld")) return load(s, a, b);
	if (!strcmp(op, "djnz")) {
		if (*s->second || a.indirect || !expression(a.text)) return invalid;
		s->relative = 1;
		s->zsize = 2;
		return NULL;
	}
	if (!strcmp(op, "ex") && !a.indirect && !b.indirect &&
	    symbol_equal(a.text, "af") && symbol_equal(b.text, "af'"))
		return native(s, 1, "exaf", "", "");
	if (!strcmp(op, "ex") && a.indirect && symbol_equal(a.text, "sp") &&
	    !b.indirect && (s->index_reg = index_name(b.text)))
		return native(s, 2, "ixex", "", "");
	if (!strcmp(op, "bit") || !strcmp(op, "set") || !strcmp(op, "res")) {
		long bit = symbol_number(s->first);
		const char *target = b.byte ? b.byte : indexed(s, b);
		if (bit < 0 || bit > 7 || !target) return invalid;
		s->first[0] = '0' + bit;
		s->first[1] = 0;
		strcpy(s->second, target);
		s->zsize = s->index_reg ? 4 : 2;
		if (!strcmp(op, "set")) strcpy(s->opcode, "setbit");
		return NULL;
	}
	if (!strcmp(op, "rlc") || !strcmp(op, "rrc") || !strcmp(op, "rl") ||
	    !strcmp(op, "rr") || !strcmp(op, "sla") || !strcmp(op, "sra") || !strcmp(op, "srl")) {
		const char *offset = a.byte ? "" : indexed(s, a);
		if (*s->second || !offset) return invalid;
		strcpy(s->second, offset);
		strcpy(s->first, a.byte ? a.byte : "m");
		s->zsize = s->index_reg ? 4 : 2;
		return NULL;
	}
	if (!strcmp(op, "jp") || !strcmp(op, "jr") || !strcmp(op, "call") || !strcmp(op, "ret"))
		return branch(s, op, a, b);
	if (!strcmp(op, "inc") || !strcmp(op, "dec")) {
		int inc = !strcmp(op, "inc");
		if (*s->second) return invalid;
		if (!a.indirect && (s->index_reg = index_name(a.text)))
			return native(s, 2, inc ? "ixinc" : "ixdec", "", "");
		const char *offset = indexed(s, a);
		if (offset) return native(s, 3, inc ? "inr" : "dcr", "m", offset);
		if (a.byte) return set(s, inc ? "inr" : "dcr", a.byte, "");
		if (a.pair) return set(s, inc ? "inx" : "dcx", a.pair, "");
		return invalid;
	}
	if (!strcmp(op, "push") || !strcmp(op, "pop")) {
		if (*s->second || a.indirect) return invalid;
		if (symbol_equal(a.text, "af"))
			return native(s, 1, !strcmp(op, "push") ? "pushaf" : "popaf", "", "");
		if ((s->index_reg = index_name(a.text)))
			return native(s, 2, !strcmp(op, "push") ? "ixpush" : "ixpop", "", "");
		if (!a.pair || !strcmp(a.pair, "sp") || *s->second) return invalid;
		strcpy(s->first, a.pair);
		return NULL;
	}
	if (!strcmp(op, "ex") && b.pair && !strcmp(b.pair, "h")) {
		if (a.indirect && symbol_equal(a.text, "sp")) return set(s, "xthl", "", "");
		if (a.pair && !strcmp(a.pair, "d")) return set(s, "xchg", "", "");
		return invalid;
	}
	if (!strcmp(op, "add") && !a.indirect && (s->index_reg = index_name(a.text))) {
		if (b.pair && strcmp(b.pair, "h")) return native(s, 2, "ixadd", b.pair, "");
		if (!b.indirect && index_name(b.text) == s->index_reg)
			return native(s, 2, "ixadd", "h", "");
		return invalid;
	}
	if (!strcmp(op, "add") && a.pair && !strcmp(a.pair, "h") && b.pair)
		return set(s, "dad", b.pair, "");
	if ((!strcmp(op, "adc") || !strcmp(op, "sbc")) && a.pair && !strcmp(a.pair, "h") && b.pair)
		return native(s, 2, *op == 'a' ? "adc16" : "sbc16", b.pair, "");
	for (size_t i = 0; i < sizeof(alu)/sizeof(*alu); ++i) {
		if (strcmp(op, alu[i].z80)) continue;
		if (alu[i].accumulator) {
			if (!a.byte || strcmp(a.byte, "a")) return invalid;
			a = b;
		} else if (*s->second) return invalid;
		const char *offset = indexed(s, a);
		if (offset) return native(s, 3, alu[i].reg, "m", offset);
		if (a.byte) return set(s, alu[i].reg, a.byte, "");
		if (!a.indirect && expression(a.text)) return set(s, alu[i].imm, a.text, "");
		return invalid;
	}
	if (!strcmp(op, "in") || !strcmp(op, "out")) {
		int in = !strcmp(op, "in");
		operand_t port = in ? b : a, reg = in ? a : b;
		if (port.indirect && symbol_equal(port.text, "c") && reg.byte && !reg.indirect)
			return native(s, 2, in ? "inreg" : "outreg", reg.byte, "");
		if (!reg.byte || strcmp(reg.byte, "a") || !port.indirect || !expression(port.text))
			return invalid;
		return set(s, in ? "in" : "out", port.text, "");
	}
	if (!strcmp(op, "rst")) {
		long addr = symbol_number(s->first);
		if (*s->second || addr < 0 || addr > 56 || addr % 8) return invalid;
		s->first[0] = '0' + addr / 8;
		s->first[1] = 0;
		return NULL;
	}
	return "unsupported Z80 mnemonic or directive";
}
