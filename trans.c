/*
 * Copyright (c) 2021 Brian Callahan <bcallah@openbsd.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "trans.h"
#include "z80emit.h"
#include "osrecog.h"
#include "flags.h"
#include "flow.h"
#include "fcb.h"
#include "regions.h"

typedef struct translation {
	const emitter_t *out;
	target_program_t *program;
	FILE *diagnostics;
	const backend_t *target;
	bdos_emit_t service;
	compact_site_t *site;
	statement_t statement;
	const symbol_table_t *symbols;
	const source_program_t *source;
	unsigned long source_line;
	const source_record_t *record;
	int errors;
	int z80; /* Native extensions require Z80 flag semantics throughout. */
	unsigned zhelpers[z80_helper_count];
	int label_number;
	int origin_seen;
	long target_origin;
	int regions_sorted;
	int image_started;
	long bdos_function;
	os_values_t bdos_values;
	int fcb_call, grow_fcb, far_read;
	size_t limit_step;
	const unsigned short *live_after;
	const unsigned short *live_before;
	const unsigned char *redundant;
	size_t consumed;
	size_t exchange_end; /* Closing XCHG of one operation on exchanged pairs. */
	unsigned long byte_countdown;
	unsigned short live;
	int auxiliary_dead;
	int noncarry_dead;
	int inverted_ac; /* Native AF is the complement of source AC. */
	unsigned long ac_return; /* Shared repair and RET in this origin. */
	unsigned char *ac_entries; /* Alternate entries for transfers with inverted AC. */
	size_t last_origin;
	unsigned long service_return;
	unsigned char return_selector;
	size_t service_psw[5]; /* CALL 5 and up to four following POPs. */
	unsigned char psw_selector;
	size_t psw_return[4]; /* First full PSW return, indexed by preceding pair pops remaining. */
} translation_t;

static void
note(translation_t *ctx, const char *rule, int applied, int bytes, const char *reason)
{
	target_note(ctx->program, ctx->source_line, rule, applied, bytes, reason);
}

static void
diagnose(translation_t *ctx, const char *message, const char *detail)
{
	char text[768];
	snprintf(text, sizeof(text), "%s%s", message, detail);
	if (ctx->record) source_report(ctx->diagnostics, ctx->record, text);
	else fprintf(ctx->diagnostics, "xlt88:%lu: %s\n", ctx->source_line, text);
	emit(ctx->out, output_error_comment, NULL, value(operand_immediate, ctx->source_line), no_operand);
	++ctx->errors;
}

static int
equal_name(const char *left, const char *right)
{
	return symbol_equal(left, right);
}

static long
address(translation_t *ctx, const char *text)
{
	return symbol_value(ctx->symbols, text);
}

static long
source_value(translation_t *ctx)
{
	long result, pc = ctx->symbols->addresses[ctx->source_line - 1];
	return symbols_eval(ctx->symbols, ctx->statement.first, pc, &result) ? result : -1;
}

/* Resolve source names before the emitter applies assembler syntax. */
static const char *
canonical_name(void *context, const char *name, int *is_equ, size_t *id)
{
	const translation_t *ctx = context;
	const symbol_t *symbol = symbol_find(ctx->symbols, name);
	*is_equ = symbol != NULL && symbol->is_equ;
	if (id) *id = symbol ? symbol->id : 0;
	return symbol != NULL ? symbol->preferred : NULL;
}

static operand_t
reg(const char *name)
{
	return operand(operand_register, name);
}

static operand_t
expr(translation_t *ctx, const char *text)
{
	operand_t operand = operand(operand_expression, text);
	operand.resolve = canonical_name;
	operand.symbols = ctx;
	operand.source_line = ctx->source_line;
	return operand;
}

static operand_t
register_operand(const char *name, int wide)
{
	static const char *const narrow[] = {"al", "ch", "cl", "dh", "dl", "bh", "bl"};
	const size_t length = strcspn(name, " \t");
	const int letter = tolower((unsigned char)*name);

	if (wide) {
		if (length == 1) {
			switch (letter) {
			case 'b': return reg("cx");
			case 'd': return reg("dx");
			case 'h': return reg("bx");
			}
		}
		if (length == 2 && (name[0] == 'S' || name[0] == 's') &&
		    (name[1] == 'P' || name[1] == 'p'))
			return reg("sp");
		if (length == 3 && equal_name(name, "psw"))
			return reg("ax");
	} else if (length == 1) {
		if (letter >= 'a' && letter <= 'e')
			return reg(narrow[letter - 'a']);
		if (letter == 'h') return reg("bh");
		if (letter == 'l') return reg("bl");
		if (letter == 'm') return operand(operand_byte_memory, "bx");
	}
	return operand(operand_memory, name);
}

static operand_t
read_operand(translation_t *ctx, const char *name)
{
	operand_t op = register_operand(name, 0);
	if (op.kind == operand_byte_memory) op.use_es = ctx->far_read;
	return op;
}

static void
nop(translation_t *ctx)
{
	instruction(ctx->out, "nop", no_operand, no_operand);
}

static void
load_hl(translation_t *ctx, operand_t src);

static int zero_pair(translation_t *ctx);

static void
lxi(translation_t *ctx)
{
	if (!ctx->exchange_end && symbol_number(ctx->statement.second) == 0 &&
	    !equal_name(ctx->statement.first, "sp") && zero_pair(ctx)) return;
	if (equal_name(ctx->statement.first, "h")) {
		load_hl(ctx, expr(ctx, ctx->statement.second));
		return;
	}
	if (equal_name(ctx->statement.first, "sp") && ctx->target->stack_segment != NULL)
		ctx->target->stack_segment(ctx->out);
	instruction(ctx->out, "mov", register_operand(ctx->statement.first, 1), expr(ctx, ctx->statement.second));
}

static void
store_indirect(translation_t *ctx, const char *pair, operand_t src)
{
	instruction(ctx->out, "mov", reg("di"), register_operand(pair, 1));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "mov", operand(operand_memory, "di"), src);
}

static void
stax(translation_t *ctx)
{
	store_indirect(ctx, ctx->statement.first, reg("al"));
}

static void
inx(translation_t *ctx)
{
	note(ctx, "word-flags", ctx->noncarry_dead, 2, ctx->noncarry_dead ?
	    "INC preserves the only potentially live flag, carry" : "non-carry flags need preservation");
	/* Native INC/DEC preserve carry even when other flags are dead. */
	if (ctx->noncarry_dead) {
		instruction(ctx->out, "inc", register_operand(ctx->statement.first, 1), no_operand);
		return;
	}
	instruction(ctx->out, "lahf", no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "inc", register_operand(ctx->statement.first, 1), no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "sahf", no_operand, no_operand);
}

static void
inr(translation_t *ctx)
{
	instruction(ctx->out, "inc", register_operand(ctx->statement.first, 0), no_operand);
}

/* Collect a single-entry window. Even a numeric target with no user
 * label must keep its own instruction. Comments still emit on their lines. */
static size_t
entry_window(const translation_t *ctx, const statement_t **items, size_t *lines, size_t count)
{
	size_t n = 0;
	for (size_t i = ctx->source_line - 1; i < ctx->source->count && n < count; ++i) {
		const source_record_t *r = &ctx->source->records[i];
		const source_binding_t *b = &ctx->source->bindings[i];
		if (r->problem || b->problem) break;
		if (n && (*r->statement.label || b->internal || b->indirect_entry ||
		    b->code_alignment || ctx->redundant[i])) {
			if (n == 1 && count > 2)
				target_note(ctx->program, ctx->source_line, "sequence", 0, 0,
				    ctx->redundant[i] ? "next copy already removed" :
				    b->code_alignment ? "alignment boundary" : "another entry must remain addressable");
			break;
		}
		if (!*r->statement.opcode) continue;
		lines[n] = i;
		items[n++] = &r->statement;
	}
	return n;
}

/* Only register transfers opt into windows across Z80 source. */
static size_t
window(const translation_t *ctx, const statement_t **items, size_t *lines, size_t count)
{
	return ctx->z80 ? 0 : entry_window(ctx, items, lines, count);
}

static int
byte_op(const statement_t *s, const char *op, const char *first, const char *second)
{
	return !strcmp(s->opcode, op) && equal_name(s->first, first) && equal_name(s->second, second);
}

/* Adding a word to zero copies it, clears carry and preserves SZAP.
 * The second instruction must have no independent entry. */
static int
zero_pair(translation_t *ctx)
{
	const statement_t *s[2];
	size_t line[2];
	if (window(ctx, s, line, 2) == 2) {
		int hl = equal_name(ctx->statement.first, "h");
		if (!strcmp(s[1]->opcode, "dad") && !equal_name(s[1]->first, "h") &&
		    (hl || equal_name(ctx->statement.first, s[1]->first)) &&
		    line[1] + 1 != ctx->limit_step) {
			unsigned flags = ctx->live_after[line[1]] & flag_all;
			operand_t src = register_operand(s[1]->first, 1);
			int clear = !hl && !(flags & ~flag_carry);
			if (hl) instruction(ctx->out, "mov", reg("bx"), src);
			else if (clear) instruction(ctx->out, "xor", src, src);
			else instruction(ctx->out, "mov", src, expr(ctx, ctx->statement.second));
			if (!clear && (flags & flag_carry)) {
				emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
				instruction(ctx->out, "clc", no_operand, no_operand);
			}
			note(ctx, "zero-add", 1, 2 + hl + ((flags & ~flag_carry) ? 6 : 0) -
			    (!clear && (flags & flag_carry)), "addition of zero clears carry and preserves the other word");
			ctx->consumed = line[1] - line[0];
			return 1;
		}
		if (hl && byte_op(s[1], "xchg", "", "")) return 0;
	}
	if (ctx->live & flag_all) return 0;
	operand_t pair = register_operand(ctx->statement.first, 1);
	instruction(ctx->out, "xor", pair, pair);
	note(ctx, "zero-pair", 1, 1, "all flags are dead after the zero load");
	return 1;
}

/* LHLD and LXI H followed by XCHG leave the loaded value in DE.
 * The old DE must still reach HL if either half can be observed. */
static void
load_hl(translation_t *ctx, operand_t src)
{
	const statement_t *s[2];
	size_t line[2];
	int direct = ctx->exchange_end != 0;
	if (!direct && window(ctx, s, line, 2) == 2 && byte_op(s[1], "xchg", "", "")) {
		direct = !(ctx->live_after[line[1]] & reg_hl);
		note(ctx, "load-de", direct, 2, direct ? "load directly into DE" : "old DE is needed in HL");
		if (direct) ctx->consumed = line[1] - line[0];
	}
	instruction(ctx->out, "mov", reg(direct ? "dx" : "bx"), src);
}

/* After PUSH AX or POP AX, AH holds the source accumulator. A single
 * register copy can take it directly when AL need not be restored. */
static int
copy_saved_a(translation_t *ctx)
{
	const statement_t *s[2];
	size_t line[2];
	if (!(ctx->live & reg_a) || window(ctx, s, line, 2) != 2 ||
	    strcmp(s[1]->opcode, "mov") || !equal_name(s[1]->second, "a") ||
	    equal_name(s[1]->first, "m") || equal_name(s[1]->first, "a") ||
	    (ctx->live_after[line[1]] & reg_a) || unused_copy(s[1], ctx->live_after[line[1]]))
		return 0;
	note(ctx, "psw-copy", 1, 2, "copy the saved accumulator from AH before A is replaced");
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "mov", register_operand(s[1]->first, 0), reg("ah"));
	ctx->consumed = line[1] - line[0];
	return 1;
}

/* AH already contains the source PSW flags. */
static void
push_image(translation_t *ctx)
{
	instruction(ctx->out, "xchg", reg("al"), reg("ah"));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "push", reg("ax"), no_operand);
	if (copy_saved_a(ctx)) return;
	note(ctx, "push-psw", !(ctx->live & reg_a), 2, ctx->live & reg_a ? "A must be restored" : "A is dead after the push");
	if (ctx->live & reg_a) {
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		instruction(ctx->out, "xchg", reg("al"), reg("ah"));
	}
}

