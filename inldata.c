/* Compact CALL/DB and table transfers. Match structure, never symbol names.
 * Keep the original instructions and labels for flow and liveness analysis. */
#include <string.h>
#include "regions.h"
#include "flow.h"

static size_t
next_op(const source_program_t *p, size_t i)
{
	while (i < p->count && !*p->records[i].statement.opcode) ++i;
	return i;
}

static size_t
destination(const source_program_t *p, size_t i)
{
	long target = p->bindings[i].target;
	return target < 0 ? p->count : next_op(p, target);
}

static int
match(const statement_t *s, const char *op, const char *first, const char *second)
{
	return !strcmp(s->opcode, op) && (!first || symbol_equal(s->first, first)) &&
	    (!second || symbol_equal(s->second, second));
}

static int
constant(void *context, size_t id, const char *name, long *value)
{
	(void)id;
	return symbols_eval(context, name, -1, value);
}

/* The supported reader masks each byte to seven bits. The first
 * terminator must be the last byte, including across DB lines. */
static int
message_bytes(const expr_t *tree, const symbol_table_t *symbols, int *done)
{
	long value;
	if (!tree || *done) return 0;
	if (tree->kind == expr_list)
		return message_bytes(tree->left, symbols, done) && message_bytes(tree->right, symbols, done);
	if (tree->kind == expr_string) {
		for (const char *s = tree->text + 1; s[1]; ++s)
			if (!(*s & 127)) return 0;
		return 1;
	}
	if (!expr_eval(tree, constant, (void *)symbols, -1, &value) || value < 0 || value > 255) return 0;
	*done = !(value & 127);
	return 1;
}

static int
message(const source_program_t *p, const symbol_table_t *symbols,
    const unsigned char *sections, compact_site_t *sites, size_t call)
{
	int done = 0;
	size_t first = next_op(p, call + 1), i = first;
	for (; i < p->count; i = next_op(p, i + 1)) {
		const statement_t *s = &p->records[i].statement;
		if (strcmp(s->opcode, "db")) break;
		if (sections[i] != section_data) return 0;
		const char *error;
		expr_t *tree = expr_parse(s->first, NULL, NULL, 1, &error);
		int valid = message_bytes(tree, symbols, &done);
		expr_destroy(tree);
		if (!valid) return 0;
	}
	if (!done || i >= p->count || sections[i] != section_code ||
	    !strcmp(p->records[i].statement.opcode, "end")) return 0;
	sites[call].message = sites[first].message = call + 1;
	return 1;
}

/* XTHL / byte loop / XTHL / RET. The two exchanges are a pair.
 * Every entrance must supply a message and no outside jump may enter
 * the loop. The output body either calls a local character routine or
 * saves HL around a direct BDOS character write. */
static int
reader(const source_program_t *p, const symbol_table_t *symbols,
    const unsigned char *sections, compact_site_t *sites, size_t start)
{
	size_t line[14], n = 0, calls = 0;
	const statement_t *ops[14];
	for (size_t i = start; i < p->count && n < 14; i = next_op(p, i + 1)) {
		line[n] = i;
		ops[n++] = &p->records[i].statement;
		if (!strcmp(ops[n-1]->opcode, "ret")) break;
	}
	if (n < 9 || !match(ops[1], "mov", "a", "m") ||
	    !match(ops[n-1], "ret", "", "") || !match(ops[n-2], "xthl", "", "") ||
	    !match(ops[n-3], "jmp", NULL, "") || destination(p, line[n-3]) != line[1]) return 0;
	int step = 0, mask = 0, copy = 0;
	size_t k = 2;
	for (; k < n-3; ++k) {
		long value;
		if (!step && match(ops[k], "inx", "h", "")) step = 1;
		else if (!mask && match(ops[k], "ani", NULL, "") &&
		    symbols_eval(symbols, ops[k]->first, -1, &value) && value == 127) mask = 1;
		else if (!copy && match(ops[k], "mov", "e", "a")) copy = 1;
		else break;
	}
	if (!step || !mask || !match(ops[k], "jz", NULL, "") ||
	    destination(p, line[k]) != line[n-2]) return 0;
	size_t exit_branch = line[k++];
	if (!copy && k < n-3 && match(ops[k], "mov", "e", "a")) { copy = 1; ++k; }
	if (n-3-k == 1) {
		if (!match(ops[k], "call", NULL, "") || p->bindings[line[k]].target < 0) return 0;
	} else {
		long value;
		if (n-3-k != 4 || !copy || !match(ops[k], "push", "h", "") ||
		    !match(ops[k+1], "mvi", "c", NULL) ||
		    !symbols_eval(symbols, ops[k+1]->second, -1, &value) || value != 2 ||
		    !match(ops[k+2], "call", NULL, "") || p->bindings[line[k+2]].address != 5 ||
		    !match(ops[k+3], "pop", "h", "")) return 0;
	}
	for (size_t i = 0; i < p->count; ++i) {
		if (!flow_transfer(&p->records[i].statement) || i == line[n-3] || i == exit_branch) continue;
		size_t dest = destination(p, i);
		if (dest < start || dest > line[n-1]) continue;
		if (dest != start || strcmp(p->records[i].statement.opcode, "call") ||
		    !message(p, symbols, sections, sites, i)) return 0;
		++calls;
	}
	if (!calls) return 0;
	sites[start].exchange = 1;
	sites[line[n-2]].exchange = -1;
	return 1;
}

int
compact_transfers(const source_program_t *p, const symbol_table_t *symbols,
    const unsigned char *sections, compact_site_t *sites, FILE *diagnostics)
{
	for (size_t i = 0; i < p->count; ++i) {
		const statement_t *s = &p->records[i].statement;
		if (!strcmp(s->opcode, "end")) break;
		if (!strcmp(s->opcode, "xthl") && !sites[i].exchange && !sites[i].dispatch &&
		    !reader(p, symbols, sections, sites, i)) {
			source_report(diagnostics, &p->records[i], "compact layout: unverified XTHL return or inline data");
			return 0;
		}
	}
	return 1;
}