/* x86 AF records a nibble borrow, while 8080 AC records its inverse. */
static void
invert_auxiliary_carry(translation_t *ctx)
{
	note(ctx, "omit-ac", ctx->auxiliary_dead, 5, ctx->auxiliary_dead ?
	    "AC is dead" : "8080 AC requires inverted borrow");
	ctx->inverted_ac = !ctx->auxiliary_dead;
}

/* Preserve the corrected image in AH for a following PSW save. XOR
 * changes native flags, so even a subsequent carry use requires SAHF. */
static void
repair_ac(translation_t *ctx, int restore)
{
	instruction(ctx->out, "lahf", no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "xor", reg("ah"), value(operand_immediate, 16));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	if (restore) {
		instruction(ctx->out, "sahf", no_operand, no_operand);
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	}
	ctx->inverted_ac = 0;
}

/* A second entry immediately before a routine can repair AF for callers
 * that arrive with inverted AC. Keep normal calls and jumps at the original
 * label. Never put the repair on a fall-through, alias or aligned entry. */
static int
ac_entry(const translation_t *ctx, size_t i, long target)
{
	if (target < 0 || i < ctx->last_origin || ctx->regions_sorted ||
	    ctx->source->bindings[target].code_alignment) return 0;
	/* A conditional transfer skips the repair on fall-through. For a
	 * jump, live_after also includes the taken edge, so inspect only
	 * the continuation. A call must account for its return as well. */
	const char *op = ctx->statement.opcode;
	if (*op == 'j') {
		if (strcmp(op, "jmp") && (i + 1 >= ctx->source->count ||
		    (ctx->live_before[i+1] & flag_auxiliary))) return 0;
	} else if (strcmp(op, "call") && (ctx->live_after[i] & flag_auxiliary)) return 0;
	/* A backward transfer can reuse an emitted entry, never create one. */
	if ((size_t)target <= i) return ctx->ac_entries[target];
	for (size_t j = (size_t)target; j > i; ) {
		const statement_t *s = &ctx->source->records[--j].statement;
		if (*s->opcode) return !strcmp(s->opcode, "ret") || !strcmp(s->opcode, "jmp") ||
		    !strcmp(s->opcode, "pchl");
		if (*s->label || ctx->source->bindings[j].internal) return 0;
	}
	return 0;
}

/* Carry the inverted representation only down a single fall-through
 * path. A taken jump may bypass repair only if its target kills AC.
 * A conditional RET can repair inside its taken arm under the dual
 * condition. Flush before labels so other entries skip our correction. */
static void
advance_ac(translation_t *ctx, size_t i)
{
	const source_binding_t *b = &ctx->source->bindings[i];
	const statement_t *s = &ctx->statement;
	const char *op = s->opcode;
	if (!*s->label && !b->internal && !b->indirect_entry && !b->code_alignment &&
	    !b->problem && !ctx->record->problem) {
		if (!*op || !strcmp(op, "nop") || !strcmp(op, "mov") || !strcmp(op, "mvi") ||
		    !strcmp(op, "lda") || !strcmp(op, "sta") || !strcmp(op, "cmc") ||
		    !strcmp(op, "stc") || !strcmp(op, "daa") || !strcmp(op, "ret") ||
		    !strcmp(op, "push") || (!strcmp(op, "pop") && !equal_name(s->first, "psw")) ||
		    (!strcmp(op, "lxi") && !equal_name(s->first, "sp"))) return;
		if (*op == 'j' && strcmp(op, "jmp") && b->target >= 0 &&
		    !(ctx->live_before[b->target] & flag_auxiliary)) {
			note(ctx, "defer-ac", 1, 0, "taken branch discards AC");
			return;
		}
		if ((*op == 'c' || *op == 'j') && flow_transfer(s) && ac_entry(ctx, i, b->target)) {
			int shared = ctx->ac_entries[b->target];
			note(ctx, *op == 'j' ? "share-ac-jump" : "share-ac-call", 1, shared ? 5 : 0,
			    shared ? "reuse the target's AC repair" : "place AC repair before the normal entry");
			ctx->ac_entries[b->target] = 1;
			return;
		}
		if ((!strcmp(op, "rz") || !strcmp(op, "rnz") || !strcmp(op, "rc") ||
		    !strcmp(op, "rnc") || !strcmp(op, "rp") || !strcmp(op, "rm") ||
		    !strcmp(op, "rpe") || !strcmp(op, "rpo")) && i + 1 < ctx->source->count &&
		    !(ctx->live_before[i+1] & flag_auxiliary)) {
			note(ctx, "defer-ac", 1, 0, "only the return path needs AC");
			return;
		}
	}
	note(ctx, "defer-ac", 0, 0, "entry or instruction requires canonical flags");
	repair_ac(ctx, 1);
}

static void
counter_step(translation_t *ctx)
{
	operand_t counter = reg("cx");
	counter.loop_counter = 1;
	instruction(ctx->out, "dec", counter, no_operand);
}

static void
dcr(translation_t *ctx)
{
	if (ctx->source_line == ctx->byte_countdown) {
		counter_step(ctx);
		return;
	}
	instruction(ctx->out, "dec", register_operand(ctx->statement.first, 0), no_operand);
	invert_auxiliary_carry(ctx);
}

/* Widen a literal B/C count only for a closed, straight-line byte loop.
 * The body neither consumes flags nor accesses BC. Entry through the
 * initializer is essential since the other half of CX becomes scratch. */
static int
byte_loop(translation_t *ctx)
{
	const char *counter = ctx->statement.first;
	int high = equal_name(counter, "b");
	if (!high && !equal_name(counter, "c")) return 0;
	const source_program_t *p = ctx->source;
	size_t first = ctx->source_line, body = first, step, branch;
	while (body < p->count && !*p->records[body].statement.opcode) ++body;
	for (step = body; step < p->count; ++step) {
		const statement_t *s = &p->records[step].statement;
		if (byte_op(s, "dcr", counter, "")) break;
		if (!*s->opcode || !strcmp(s->opcode, "nop") ||
		    byte_op(s, "inx", "h", "") || byte_op(s, "inx", "d", "") ||
		    byte_op(s, "ldax", "d", "") || byte_op(s, "stax", "d", "") ||
		    byte_op(s, "mov", "m", "a") || byte_op(s, "mov", "a", "m") ||
		    (!strcmp(s->opcode, "mvi") && equal_name(s->first, "m"))) continue;
		return 0;
	}
	if (step == p->count) return 0;
	branch = step + 1;
	while (branch < p->count && !*p->records[branch].statement.opcode) ++branch;
	if (branch == p->count || strcmp(p->records[branch].statement.opcode, "jnz")) return 0;
	long dest = p->bindings[branch].target, count = symbol_number(ctx->statement.second);
	/* No body instruction can read the other byte or non-carry flags.
	 * Only the exit edge can observe them, not the loop back edge. */
	unsigned exit_live = branch + 1 < p->count ? ctx->live_before[branch + 1] : live_all;
	const char *why = NULL;
	if (dest < (long)first || dest > (long)body) why = "branch does not return to the loop head";
	else if (count < 0 || count > 255) why = "count is not a byte literal";
	else if (exit_live & (high ? reg_c : reg_b)) why = "other half of BC is live";
	else if (exit_live & (flag_all & ~flag_carry)) why = "decrement flags are live";
	for (size_t i = 0; !why && i < p->count; ++i) {
		const source_binding_t *b = &p->bindings[i];
		if (b->opaque_entry || !strcmp(p->records[i].statement.opcode, "pchl") ||
		    (i >= first && i <= branch && (b->indirect_entry || b->code_alignment)) ||
		    (i != branch && b->target >= (long)first && b->target <= (long)branch))
			why = "another entry or layout barrier is possible";
	}
	if (why) {
		note(ctx, "byte-counter", 0, 0, why);
		return 0;
	}
	/* A zero initial byte wraps for 256 iterations, not 65536. */
	instruction(ctx->out, "mov", reg("cx"), value(operand_immediate, count ? count : 256));
	ctx->byte_countdown = step + 1;
	note(ctx, "byte-counter", 1, 0, "wider load trades one byte for a smaller decrement");
	return 1;
}

static const char *const *pair_for(const char *name, int high);

static void
mvi(translation_t *ctx)
{
	if (!ctx->z80 && byte_loop(ctx)) return;
	const statement_t *s[2];
	size_t line[2];
	long a = symbol_number(ctx->statement.second);
	if (a >= 0 && a <= 255 && entry_window(ctx, s, line, 2) == 2 &&
	    !strcmp(s[1]->opcode, "mvi")) {
		long b = symbol_number(s[1]->second);
		for (int high = 0; high < 2; ++high) {
			const char *const *pair = pair_for(s[0]->first, high);
			if (!pair || !equal_name(pair[1-high], s[1]->first) || b < 0 || b > 255) continue;
			operand_t dst = register_operand(pair[1], 1);
			long word = high ? a*256+b : b*256+a;
			int clear = !word && !(ctx->live_after[line[1]] & flag_all);
			if (clear) instruction(ctx->out, "xor", dst, dst);
			else instruction(ctx->out, "mov", dst, value(operand_immediate, word));
			note(ctx, "pair-load", 1, 1 + clear, "combine two byte literals into one word");
			ctx->consumed = line[1] - line[0];
			return;
		}
	}
	instruction(ctx->out, "mov", register_operand(ctx->statement.first, 0), expr(ctx, ctx->statement.second));
}

static void
rlc(translation_t *ctx)
{
	instruction(ctx->out, "rol", reg("al"), value(operand_immediate, 1));
}

static void
add_pair(translation_t *ctx)
{
	const char *pair = ctx->statement.first;
	operand_t dst = reg(ctx->exchange_end ? "dx" : "bx");
	operand_t src = register_operand(pair, 1);
	if (ctx->exchange_end) {
		if (equal_name(pair, "h")) src = reg("dx");
		if (equal_name(pair, "d")) src = reg("bx");
	}
	note(ctx, "dad-flags", ctx->noncarry_dead, 6, ctx->noncarry_dead ?
	    "only carry can be live" : "preserve non-carry flags across ADD");
	if (ctx->noncarry_dead) {
		instruction(ctx->out, "add", dst, src);
		return;
	}
	/* Drop the saved carry, then shift ADD's carry into its place.
	 * Restore the full image last so no rotate follows SAHF. */
	instruction(ctx->out, "lahf", no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "shr", reg("ah"), value(operand_immediate, 1));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "add", dst, src);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "rcl", reg("ah"), value(operand_immediate, 1));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "sahf", no_operand, no_operand);
}

static void
dad(translation_t *ctx)
{
	add_pair(ctx);
	if (ctx->source_line == ctx->limit_step) {
		/* If the trial endpoint exceeds FFFFh, force the following
		 * unsigned comparison past the decremented memory limit.
		 * MOV and JNC leave the flags from DAD intact. */
		int done = ctx->label_number++;
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		instruction(ctx->out, "jnc", operand(operand_internal_label, NULL), value(operand_immediate, done));
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		instruction(ctx->out, "mov", reg("bx"), value(operand_immediate, 65535));
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		emit(ctx->out, output_internal_definition, NULL, value(operand_immediate, done), no_operand);
	}
}

static void
ldax(translation_t *ctx)
{
	instruction(ctx->out, "mov", reg("si"), register_operand(ctx->statement.first, 1));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	/* LODSB reads before stepping SI. SI is scratch, so either direction
	 * is safe and the caller's direction flag need not change. */
	note(ctx, "lodsb", !ctx->far_read, 1, ctx->far_read ?
	    "explicit ES read required" : "SI is scratch after the DS byte load");
	if (!ctx->far_read) {
		instruction(ctx->out, "lodsb", no_operand, no_operand);
		return;
	}
	operand_t memory = operand(operand_memory, "si");
	memory.use_es = ctx->far_read;
	instruction(ctx->out, "mov", reg("al"), memory);
}

static void
dcx(translation_t *ctx)
{
	const statement_t *s[4];
	size_t line[4];
	if (equal_name(ctx->statement.first, "b") && window(ctx, s, line, 4) == 4 &&
	    !strcmp(s[3]->opcode, "jnz") &&
	    ((byte_op(s[1], "mov", "a", "b") && byte_op(s[2], "ora", "c", "")) ||
	     (byte_op(s[1], "mov", "a", "c") && byte_op(s[2], "ora", "b", "")))) {
		unsigned live = ctx->live_after[line[3]];
		if (!(live & (reg_a | flag_all))) {
			note(ctx, "word-counter", 1, 4, "DEC supplies Z and neither successor needs A or flags");
			counter_step(ctx);
			ctx->consumed = line[2] - line[0];
			return;
		}
		note(ctx, "word-counter", 0, 0, live & reg_a ? "A is live after JNZ" : "flags are live after JNZ");
	}
	note(ctx, "word-flags", ctx->noncarry_dead, 2, ctx->noncarry_dead ?
	    "DEC preserves the only potentially live flag, carry" : "non-carry flags need preservation");
	/* Native INC/DEC preserve carry even when other flags are dead. */
	if (ctx->noncarry_dead) {
		instruction(ctx->out, "dec", register_operand(ctx->statement.first, 1), no_operand);
		return;
	}
	instruction(ctx->out, "lahf", no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "dec", register_operand(ctx->statement.first, 1), no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "sahf", no_operand, no_operand);
}

static void
rrc(translation_t *ctx)
{
	instruction(ctx->out, "ror", reg("al"), value(operand_immediate, 1));
}

static void
ral(translation_t *ctx)
{
	instruction(ctx->out, "rcl", reg("al"), value(operand_immediate, 1));
}

static void
rar(translation_t *ctx)
{
	instruction(ctx->out, "rcr", reg("al"), value(operand_immediate, 1));
}

static void
shld(translation_t *ctx)
{
	operand_t memory = expr(ctx, ctx->statement.first);
	memory.kind = operand_memory;
	instruction(ctx->out, "mov", memory, reg(ctx->exchange_end ? "dx" : "bx"));
}

static void
daa(translation_t *ctx)
{
	/* A single ADD of 00/06/60/66 produces the required S,Z,P and AC.
	 * High correction always sets C, even if the addition did not wrap.
	 * With no high correction A <= 99h, so ADD always clears C. */
	int save = (ctx->live & reg_e) != 0;
	const int label = ctx->label_number++;
	note(ctx, "daa-scratch", !save, 2, save ?
	    "E must survive decimal adjustment" : "DL available without a stack save");
	if (save) {
		instruction(ctx->out, "push", reg("dx"), no_operand);
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	}
	instruction(ctx->out, "lahf", no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "mov", reg("dl"), reg("al"));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "and", reg("dl"), value(operand_immediate, 15));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "cmp", reg("dl"), value(operand_immediate, 9));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "mov", reg("dl"), value(operand_immediate, 6));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "ja", operand(operand_internal_label, "daa_high"), value(operand_immediate, label));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "test", reg("ah"), value(operand_immediate, 16));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	if (ctx->inverted_ac) note(ctx, "daa-borrow", 1, 5, "test the inverse AF directly");
	instruction(ctx->out, ctx->inverted_ac ? "jz" : "jnz",
	    operand(operand_internal_label, "daa_high"), value(operand_immediate, label));
	ctx->inverted_ac = 0;
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "mov", reg("dl"), value(operand_immediate, 0));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	emit(ctx->out, output_internal_definition, "daa_high", value(operand_immediate, label), no_operand);
	instruction(ctx->out, "cmp", reg("al"), value(operand_immediate, 154));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "jae", operand(operand_internal_label, "daa_add"), value(operand_immediate, label));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "test", reg("ah"), value(operand_immediate, 1));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "jz", operand(operand_internal_label, "daa_low"), value(operand_immediate, label));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	emit(ctx->out, output_internal_definition, "daa_add", value(operand_immediate, label), no_operand);
	instruction(ctx->out, "add", reg("dl"), value(operand_immediate, 96));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "add", reg("al"), reg("dl"));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "stc", no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "jmp", operand(operand_internal_label, "daa_done"), value(operand_immediate, label));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	emit(ctx->out, output_internal_definition, "daa_low", value(operand_immediate, label), no_operand);
	instruction(ctx->out, "add", reg("al"), reg("dl"));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	emit(ctx->out, output_internal_definition, "daa_done", value(operand_immediate, label), no_operand);
	if (save) instruction(ctx->out, "pop", reg("dx"), no_operand);
}

static void
lhld(translation_t *ctx)
{
	operand_t memory = expr(ctx, ctx->statement.first);
	if (ctx->target->memory_limit && source_value(ctx) == ctx->target->memory_limit)
		ctx->limit_step = flow_limit_step(ctx->source, ctx->source_line - 1, symbol_number);
	memory.kind = operand_memory;
	load_hl(ctx, memory);
}

static void
cma(translation_t *ctx)
{
	instruction(ctx->out, "not", reg("al"), no_operand);
}

static void
sta(translation_t *ctx)
{
	operand_t memory = expr(ctx, ctx->statement.first);
	memory.kind = operand_memory;
	instruction(ctx->out, "mov", memory, reg("al"));
}

static void
stc(translation_t *ctx)
{
	instruction(ctx->out, "stc", no_operand, no_operand);
}

static void
lda(translation_t *ctx)
{
	operand_t memory = expr(ctx, ctx->statement.first);
	memory.kind = operand_memory;
	const statement_t *s[2];
	size_t line[2];
	if (window(ctx, s, line, 2) == 2 && !strcmp(s[1]->opcode, "mov") &&
	    equal_name(s[1]->second, "a") && !equal_name(s[1]->first, "m") &&
	    !equal_name(s[1]->first, "a")) {
		if (!(ctx->live_after[line[1]] & reg_a)) {
			note(ctx, "direct-load", 1, 1, "load straight into the destination byte because A is dead");
			instruction(ctx->out, "mov", register_operand(s[1]->first, 0), memory);
			ctx->consumed = line[1] - line[0];
			return;
		}
		note(ctx, "direct-load", 0, 0, "A is live after the copy");
	}
	instruction(ctx->out, "mov", reg("al"), memory);
}

static void
cmc(translation_t *ctx)
{
	instruction(ctx->out, "cmc", no_operand, no_operand);
}

static const char *const halves[][2] = {{"c", "b"}, {"e", "d"}, {"l", "h"}};

static const char *const *
pair_for(const char *name, int high)
{
	for (size_t i = 0; i < sizeof(halves) / sizeof(*halves); ++i)
		if (equal_name(name, halves[i][high])) return halves[i];
	return NULL;
}

/* A byte comparison returns the last byte tested in A. When either
 * outcome exposes it, keep that assignment on both paths. */
static void
compare_byte(translation_t *ctx, const char *lhs, const char *rhs, unsigned live)
{
	operand_t left = register_operand(lhs, 0);
	if (live & reg_a) {
		instruction(ctx->out, "mov", reg("al"), left);
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		left = reg("al");
	}
	instruction(ctx->out, "cmp", left, register_operand(rhs, 0));
}

/* RNZ observes only Z, so the two exits can share a single AC repair.
 * A word CMP preserves equality in either order and unsigned ordering
 * only when the high bytes are compared first. */
static int
compare_pair(translation_t *ctx, const statement_t **s, unsigned live)
{
	if (!byte_op(s[2], "rnz", "", "") || !byte_op(s[5], "ret", "", "") ||
	    strcmp(s[1]->opcode, "cmp") || *s[1]->second) return 0;
	for (int k = 0; k < 2; ++k) {
		const char *const *d = pair_for(s[0]->second, k);
		const char *const *r = pair_for(s[1]->first, k);
		if (!d || !r || !byte_op(s[3], "mov", "a", d[1-k]) ||
		    !byte_op(s[4], "cmp", r[1-k], "")) continue;
		if (!(live & (reg_a | flag_sign | flag_auxiliary | flag_parity)) &&
		    (k || !(live & flag_carry))) {
			note(ctx, "word-compare", 1, 9, k ? "only equality and unsigned order can matter" :
			    "low byte first and only equality can matter");
			instruction(ctx->out, "cmp", register_operand(d[1], 1), register_operand(r[1], 1));
		} else {
			note(ctx, "word-compare", 0, 0, live & reg_a ? "last compared byte needed in A" :
			    (!k && (live & flag_carry)) ? "low byte first with live carry" : "byte-specific flags are live");
			note(ctx, "compare-tail", 1, 1 + ((live & reg_a) ? 0 : 4) + ((live & flag_auxiliary) ? 5 : 0),
			    "both exits can share a return and any AC repair");
			int done = ctx->label_number++;
			compare_byte(ctx, d[k], r[k], live);
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			instruction(ctx->out, "jnz", operand(operand_internal_label, NULL), value(operand_immediate, done));
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			compare_byte(ctx, d[1-k], r[1-k], live);
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			emit(ctx->out, output_internal_definition, NULL, value(operand_immediate, done), no_operand);
			ctx->auxiliary_dead = !(live & flag_auxiliary);
			invert_auxiliary_carry(ctx);
		}
		return 1;
	}
	return 0;
}

/* A is just a temporary for these tests. Restrict both operands to
 * registers so memory addressing and segment selection stay unchanged. */
static int
register_test(translation_t *ctx, const statement_t *load, const statement_t *test, unsigned live)
{
	operand_t lhs = register_operand(load->second, 0);
	if ((live & reg_a) || lhs.kind != operand_register || equal_name(load->second, "a")) return 0;
	if (byte_op(test, "ora", "a", "")) {
		note(ctx, "register-test", 1, live & flag_auxiliary ? 1 : 2, "test the source byte because A is dead");
		if (live & flag_auxiliary) instruction(ctx->out, "cmp", lhs, value(operand_immediate, 0));
		else instruction(ctx->out, "or", lhs, lhs);
		return 1;
	}
	if (strcmp(test->opcode, "cmp") || *test->second) return 0;
	operand_t rhs = register_operand(test->first, 0);
	if (rhs.kind != operand_register || equal_name(test->first, "a")) return 0;
	note(ctx, "register-test", 1, 2, "compare registers directly because A is dead");
	instruction(ctx->out, "cmp", lhs, rhs);
	ctx->auxiliary_dead = !(live & flag_auxiliary);
	invert_auxiliary_carry(ctx);
	return 1;
}

/* BC, DE and HL occupy CX, DX and BX. A word operation has the same
 * carry and sign as its high-byte step, but not Z, parity or AC. */
static int
mov_sequence(translation_t *ctx)
{
	const statement_t *s[6];
	size_t line[6];
	size_t n = ctx->z80 ? entry_window(ctx, s, line, 2) : window(ctx, s, line, 6);
	if (n < 2) return 0;
	if (!equal_name(s[0]->first, "a")) {
		for (int k = 0; k < 2; ++k) {
			const char *const *d = pair_for(s[0]->first, k);
			const char *const *r = pair_for(s[0]->second, k);
			if (!d || !r || !byte_op(s[1], "mov", d[1-k], r[1-k])) continue;
			note(ctx, "pair-copy", 1, 2, "both byte transfers match one register pair");
			instruction(ctx->out, "mov", register_operand(d[1], 1), register_operand(r[1], 1));
			ctx->consumed = line[1] - line[0];
			return 1;
		}
		return 0;
	}
	if (ctx->z80) return 0;
	if (n == 6 && compare_pair(ctx, s, ctx->live_after[line[5]])) {
		ctx->consumed = line[4] - line[0]; /* Leave the common RET. */
		return 1;
	}
	if (!strcmp(s[1]->opcode, "stax") && !equal_name(s[0]->second, "m")) {
		if (!(ctx->live_after[line[1]] & reg_a)) {
			note(ctx, "direct-store", 1, 2, "store the source byte directly because A is dead");
			store_indirect(ctx, s[1]->first, register_operand(s[0]->second, 0));
			ctx->consumed = line[1] - line[0];
			return 1;
		}
		note(ctx, "direct-store", 0, 0, "A is live after the store");
	}
	if (register_test(ctx, s[0], s[1], ctx->live_after[line[1]])) {
		ctx->consumed = line[1] - line[0];
		return 1;
	}
	if (n != 6) return 0;
	unsigned live = ctx->live_after[line[5]];
	const char *const *d = pair_for(s[0]->second, 0);
	const char *const *r = pair_for(s[1]->first, 0);
	if (!d || !r ||
	    !byte_op(s[2], "mov", d[0], "a") || !byte_op(s[3], "mov", "a", d[1]) ||
	    !byte_op(s[5], "mov", d[1], "a")) return 0;
	const char *op;
	if (byte_op(s[1], "sub", r[0], "") && byte_op(s[4], "sbb", r[1], "")) op = "sub";
	else if (byte_op(s[1], "add", r[0], "") && byte_op(s[4], "adc", r[1], "")) op = "add";
	else return 0;
	if (live & (flag_zero | flag_parity | flag_auxiliary)) {
		note(ctx, "word-arithmetic", 0, 0, live & flag_auxiliary ? "high-byte AC is live" :
		    live & flag_zero ? "high-byte Z is live" : "high-byte parity is live");
		return 0;
	}
	note(ctx, "word-arithmetic", 1, live & reg_a ? 8 : 10,
	    live & reg_a ? "word result also needs its high byte in A" : "word result suffices and A is dead");
	instruction(ctx->out, op, register_operand(d[1], 1), register_operand(r[1], 1));
	if (live & reg_a) {
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		instruction(ctx->out, "mov", reg("al"), register_operand(d[1], 0));
	}
	ctx->consumed = line[5] - line[0];
	return 1;
}

static void
mov(translation_t *ctx)
{
	if (ctx->redundant[ctx->source_line - 1]) {
		note(ctx, "register-copy", 1, 2, "registers already equal on all incoming paths");
		return;
	}
	if (unused_copy(&ctx->statement, ctx->live)) {
		note(ctx, "register-copy", 1, 2, equal_name(ctx->statement.first, ctx->statement.second) ?
		    "source and destination are identical" : "destination unused on all paths");
		return;
	}
	if (mov_sequence(ctx)) return;
	note(ctx, "register-copy", 0, 0, equal_name(ctx->statement.first, "m") ||
	    equal_name(ctx->statement.second, "m") ? "memory access required" : "destination is live");
	instruction(ctx->out, "mov", register_operand(ctx->statement.first, 0), read_operand(ctx, ctx->statement.second));
}

static void
hlt(translation_t *ctx)
{
	instruction(ctx->out, "hlt", no_operand, no_operand);
}

static void
add(translation_t *ctx)
{
	instruction(ctx->out, "add", reg("al"), read_operand(ctx, ctx->statement.first));
}

static void
adc(translation_t *ctx)
{
	instruction(ctx->out, "adc", reg("al"), read_operand(ctx, ctx->statement.first));
}

static void
sub(translation_t *ctx)
{
	instruction(ctx->out, "sub", reg("al"), read_operand(ctx, ctx->statement.first));
	invert_auxiliary_carry(ctx);
}

static void
sbb(translation_t *ctx)
{
	instruction(ctx->out, "sbb", reg("al"), read_operand(ctx, ctx->statement.first));
	invert_auxiliary_carry(ctx);
}

static void
emit_8080_and(translation_t *ctx, operand_t operand)
{
	note(ctx, "and-ac", ctx->auxiliary_dead, -1, ctx->auxiliary_dead ?
	    "AC is dead so native AND suffices" : "8080 bit 3 rule is observable");
	if (ctx->auxiliary_dead) {
		instruction(ctx->out, "and", reg("al"), operand);
		return;
	}
	/* On 8080, AC after AND is bit 3 of (old A | operand). An
	 * immediate with that bit set therefore has a constant AC result. */
	if (!strcmp(ctx->statement.opcode, "ani")) {
		long mask = address(ctx, ctx->statement.first);
		if (mask >= 0 && mask <= 255 && (mask & 8)) {
			note(ctx, "constant-ac", 1, -1, "mask bit 3 forces AC set");
			instruction(ctx->out, "and", reg("al"), operand);
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			instruction(ctx->out, "lahf", no_operand, no_operand);
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			instruction(ctx->out, "or", reg("ah"), value(operand_immediate, 16));
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			instruction(ctx->out, "sahf", no_operand, no_operand);
			return;
		}
	}
	note(ctx, "and-scratch", !(ctx->live & reg_e), 2, ctx->live & reg_e ?
	    "E must survive the AND" : "DL available without a stack save");
	if (ctx->live & reg_e) {
		instruction(ctx->out, "push", reg("dx"), no_operand);
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	}
	instruction(ctx->out, "mov", reg("ah"), operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "mov", reg("dl"), reg("al"));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "or", reg("dl"), reg("ah"));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "shl", reg("dl"), value(operand_immediate, 1));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "and", reg("dl"), value(operand_immediate, 16));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "and", reg("al"), reg("ah"));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "lahf", no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "and", reg("ah"), value(operand_immediate, 239));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "or", reg("ah"), reg("dl"));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "sahf", no_operand, no_operand);
	if (ctx->live & reg_e) {
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		instruction(ctx->out, "pop", reg("dx"), no_operand);
	}
}

static void
ana(translation_t *ctx)
{
	emit_8080_and(ctx, read_operand(ctx, ctx->statement.first));
}

static void
emit_8080_logic(translation_t *ctx, const char *op, operand_t src)
{
	note(ctx, "logic-ac", ctx->auxiliary_dead, 2, ctx->auxiliary_dead ?
	    "AC is dead" : "AC must be cleared");
	/* 8080 OR/XOR clear AC. Native OR/XOR leave AF undefined. Comparing
	 * the result with zero supplies S/Z/P and clears AF and CF. For A
	 * against itself, one CMP or SUB gives the entire result directly. */
	if (!ctx->auxiliary_dead && src.kind == operand_register && !strcmp(src.text, "al")) {
		note(ctx, "self-logic", 1, 2, "one instruction produces the result and clears AC");
		if (!strcmp(op, "xor")) instruction(ctx->out, "sub", reg("al"), reg("al"));
		else instruction(ctx->out, "cmp", reg("al"), value(operand_immediate, 0));
		return;
	}
	instruction(ctx->out, op, reg("al"), src);
	if (!ctx->auxiliary_dead) {
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		instruction(ctx->out, "cmp", reg("al"), value(operand_immediate, 0));
	}
}

static void
xra(translation_t *ctx)
{
	emit_8080_logic(ctx, "xor", read_operand(ctx, ctx->statement.first));
}

static void
ora(translation_t *ctx)
{
	emit_8080_logic(ctx, "or", read_operand(ctx, ctx->statement.first));
}

static void
cmp(translation_t *ctx)
{
	instruction(ctx->out, "cmp", reg("al"), read_operand(ctx, ctx->statement.first));
	invert_auxiliary_carry(ctx);
}

static void
push(translation_t *ctx)
{
	if (equal_name(ctx->statement.first, "psw")) {
		if (ctx->inverted_ac) {
			note(ctx, "push-image", !(ctx->live & flag_all), 2, ctx->live & flag_all ?
			    "flags live past PUSH PSW" : "use corrected AH directly for PUSH PSW");
			repair_ac(ctx, ctx->live & flag_all);
		} else {
			instruction(ctx->out, "lahf", no_operand, no_operand);
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		}
		push_image(ctx);
	} else {
		instruction(ctx->out, "push", register_operand(ctx->statement.first, 1), no_operand);
	}
}

static void
conditional(translation_t *ctx, const char *inverse, void (*body)(translation_t *))
{
	/* A conditional BDOS dispatch may allocate more labels inside body. */
	int skip = ctx->label_number++;
	instruction(ctx->out, inverse, operand(operand_internal_label, NULL), value(operand_immediate, skip));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	body(ctx);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	emit(ctx->out, output_internal_definition, NULL, value(operand_immediate, skip), no_operand);
}

static void
adi(translation_t *ctx)
{
	instruction(ctx->out, "add", reg("al"), expr(ctx, ctx->statement.first));
}

static void
rst(translation_t *ctx)
{
	if (!ctx->statement.second[0] && source_value(ctx) == 0)
		ctx->target->exit_program(ctx->out);
	else
		diagnose(ctx, "unsupported 8080 restart vector: ", ctx->statement.first);
}

static void
ret(translation_t *ctx)
{
	if (ctx->inverted_ac) {
		if (ctx->ac_return) {
			note(ctx, "share-ac-return", 1, 3, "jump to the same AC correction and RET");
			instruction(ctx->out, "jmp", operand(operand_internal_label, "ac"),
			    value(operand_immediate, ctx->ac_return));
			ctx->inverted_ac = 0;
			return;
		}
		ctx->ac_return = ctx->source_line;
		emit(ctx->out, output_internal_definition, "ac", value(operand_immediate, ctx->ac_return), no_operand);
		repair_ac(ctx, 1);
	}
	instruction(ctx->out, "ret", no_operand, no_operand);
}

static void
rz(translation_t *ctx)
{
	conditional(ctx, "jnz", ret);
}

static int
instruction_boundary(const char *op, long size)
{
	return size > 0 && strcmp(op, "align") && strcmp(op, "db") &&
	    strcmp(op, "dw") && strcmp(op, "ds");
}

/* Preserve the selected spelling even for several labels on one instruction.
 * The instruction itself can be known despite an earlier unknown data size. */
static int
named_instruction(const source_program_t *source, const symbol_table_t *symbols, size_t index)
{
	for (size_t i = index; i < source->count; ++i) {
		const statement_t *item = &source->records[i].statement;
		if (!strcmp(item->opcode, "end") || !strcmp(item->opcode, "org")) break;
		long size = source_size(item, symbols, symbols->addresses[i]);
		if (size) return instruction_boundary(item->opcode, size);
	}
	return 0;
}

/* MAC also spells the current 16-bit address as $ AND 65535. */
static int
current_address(const expr_t *tree)
{
	return tree && (tree->kind == expr_location ||
	    (tree->kind == expr_binary && tree->op == expr_and &&
	    tree->left->kind == expr_location && tree->right->kind == expr_integer &&
	    tree->right->integer == 65535));
}

/* A byte count ending at a zero-size data label can also name the first
 * instruction after the data. Require a contiguous, known data interval. */
static int
data_count(const source_program_t *source, const symbol_table_t *symbols,
    const expr_t *tree)
{
	if (tree->kind != expr_binary || tree->op != expr_minus ||
	    tree->left->kind != expr_symbol || tree->right->kind != expr_symbol) return 0;
	const symbol_t *end = symbol_find(symbols, tree->left->text);
	const symbol_t *start = symbol_find(symbols, tree->right->text);
	if (!start || !end || start->is_equ || end->is_equ || start->line >= end->line ||
	    start->source_address < 0 || end->source_address <= start->source_address ||
	    end->source_address - start->source_address > 255) return 0;
	const statement_t *last = &source->records[end->line - 1].statement;
	if (strcmp(last->opcode, "ds") || source_size(last, symbols, end->source_address)) return 0;
	for (size_t j = start->line - 1; j < end->line - 1; ++j) {
		const char *op = source->records[j].statement.opcode;
		if (*op && strcmp(op, "db") && strcmp(op, "dw") && strcmp(op, "ds")) return 0;
	}
	return 1;
}

/* EQU definitions are scanned independently. Recheck location aliases
 * when used as values so that alias arithmetic stays conservative. */
static int
code_value(const source_program_t *source, const symbol_table_t *symbols,
    const expr_t *tree, size_t index)
{
	if (!tree) return 0;
	if (tree->kind == expr_location)
		return named_instruction(source, symbols, index);
	if (tree->kind == expr_symbol) {
		const symbol_t *symbol = symbol_find(symbols, tree->text);
		return symbol && (!symbol->is_equ || current_address(symbol->expression)) &&
		    named_instruction(source, symbols, symbol->line - 1);
	}
	return code_value(source, symbols, tree->left, index) ||
	    code_value(source, symbols, tree->right, index);
}

/* A DW list can mix data and code pointers. Treat referenced code labels
 * as possible entries even inside expressions. Follow each EQU definition
 * once, so shared subexpressions do not multiply the work. */
static void
bind_word_entries(const source_program_t *source, const symbol_table_t *symbols,
    source_binding_t *bindings, const expr_t *tree, unsigned char *visited)
{
	if (!tree) return;
	if (tree->kind != expr_symbol) {
		bind_word_entries(source, symbols, bindings, tree->left, visited);
		bind_word_entries(source, symbols, bindings, tree->right, visited);
		return;
	}
	const symbol_t *target = symbol_find(symbols, tree->text);
	if (!target || visited[target->id - 1]) return;
	visited[target->id - 1] = 1;
	if (target->is_equ)
		bind_word_entries(source, symbols, bindings, target->expression, visited);
	else if (named_instruction(source, symbols, target->line - 1))
		bindings[target->line - 1].indirect_entry = 1;
}

static int
exposes_code(const source_program_t *source, const symbol_table_t *symbols,
    source_binding_t *bindings, size_t i, unsigned char *visited)
{
	const statement_t *stmt = &source->records[i].statement;
	const char *op = stmt->opcode, *error;
	const char *text = stmt->second[0] ? stmt->second : stmt->first;
	if (!*text || !strcmp(op, "mov") || !strcmp(op, "push") || !strcmp(op, "pop")) return 0;
	expr_t *tree = expr_parse(text, NULL, NULL, !strcmp(op, "dw") || !strcmp(op, "db"), &error);
	int exposed = !tree || code_value(source, symbols, tree, i);
	if (tree && !strcmp(op, "dw")) {
		bind_word_entries(source, symbols, bindings, tree, visited);
		if (tree->kind == expr_symbol) exposed = 0;
	}
	if (exposed && tree) {
		if (!strcmp(op, "equ") && current_address(tree)) {
			bindings[i].indirect_entry = 1;
			exposed = 0;
		}
		else if (!strcmp(op, "mvi") && data_count(source, symbols, tree)) exposed = 0;
	}
	expr_destroy(tree);
	return exposed;
}

/* A zero-width source ALIGN can grow after translation. Keep every alias
 * of the instruction at the aligned address, including indirect pointers.
 * Consecutive power-of-two alignments require only the largest boundary. */
static void
bind_code_alignment(const source_program_t *source, const symbol_table_t *symbols,
    source_binding_t *bindings, size_t i)
{
	const statement_t *s = &source->records[i].statement;
	long alignment;
	if (!named_instruction(source, symbols, i) ||
	    !symbols_eval(symbols, s->first, symbols->addresses[i], &alignment)) return;
	bindings[i].transparent = 1;
	while (i) {
		const statement_t *prev = &source->records[i - 1].statement;
		if (!strcmp(prev->opcode, "ds") &&
		    source_size(prev, symbols, symbols->addresses[i - 1]) == 0)
			bindings[i - 1].transparent = 1;
		if (*prev->opcode && strcmp(prev->opcode, "equ") && !bindings[i - 1].transparent) break;
		--i;
	}
	if (alignment > bindings[i].code_alignment) bindings[i].code_alignment = (int)alignment;
}

/* Bind once in the original address space. The same records drive code
 * emission, incoming selector facts, flag liveness and address proofs. */
static void
bind_transfer(const source_program_t *source, const symbol_table_t *symbols,
    source_binding_t *bindings, size_t index)
{
	const statement_t *stmt = &source->records[index].statement;
	const char *alias = symbol_alias(symbols, stmt->first);
	const symbol_t *label = alias ? symbol_find(symbols, alias) : NULL;
	source_binding_t *b = &bindings[index];
	long offset, bound = -1, last = 0xff;
	int numeric = alias && symbol_number(alias) >= 0;

	if (stmt->second[0]) {
		b->problem = "unsupported transfer target expression: ";
		return;
	}
	if (label && !label->is_equ) {
		b->target = (long)label->line - 1;
		b->address = label->source_address;
		if (!named_instruction(source, symbols, b->target))
			b->problem = "transfer target is not an instruction boundary: ";
		return;
	}
	if (!symbols_eval(symbols, stmt->first, symbols->addresses[index], &offset) || offset < 0) {
		b->problem = "undefined or invalid transfer target: ";
		return;
	}
	b->address = offset;
	if (offset == 0 || offset == 5) return;
	if (offset > 65535) {
		b->problem = "transfer target exceeds a 16-bit address: ";
		return;
	}
	for (size_t i = 0; i < source->count; ++i) {
		const statement_t *item = &source->records[i].statement;
		const char *op = item->opcode;
		long pc = symbols->addresses[i], size;
		if (!strcmp(op, "end")) break;
		if (pc < 0 || !*op || !strcmp(op, "equ") || !strcmp(op, "org")) continue;
		size = source_size(item, symbols, pc);
		if (pc + size > last) last = pc + size;
		if (pc != offset || !instruction_boundary(op, size)) continue;
		if (bound >= 0) {
			b->problem = "ambiguous transfer target: ";
			return;
		}
		bound = (long)i;
	}
	if (numeric) {
		for (size_t i = 0; i < symbols->count; ++i) {
			const symbol_t *item = &symbols->items[i];
			if (item->is_equ || item->source_address != offset) continue;
			if (label) {
				b->problem = "numeric transfer matches multiple labels; use a source name: ";
				return;
			}
			label = item;
		}
	}
	if (bound < 0) {
		/* Preserve literal external monitor calls outside the image. */
		if (!numeric || label || (offset >= 0x100 && offset <= last))
			b->problem = "transfer target is not an instruction boundary: ";
		return;
	}
	b->target = label ? (long)label->line - 1 : bound;
	if (!source->records[b->target].statement.label[0]) bindings[b->target].internal = 1;
}

static void
native_fallback(translation_t *ctx)
{
	const char *message = "native BDOS pass-through: CL selects the target service; "
	    "native results/segments apply, including differences for functions 6/13; port review required";
	source_report(ctx->diagnostics, ctx->record, message);
	ctx->target->native_bdos(ctx->out);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	emit(ctx->out, output_comment,
	    "native BDOS pass-through: native results/segments; port review required",
	    no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	emit(ctx->out, output_comment,
	    "CL selects the service; unknown calls retain native function 6/13 behavior",
	    no_operand, no_operand);
}

static void
native_service(translation_t *ctx, long function)
{
	int result;
	if (!function) {
		ctx->target->exit_program(ctx->out);
		return;
	}
	if (ctx->site && ctx->target->split_service &&
	    ctx->target->split_service(ctx->out, function, ctx->source_line, 0)) {
		ctx->site->service = function;
		return;
	}
	if (ctx->fcb_call && ctx->target->sequential_call)
		result = ctx->target->sequential_call(ctx->out, function, ctx->source_line, ctx->fcb_call);
	else result = ctx->fcb_call && ctx->target->file_call ?
	    ctx->target->file_call(ctx->out, function, ctx->source_line) :
	    ctx->service(ctx->out, function, ctx->source_line);
	if (!result && ctx->target->native_bdos) {
		native_fallback(ctx);
	} else if (!result) {
		fprintf(ctx->diagnostics, "xlt88:%lu: BDOS function %ld needs a native port for %s\n",
		    ctx->source_line, function, ctx->target->name);
		diagnose(ctx, "cannot translate BDOS transfer: ", ctx->statement.first);
	} else if (result == bdos_space_result) {
		source_report(ctx->diagnostics, ctx->record,
		    "DOS free space requires DOS 2+ and a 24-bit record count. On failure A=L=FFh and DMA is unchanged");
	} else if (result == bdos_single_user) {
		source_report(ctx->diagnostics, ctx->record,
		    "DOS supports only user 0; selecting another user reports an error and exits");
	} else if (result == bdos_name_result) {
		source_report(ctx->diagnostics, ctx->record,
		    "DOS directory search returns a name and first-extent count in DMA slot 0, without further extents or allocation metadata");
	} else if (result == bdos_buffered_result) {
		source_report(ctx->diagnostics, ctx->record,
		    "DOS buffered input: native editing/CR completion; capacities 0..254 supported; 255 reports an error and exits");
	} else if (result == bdos_far_result) {
		char message[256];
		snprintf(message, sizeof(message), "BDOS %ld returns native ES:BX; manual port review required for pointer consumers (only proven indirect reads use ES)", function);
		source_report(ctx->diagnostics, ctx->record, message);
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		emit(ctx->out, output_comment, message, no_operand, no_operand);
	}
}

/* Share a backend-proven common body without weakening candidate guards. */
static int
shared_dispatch(translation_t *ctx)
{
	int done = ctx->label_number++;
	/* The backend alone knows which service bodies have identical contracts.
	 * A guarded set still checks every candidate and retains the native
	 * fallback, including its different ES/result behavior. */
	if (!ctx->fcb_call && ctx->target->shared_bdos &&
	    ctx->target->shared_bdos(NULL, ctx->bdos_values.values, ctx->bdos_values.count)) {
		note(ctx, "shared-bdos", 1, -1, "backend certifies a common service body");
		int body = ctx->label_number++, fallback = ctx->label_number++;
		if (ctx->bdos_values.guarded) {
			instruction(ctx->out, "pushf", no_operand, no_operand);
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			for (int k = 0; k < ctx->bdos_values.count; ++k) {
				int last = k + 1 == ctx->bdos_values.count;
				instruction(ctx->out, "cmp", operand(operand_register, "cl"), value(operand_immediate, ctx->bdos_values.values[k]));
				emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
				instruction(ctx->out, last ? "jne" : "je", operand(operand_internal_label, "svc"),
				    value(operand_immediate, last ? fallback : body));
				emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			}
			emit(ctx->out, output_internal_definition, "svc", value(operand_immediate, body), no_operand);
			instruction(ctx->out, "popf", no_operand, no_operand);
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		}
		ctx->target->shared_bdos(ctx->out, ctx->bdos_values.values, ctx->bdos_values.count);
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		if (ctx->bdos_values.guarded) {
			instruction(ctx->out, "jmp", operand(operand_internal_label, "svc"), value(operand_immediate, done));
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			emit(ctx->out, output_internal_definition, "svc", value(operand_immediate, fallback), no_operand);
			instruction(ctx->out, "popf", no_operand, no_operand);
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			if (ctx->target->native_bdos) native_fallback(ctx);
			else ctx->target->exit_program(ctx->out);
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		}
		emit(ctx->out, output_internal_definition, "svc", value(operand_immediate, done), no_operand);
		return 1;
	}
	return 0;
}

/* Proven sets may omit the final comparison. Memory-derived candidates
 * check every arm and use the backend fallback on a mismatch (DOS exits).
 * No candidate is treated as an exhaustive alias proof. Comparisons preserve the native input flags. */
static void
service_dispatch(translation_t *ctx)
{
	int done;
	if (shared_dispatch(ctx)) return;
	note(ctx, "shared-bdos", 0, 0, "distinct service bodies or FCB handling required");
	if (ctx->bdos_values.count > 1)
		note(ctx, "dispatch-flags", 1, -1, "one saved flag image lasts through selector tests");
	done = ctx->label_number++;
	/* A mismatch only reaches another comparison or the fallback.
	 * Keep one saved image until a body actually takes control. */
	instruction(ctx->out, "pushf", no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	for (int k = 0; k < ctx->bdos_values.count; ++k) {
		int next = ctx->label_number++;
		int last = k + 1 == ctx->bdos_values.count && !ctx->bdos_values.guarded;
		if (!last) {
			instruction(ctx->out, "cmp", operand(operand_register, "cl"), value(operand_immediate, ctx->bdos_values.values[k]));
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			instruction(ctx->out, "jne", operand(operand_internal_label, "svc"), value(operand_immediate, next));
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		}
		instruction(ctx->out, "popf", no_operand, no_operand);
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		native_service(ctx, ctx->bdos_values.values[k]);
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		if (!last) {
			instruction(ctx->out, "jmp", operand(operand_internal_label, "svc"), value(operand_immediate, done));
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			emit(ctx->out, output_internal_definition, "svc", value(operand_immediate, next), no_operand);
		}
	}
	if (ctx->bdos_values.guarded) {
		instruction(ctx->out, "popf", no_operand, no_operand);
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		if (ctx->target->native_bdos) native_fallback(ctx);
		else {
			fprintf(ctx->diagnostics, "xlt88:%lu: memory-loaded BDOS selector checked at runtime; unmatched values terminate the program\n", ctx->source_line);
			ctx->target->exit_program(ctx->out);
		}
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	}
	emit(ctx->out, output_internal_definition, "svc", value(operand_immediate, done), no_operand);
}

static int carry_only(unsigned);

/* A direct JMP 5 already returns to the caller after the native service.
 * The backend must certify both selectors together before we reuse the
 * first body, including its segment preservation and RET. No extra CALL
 * or stack word is introduced. Guarded and adapted services stay local. */
static int
share_service_return(translation_t *ctx)
{
	int restore = !strcmp(ctx->statement.opcode, "call");
	if (!ctx->target->shared_bdos || ctx->fcb_call || ctx->bdos_function <= 0 ||
	    (!restore && strcmp(ctx->statement.opcode, "jmp"))) return 0;
	unsigned char *selector = restore ? &ctx->psw_selector : &ctx->return_selector;
	unsigned long first = restore ? ctx->service_psw[0] : ctx->service_return;
	unsigned char selectors[] = {ctx->bdos_values.values[0], *selector};
	if (!ctx->target->shared_bdos(NULL, selectors, first ? 2 : 1)) return 0;
	const statement_t *s[6];
	size_t line[6], pops = 0;
	if (restore) {
		size_t n = window(ctx, s, line, 6);
		while (pops+1 < n && !strcmp(s[pops+1]->opcode, "pop")) ++pops;
		if (!pops || pops+1 >= n || !byte_op(s[pops], "pop", "psw", "") ||
		    !byte_op(s[pops+1], "ret", "", "")) return 0;
		unsigned live = ctx->live_after[line[pops]];
		if (!(live & flag_all) || carry_only(live)) return 0;
		for (size_t j = 1; j <= pops; ++j) {
			if (j < pops && equal_name(s[j]->first, "psw")) return 0;
			size_t saved = ctx->service_psw[j];
			if (first && (!saved || !equal_name(s[j]->first,
			    ctx->source->records[saved-1].statement.first))) return 0;
		}
	}
	/* Keep straight-line service chains intact. An extra entry before
	 * the last service would prevent sharing an earlier segment save. */
	for (size_t i = ctx->source_line - 1; i > 0; --i) {
		const statement_t *here = &ctx->source->records[i].statement;
		const statement_t *prev = &ctx->source->records[i-1].statement;
		if (*here->label || ctx->source->bindings[i].internal ||
		    !strcmp(prev->opcode, "org") || !strcmp(prev->opcode, "ret")) break;
		if (!flow_transfer(prev)) continue;
		if (!strcmp(prev->opcode, "call") && ctx->source->bindings[i-1].address == 5) {
			note(ctx, "share-service-return", 0, 0, "keep a straight-line service chain");
			return 0;
		}
		break;
	}
	const char *label = restore ? "spw" : "svr";
	if (!first) {
		if (restore)
			for (size_t j = 0; j <= pops; ++j) ctx->service_psw[j] = line[j]+1;
		else ctx->service_return = ctx->source_line;
		*selector = selectors[0];
		if (*ctx->statement.label) emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		emit(ctx->out, output_internal_definition, label, value(operand_immediate, ctx->source_line), no_operand);
		return 0;
	}
	note(ctx, "share-service-return", 1, -1, "backend certifies a common service and return");
	instruction(ctx->out, "jmp", operand(operand_internal_label, label), value(operand_immediate, first));
	if (restore) ctx->consumed = line[pops+1] - line[0];
	return 1;
}

static void
transfer(translation_t *ctx, int tail)
{
	const source_binding_t *binding = &ctx->source->bindings[ctx->source_line - 1];
	long offset = binding->address;
	if (binding->problem) {
		diagnose(ctx, binding->problem, ctx->statement.first);
		return;
	}
	if (binding->target >= 0) {
		const char *name = ctx->source->records[binding->target].statement.label;
		if (*name)
			instruction(ctx->out, tail ? "jmp" : "call",
			    operand(operand_branch, symbol_find(ctx->symbols, name)->preferred), no_operand);
		else
			instruction(ctx->out, tail ? "jmp" : "call", operand(operand_internal_label, "src"),
			    value(operand_immediate, binding->target));
		return;
	}

	switch (offset) {
	case 0:
		ctx->target->exit_program(ctx->out);
		break;
	case 5:
		if (share_service_return(ctx)) return;
		if (!ctx->bdos_values.count) {
			if (ctx->target->native_bdos) native_fallback(ctx);
			else {
				diagnose(ctx, "BDOS call needs a statically proven function in C: ", ctx->statement.first);
				break;
			}
		} else {
			if (ctx->bdos_values.count == 1 && !ctx->bdos_values.guarded) native_service(ctx, ctx->bdos_values.values[0]);
			else service_dispatch(ctx);
		}
		if (tail && ctx->bdos_function != 0) {
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			ret(ctx);
		}
		break;
	default:
		instruction(ctx->out, tail ? "jmp" : "call", value(operand_branch, offset), no_operand);
		break;
	}
}

static void
call(translation_t *ctx)
{
	if (ctx->site && ctx->site->message) {
		instruction(ctx->out, "mov", reg("si"), ((operand_t){
		    .kind = operand_internal_label, .text = "msg", .value = ctx->site->message }));
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	}
	if (ctx->inverted_ac) {
		long target = ctx->source->bindings[ctx->source_line - 1].target;
		instruction(ctx->out, "call", operand(operand_internal_label, "acall"),
		    value(operand_immediate, target));
		ctx->inverted_ac = 0;
		return;
	}
	transfer(ctx, 0);
}

static void
jmp(translation_t *ctx)
{
	long target = ctx->source->bindings[ctx->source_line - 1].target;
	if (ctx->inverted_ac && target >= 0 && ctx->ac_entries[target] &&
	    (ctx->live_before[target] & flag_auxiliary)) {
		instruction(ctx->out, "jmp", operand(operand_internal_label, "acall"),
		    value(operand_immediate, target));
		ctx->inverted_ac = 0;
		return;
	}
	transfer(ctx, 1);
}

/* DEC must leave both the taken and fall-through flag images intact. */
static void
djnz(translation_t *ctx)
{
	int done = ctx->label_number++;
	instruction(ctx->out, "lahf", no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "dec", reg("ch"), no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "jz", operand(operand_internal_label, NULL), value(operand_immediate, done));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "sahf", no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	jmp(ctx);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	emit(ctx->out, output_internal_definition, NULL, value(operand_immediate, done), no_operand);
	instruction(ctx->out, "sahf", no_operand, no_operand);
}

static void
rnz(translation_t *ctx)
{
	conditional(ctx, "jz", ret);
}

static int
carry_only(unsigned live)
{
	return (live & (reg_a | flag_all)) == flag_carry;
}

/* Share the first complete POP PSW / RET and matching suffixes of its
 * register restores. A jump leaves the caller's stack untouched. Only
 * full flag restores qualify, and window excludes interior entry points. */
static int
share_psw_return(translation_t *ctx)
{
	const statement_t *s[5];
	size_t line[5], pairs = 0;
	size_t n = window(ctx, s, line, 5);
	while (pairs < n && !strcmp(s[pairs]->opcode, "pop") &&
	    !equal_name(s[pairs]->first, "psw")) ++pairs;
	if (pairs + 1 >= n || !byte_op(s[pairs], "pop", "psw", "") ||
	    !byte_op(s[pairs+1], "ret", "", ""))
		return 0;
	unsigned live = ctx->live_after[line[pairs]];
	if (!(live & flag_all) || carry_only(live)) return 0;
	size_t *tail = ctx->psw_return;
	if (!tail[0])
		for (size_t j = 0; j <= pairs; ++j) tail[j] = line[pairs-j] + 1;
	if (!tail[pairs]) return 0;
	if (tail[pairs] == ctx->source_line) {
		if (*ctx->statement.label) emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		emit(ctx->out, output_internal_definition, "psw", value(operand_immediate, ctx->source_line), no_operand);
		return 0;
	}
	for (size_t j = 0; j < pairs; ++j) {
		const statement_t *saved = &ctx->source->records[tail[pairs-j]-1].statement;
		if (!equal_name(saved->first, s[j]->first)) return 0;
	}
	note(ctx, "share-psw-return", 1, 2 + pairs, "identical register pops, PSW restore and RET");
	instruction(ctx->out, "jmp", operand(operand_internal_label, "psw"), value(operand_immediate, tail[pairs]));
	ctx->consumed = line[pairs+1] - line[0];
	return 1;
}

static void
pop(translation_t *ctx)
{
	if (share_psw_return(ctx)) return;
	if (equal_name(ctx->statement.first, "psw")) {
		instruction(ctx->out, "pop", reg("ax"), no_operand);
		if (!(ctx->live & flag_all) && copy_saved_a(ctx)) return;
		if (carry_only(ctx->live)) {
			/* The low stack byte contains the flags, with CY in bit 0. */
			note(ctx, "psw-carry", 1, 1, "only bit zero of the saved flags is live");
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			instruction(ctx->out, "shr", reg("al"), value(operand_immediate, 1));
			return;
		}
		note(ctx, "pop-psw", !(ctx->live & flag_all), ctx->live & reg_a ? 1 : 3,
		    ctx->live & flag_all ? "restored flags are live" : ctx->live & reg_a ?
		    "only A is live" : "neither A nor flags are live");
		if (ctx->live & (reg_a | flag_all)) {
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			instruction(ctx->out, "xchg", reg("al"), reg("ah"));
		}
		if (ctx->live & flag_all) {
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			instruction(ctx->out, "sahf", no_operand, no_operand);
		}
	} else {
		instruction(ctx->out, "pop", register_operand(ctx->statement.first, 1), no_operand);
	}
}

static void
jnz(translation_t *ctx)
{
	conditional(ctx, "jz", jmp);
}

static void
cnz(translation_t *ctx)
{
	conditional(ctx, "jz", call);
}

static void
jz(translation_t *ctx)
{
	conditional(ctx, "jnz", jmp);
}

static void
cz(translation_t *ctx)
{
	conditional(ctx, "jnz", call);
}

static void
aci(translation_t *ctx)
{
	instruction(ctx->out, "adc", reg("al"), expr(ctx, ctx->statement.first));
}

static void
rnc(translation_t *ctx)
{
	conditional(ctx, "jnae", ret);
}

static void
jnc(translation_t *ctx)
{
	conditional(ctx, "jnae", jmp);
}

static void
out(translation_t *ctx)
{
	instruction(ctx->out, "out", expr(ctx, ctx->statement.first), reg("al"));
}

static void
cnc(translation_t *ctx)
{
	conditional(ctx, "jnae", call);
}

static void
sui(translation_t *ctx)
{
	instruction(ctx->out, "sub", reg("al"), expr(ctx, ctx->statement.first));
	invert_auxiliary_carry(ctx);
}

static void
in(translation_t *ctx)
{
	instruction(ctx->out, "in", reg("al"), expr(ctx, ctx->statement.first));
}

static void
rc(translation_t *ctx)
{
	conditional(ctx, "jnb", ret);
}

static void
jc(translation_t *ctx)
{
	conditional(ctx, "jnb", jmp);
}

static void
cc(translation_t *ctx)
{
	conditional(ctx, "jnb", call);
}

static void
sbi(translation_t *ctx)
{
	instruction(ctx->out, "sbb", reg("al"), expr(ctx, ctx->statement.first));
	invert_auxiliary_carry(ctx);
}

static void
rpo(translation_t *ctx)
{
	conditional(ctx, "jp", ret);
}

static void
jpo(translation_t *ctx)
{
	conditional(ctx, "jp", jmp);
}

static void
xthl(translation_t *ctx)
{
	if (ctx->site && ctx->site->exchange) {
		/* The caller supplied DS:SI. Leave the real CS return offset
		 * on the stack and preserve HL for the duration of the loop. */
		if (ctx->site->exchange > 0) {
			instruction(ctx->out, "push", reg("bx"), no_operand);
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			instruction(ctx->out, "mov", reg("bx"), reg("si"));
		} else instruction(ctx->out, "pop", reg("bx"), no_operand);
		return;
	}
	instruction(ctx->out, "pop", reg("si"), no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "xchg", reg("bx"), reg("si"));
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
	instruction(ctx->out, "push", reg("si"), no_operand);
}

static void
cpo(translation_t *ctx)
{
	conditional(ctx, "jp", call);
}

static void
ani(translation_t *ctx)
{
	emit_8080_and(ctx, expr(ctx, ctx->statement.first));
}

static void
rpe(translation_t *ctx)
{
	conditional(ctx, "jnp", ret);
}

static void
pchl(translation_t *ctx)
{
	instruction(ctx->out, "jmp", reg("bx"), no_operand);
}

static void
jpe(translation_t *ctx)
{
	conditional(ctx, "jnp", jmp);
}

static void
xchg(translation_t *ctx)
{
	if (ctx->source_line == ctx->exchange_end) {
		ctx->exchange_end = 0;
		return;
	}
	/* Keep the middle operation at its source record with its normal
	 * flags and memory width. Only the register assignment changes. */
	const statement_t *s[3];
	size_t line[3];
	size_t n = window(ctx, s, line, 3);
	if (n >= 2 && byte_op(s[1], "xchg", "", "")) {
		note(ctx, "cancel-xchg", 1, 4, "adjacent exchanges cancel");
		ctx->consumed = line[1] - line[0];
		return;
	}
	if (n == 3 && byte_op(s[2], "xchg", "", "")) {
		const char *op = s[1]->opcode;
		if ((!strcmp(op, "dad") && line[1] + 1 != ctx->limit_step) ||
		    ((!strcmp(op, "lhld") || !strcmp(op, "shld") ||
		    (!strcmp(op, "lxi") && equal_name(s[1]->first, "h"))) &&
		    !strchr(s[1]->first, '$') && !strchr(s[1]->second, '$'))) {
			note(ctx, "exchange-pair", 1, 4, "operate directly on DE between exchanges");
			ctx->exchange_end = line[2] + 1;
			return;
		}
	}
	instruction(ctx->out, "xchg", reg("bx"), reg("dx"));
}

static void
cpe(translation_t *ctx)
{
	conditional(ctx, "jnp", call);
}

static void
xri(translation_t *ctx)
{
	emit_8080_logic(ctx, "xor", expr(ctx, ctx->statement.first));
}

static void
rp(translation_t *ctx)
{
	conditional(ctx, "js", ret);
}

static void
jp(translation_t *ctx)
{
	conditional(ctx, "js", jmp);
}

static void
di(translation_t *ctx)
{
	instruction(ctx->out, "cli", no_operand, no_operand);
}

static void
cp(translation_t *ctx)
{
	conditional(ctx, "js", call);
}

static void
ori(translation_t *ctx)
{
	emit_8080_logic(ctx, "or", expr(ctx, ctx->statement.first));
}

static void
rm(translation_t *ctx)
{
	conditional(ctx, "jns", ret);
}

static void
sphl(translation_t *ctx)
{
	if (ctx->target->stack_segment != NULL)
		ctx->target->stack_segment(ctx->out);
	instruction(ctx->out, "mov", reg("sp"), reg("bx"));
}

static void
jm(translation_t *ctx)
{
	conditional(ctx, "jns", jmp);
}

static void
ei(translation_t *ctx)
{
	instruction(ctx->out, "sti", no_operand, no_operand);
}

static void
cm(translation_t *ctx)
{
	conditional(ctx, "jns", call);
}

static void
cpi(translation_t *ctx)
{
	instruction(ctx->out, "cmp", reg("al"), expr(ctx, ctx->statement.first));
	invert_auxiliary_carry(ctx);
}

static void
org(translation_t *ctx)
{
	ctx->ac_return = 0;
	ctx->service_return = 0;
	memset(ctx->service_psw, 0, sizeof(ctx->service_psw));
	memset(ctx->psw_return, 0, sizeof(ctx->psw_return));
	long origin, pc = ctx->source_line <= ctx->symbols->address_count ?
	    ctx->symbols->addresses[ctx->source_line - 1] : -1;
	if (ctx->statement.label[0] || ctx->statement.second[0] ||
	    !symbols_eval(ctx->symbols, ctx->statement.first, pc, &origin) || origin < 0 || origin > 65535) {
		diagnose(ctx, "ORG needs a known unlabelled 16-bit source address: ", ctx->statement.first);
		return;
	}
	if (!ctx->origin_seen && !ctx->image_started) {
		if (origin != 0x100) diagnose(ctx, "initial ORG must be 100h; out-of-order regions need an explicit port: ", ctx->statement.first);
	} else if ((!ctx->regions_sorted && (pc < 0 || origin < pc)) || origin < ctx->target_origin) {
		diagnose(ctx, "backward/unknown ORG would overlap source regions: ", ctx->statement.first);
	} else {
		emit(ctx->out, output_origin, NULL, value(operand_immediate, origin), no_operand);
	}
	ctx->origin_seen = 1;
	ctx->target_origin = origin;
}

static void
equ(translation_t *ctx)
{
	emit(ctx->out, output_equate, NULL, expr(ctx, ctx->statement.first), no_operand);
}

/* Each initializer has its own location counter, as in ASM/M80. Emitting
 * separate target directives avoids assembler-dependent meanings of $ in lists. */
static void
data_items(translation_t *ctx, output_kind_t kind)
{
	const char *start = ctx->statement.first, *p = start;
	char quote = 0, part[256];
	for (;;) {
		if (*p == '\'' || *p == '"') {
			if (!quote) quote = *p;
			else if (*p == quote) quote = 0;
		}
		if (!*p || (*p == ',' && !quote)) {
			size_t length = (size_t)(p - start);
			memcpy(part, start, length); part[length] = 0;
			emit(ctx->out, kind, NULL, expr(ctx, part), no_operand);
			if (!*p) break;
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			start = p + 1;
		}
		++p;
	}
}

static void
db(translation_t *ctx)
{
	if (ctx->site && ctx->site->message)
		emit(ctx->out, output_internal_definition, "msg", value(operand_immediate, ctx->site->message), no_operand);
	data_items(ctx, output_data_bytes);
}

static void
dw(translation_t *ctx)
{
	data_items(ctx, output_data_words);
}

static void
ds(translation_t *ctx)
{
	emit(ctx->out, output_reserve_bytes, NULL, expr(ctx, ctx->grow_fcb ? "36" : ctx->statement.first), no_operand);
}

/*
 * Big switch of all 8080 opcodes and their 8086 translations.
 */
static const struct trans {
	const char *op80;
	void (*cb)(translation_t *);
} tab[] = {
	{ "nop", nop },
	{ "lxi", lxi },
	{ "stax", stax },
	{ "inx", inx },
	{ "inr", inr },
	{ "dcr", dcr },
	{ "mvi", mvi },
	{ "rlc", rlc },
	{ "dad", dad },
	{ "ldax", ldax },
	{ "dcx", dcx },
	{ "rrc", rrc },
	{ "ral", ral },
	{ "rar", rar },
	{ "shld", shld },
	{ "daa", daa },
	{ "lhld", lhld },
	{ "cma", cma },
	{ "sta", sta },
	{ "stc", stc },
	{ "lda", lda },
	{ "cmc", cmc },
	{ "mov", mov },
	{ "hlt", hlt },
	{ "add", add },
	{ "adc", adc },
	{ "sub", sub },
	{ "sbb", sbb },
	{ "ana", ana },
	{ "xra", xra },
	{ "ora", ora },
	{ "cmp", cmp },
	{ "rnz", rnz },
	{ "pop", pop },
	{ "jnz", jnz },
	{ "jmp", jmp },
	{ "cnz", cnz },
	{ "push", push },
	{ "adi", adi },
	{ "rst", rst },
	{ "rz", rz },
	{ "ret", ret },
	{ "jz", jz },
	{ "cz", cz },
	{ "call", call },
	{ "aci", aci },
	{ "rnc", rnc },
	{ "jnc", jnc },
	{ "out", out },
	{ "cnc", cnc },
	{ "sui", sui },
	{ "rc", rc },
	{ "jc", jc },
	{ "in", in },
	{ "cc", cc },
	{ "sbi", sbi },
	{ "rpo", rpo },
	{ "jpo", jpo },
	{ "xthl", xthl },
	{ "cpo", cpo },
	{ "ani", ani },
	{ "rpe", rpe },
	{ "pchl", pchl },
	{ "jpe", jpe },
	{ "xchg", xchg },
	{ "cpe", cpe },
	{ "xri", xri },
	{ "rp", rp },
	{ "jp", jp },
	{ "di", di },
	{ "cp", cp },
	{ "ori", ori },
	{ "rm", rm },
	{ "sphl", sphl },
	{ "jm", jm },
	{ "ei", ei },
	{ "cm", cm },
	{ "cpi", cpi },
	{ "org", org },
	{ "equ", equ },
	{ "db", db },
	{ "dw", dw },
	{ "ds", ds }
};

static void
translate(translation_t *ctx)
{
	size_t i;
	long alignment;
	if (!ctx->statement.label[0] && !ctx->statement.opcode[0]) {
		emit(ctx->out, output_comment, ctx->statement.comment, no_operand, no_operand);
		emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		return;
	}

	/* Alignment is explicit and precedes the following data label. */
	if (!strcmp(ctx->statement.opcode, "align")) {
		alignment = source_value(ctx);
		if (ctx->statement.label[0] || ctx->statement.second[0] || alignment < 1 || alignment > 256 ||
		    (alignment & (alignment - 1)) != 0)
			diagnose(ctx, "ALIGN requires an unlabelled power of two (1–256): ", ctx->statement.first);
		else if (!ctx->source->bindings[ctx->source_line - 1].transparent) {
			emit(ctx->out, output_alignment, NULL, value(operand_immediate, alignment), no_operand);
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
			ctx->image_started = 1;
		}
		return;
	}
	if (strcmp(ctx->statement.opcode, "org") && strcmp(ctx->statement.opcode, "equ") && (ctx->statement.opcode[0] || ctx->statement.label[0]))
		ctx->image_started = 1;
	if (ctx->statement.label[0]) {
		const symbol_t *label = symbol_find(ctx->symbols, ctx->statement.label);
		if (!label) {
			diagnose(ctx, "symbol table missing source definition: ", ctx->statement.label);
			return;
		}
		emit(ctx->out, output_label, label->preferred,
		    value(operand_immediate, strcmp(ctx->statement.opcode, "equ") != 0), no_operand);
	}

	if (ctx->statement.index_reg && *ctx->statement.second) {
		long offset;
		if (!symbols_constant(ctx->symbols, ctx->statement.second, &offset) ||
		    offset < -128 || offset > 127) {
			diagnose(ctx, "unresolved or out-of-range Z80 index displacement: ", ctx->statement.second);
			return;
		}
		ctx->statement.displacement = (signed char)offset;
	}
	enum z80_helper helper = ctx->z80 ? z80_helper_for(&ctx->statement) : z80_inline;
	if (ctx->statement.zsize && !strcmp(ctx->statement.opcode, "djnz"))
		djnz(ctx);
	else if (ctx->zhelpers[helper] >= 2 && (!ctx->program->controls ||
	    !ctx->program->controls[ctx->source_line].no_size)) {
		z80_shared_call(ctx->out, helper, register_operand(ctx->statement.first, 1));
		note(ctx, "z80-helper", 1, -1, "shared operation uses one extra stack word");
	} else if (ctx->z80 && z80_emit(ctx->out, &ctx->statement, ctx->source_line,
	    register_operand, expr(ctx, ctx->statement.first), ctx->far_read, ctx->target)) {
		/* Native extension emitted. */
	} else if (ctx->statement.opcode[0] != '\0') {
		for (i = 0; i < sizeof(tab) / sizeof(tab[0]); i++) {
			if (!strcmp(ctx->statement.opcode, tab[i].op80)) {
				tab[i].cb(ctx);
				break;
			}
		}
		if (i == sizeof(tab) / sizeof(tab[0]))
			diagnose(ctx, "unsupported mnemonic or directive: ", ctx->statement.opcode);
	}

	if (ctx->statement.comment[0])
		emit(ctx->out, output_comment, ctx->statement.comment, no_operand, no_operand);
	emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
}

static long
recognition_value(void *context, const char *text)
{
	translation_t *ctx = context;
	long value;
	return symbols_eval(ctx->symbols, text, -1, &value) ? value : -1;
}

static int
translate_program(const source_program_t *program, const symbol_table_t *symbols, const backend_t *backend,
    target_program_t *target, FILE *diagnostics)
{
	emitter_t builder = target_builder(target);
	translation_t translation = {
		.out = &builder, .program = target, .diagnostics = diagnostics, .target = backend,
		.bdos_function = -1, .symbols = symbols, .source = program
	};
	translation_t *ctx = &translation;
	size_t i;
	long *functions = NULL;
	os_values_t *sets = NULL;
	unsigned short *live = NULL;
	unsigned char *far_reads = NULL;
	fcb_plan_t fcbs = {0};
	region_plan_t regions = {0};

	source_program_t view = *program;
	unsigned short *entry = NULL;
	unsigned char *redundant = calloc(program->count ? program->count : 1, 1);
	unsigned char *visited = calloc(symbols->count ? symbols->count : 1, 1);
	source_binding_t *bindings = calloc(program->count ? program->count : 1, sizeof(*bindings));
	ctx->ac_entries = calloc(program->count ? program->count : 1, 1);
	if (!bindings || !visited || !ctx->ac_entries) { diagnose(ctx, "cannot allocate boundary bindings", ""); goto cleanup; }
	for (i = 0; i < program->count; ++i) {
		const statement_t *stmt = &program->records[i].statement;
		if (!strcmp(stmt->opcode, "org")) ctx->last_origin = i;
		if (stmt->zsize && strcmp(stmt->opcode, "djnz")) ctx->z80 = 1;
		bindings[i].address = bindings[i].target = -1;
		if (flow_transfer(stmt)) {
			bind_transfer(program, symbols, bindings, i);
			bindings[i].opaque_entry = bindings[i].target < 0 &&
			    bindings[i].address != 0 && bindings[i].address != 5;
		}
		else if (!strcmp(stmt->opcode, "align")) bind_code_alignment(program, symbols, bindings, i);
		else bindings[i].opaque_entry = exposes_code(program, symbols, bindings, i, visited);
	}
	view.bindings = bindings;
	ctx->source = program = &view;
	if (!recognize_os_sets(program, recognition_value, ctx, &sets) ||
	    !(functions = malloc((program->count ? program->count : 1) * sizeof(*functions)))) {
		diagnose(ctx, "cannot allocate OS annotations", "");
		goto cleanup;
	}
	if (!backend->native_bdos) guard_saved_selectors(program, sets);
	for (i = 0; i < program->count; ++i) {
		functions[i] = sets[i].count == 1 && !sets[i].guarded ? sets[i].values[0] : -1;
		source_binding_t *b = &bindings[i];
		if (!b->problem && b->target < 0 && flow_transfer(&program->records[i].statement))
			b->ignores_flags = b->address == 0 || (b->address == 5 && functions[i] > 0 &&
			    backend->shared_bdos && backend->shared_bdos(NULL, sets[i].values, 1));
	}
	if (!redundant || !register_analysis(program, &live, &entry, redundant,
	    target->controls, target->trace)) {
		diagnose(ctx, "cannot allocate flag analysis", "");
		goto cleanup;
	}
	if (backend->far_result && !flow_far_reads(program, functions, backend->far_result, &far_reads)) {
		diagnose(ctx, "cannot allocate far pointer analysis", "");
		goto cleanup;
	}
	if ((backend->file_call && !fcb_analyze_sets(program, symbols, functions, sets, &fcbs, diagnostics)) ||
	    (backend->sequential_call && !fcb_sequential(program, symbols, functions, sets, &fcbs, diagnostics))) {
		++ctx->errors;
		goto cleanup;
	}
	if (!(target->compact ? compact_regions : regions_build)(program, symbols, &regions, diagnostics)) {
		++ctx->errors;
		goto cleanup;
	}
	ctx->regions_sorted = regions.reordered;
	ctx->origin_seen = target->compact;
	ctx->live_after = live;
	ctx->live_before = entry;
	ctx->redundant = redundant;
	emit(ctx->out, output_header, backend->name, no_operand, no_operand);
	if (ctx->z80 && !target->compact) z80_storage(ctx->out, 0);
	if (ctx->z80 && target->opt_size && !target->compact) {
		for (i = 0; i < program->count; ++i) {
			const source_record_t *r = &program->records[i];
			if (!strcmp(r->statement.opcode, "end")) break;
			enum z80_helper helper = z80_helper_for(&r->statement);
			if (helper && (!target->controls || !target->controls[r->line].no_size))
				++ctx->zhelpers[helper];
		}
		z80_helpers(ctx->out, ctx->zhelpers);
	}
	ctx->service = backend->bdos;
	if (fcbs.slots) backend->prepare_sequential(ctx->out, fcbs.slots);
	if (backend->prepare) {
		unsigned char used[256] = {0};
		for (i = 0; i < program->count; ++i) {
			if (!strcmp(program->records[i].statement.opcode, "end")) break;
			if (bindings[i].address != 5 || bindings[i].target >= 0) continue;
			for (unsigned j = 0; j < sets[i].count; ++j) used[sets[i].values[j]] = 1;
		}
		ctx->service = backend->prepare(ctx->out, used);
	}
	for (size_t position = 0; position <= regions.count; ++position) {
		if (target->compact && position == regions.code_count) {
			if (ctx->inverted_ac) repair_ac(ctx, 1);
			target->source_line = 0;
			emit(ctx->out, output_data_segment, NULL, no_operand, no_operand);
			if (ctx->z80) z80_storage(ctx->out, 1);
			/* Keep service storage before user data. Programs often
			 * use the end of their final DS as a free-memory pointer. */
			for (size_t j = 0; j < program->count; ++j)
				if (regions.sites[j].service)
					backend->split_service(ctx->out, regions.sites[j].service, j + 1, 1);
		}
		if (position == regions.count) break;
		i = regions.order[position];
		ctx->site = regions.sites ? &regions.sites[i] : NULL;
		const source_record_t *record = &program->records[i];
		ctx->source_line = record->line;
		target->source_line = record->line;
		ctx->record = record;
		ctx->statement = record->statement;
		if (ctx->consumed) {
			--ctx->consumed;
			ctx->statement.opcode[0] = 0;
		} else if (ctx->inverted_ac) advance_ac(ctx, i);
		if (ctx->ac_entries[i]) {
			emit(ctx->out, output_internal_definition, "acall", value(operand_immediate, i), no_operand);
			repair_ac(ctx, 1);
		}
		if (bindings[i].code_alignment > 1) {
			/* Sequential execution may cross target-only padding. */
			emit(ctx->out, output_alignment, NULL, value(operand_immediate, bindings[i].code_alignment),
			    value(operand_immediate, 0x90));
			emit(ctx->out, output_line_end, NULL, no_operand, no_operand);
		}
		if (bindings[i].internal) emit(ctx->out, output_internal_definition, "src", value(operand_immediate, i), no_operand);
		ctx->live = live[i];
		ctx->auxiliary_dead = !(ctx->live & flag_auxiliary);
		ctx->noncarry_dead = !(ctx->live & (flag_all & ~flag_carry));
		ctx->far_read = far_reads && far_reads[i];
		ctx->bdos_function = functions[i];
		ctx->bdos_values = sets[i];
		ctx->fcb_call = fcbs.calls ? fcbs.calls[i] : 0;
		ctx->grow_fcb = fcbs.grow && fcbs.grow[i];
		if (record->problem)
			diagnose(ctx, record->problem, "");
		else if (!strcmp(ctx->statement.opcode, "end"))
			break;
		else
			translate(ctx);
	}
	if (ctx->inverted_ac) repair_ac(ctx, 1);
	/* Keep the placement plan alive until the final instruction sizes
	 * and relocated data addresses have been checked. */
	if (!ctx->errors && !target->failed && !target_shrink(target)) {
		target->failed = 1;
		target->error = "cannot allocate branch optimisation";
	}
	if (!ctx->errors && !target->failed && target->compact &&
	    !compact_fits(program, symbols, target, &regions, backend->compact_limit, diagnostics))
		++ctx->errors;
	if (!ctx->errors && !target->failed && !target->compact && !flat_fits(symbols, target, diagnostics))
		++ctx->errors;
cleanup:
	regions_destroy(&regions);
	fcb_destroy(&fcbs);
	free(functions);
	free(sets);
	free(live);
	free(entry);
	free(redundant);
	free(visited);
	free(far_reads);
	free(ctx->ac_entries);
	free(bindings);
	return ctx->errors != 0;
}

int
lower_named(const source_program_t *source, const symbol_table_t *symbols, const backend_t *backend,
    target_program_t *target, FILE *diagnostics)
{
	if (target->compact && !backend->compact_limit) {
		fputs("xlt88: target does not support compact layout\n", diagnostics);
		return 1;
	}
	int result = translate_program(source, symbols, backend, target, diagnostics);
	if (target->failed) {
		char message[512];
		snprintf(message, sizeof(message), "cannot build target program: %s", target->error ? target->error : "allocation failure");
		if (target->error_line && target->error_line <= source->count)
			source_report(diagnostics, &source->records[target->error_line - 1], message);
		else fprintf(diagnostics, "xlt88: %s\n", message);
		return 1;
	}
	return result;
}

int
lower_8080(const source_program_t *source, const backend_t *backend,
    target_program_t *target, FILE *diagnostics)
{
	symbol_table_t symbols = {0};
	int result = 1;
	if (symbols_build(source, &symbols, diagnostics))
		result = lower_named(source, &symbols, backend, target, diagnostics);
	symbols_destroy(&symbols);
	return result;
}
