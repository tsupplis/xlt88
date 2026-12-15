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
	return symbols_constant(context, name, value);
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
		if (done) sites[i].guard = guard_terminator;
	}
	if (!done || i >= p->count || sections[i] != section_code ||
	    !strcmp(p->records[i].statement.opcode, "end")) return 0;
	sites[call].message = sites[first].message = call + 1;
	return 1;
}

/* A local console wrapper may save other registers, but must restore
 * HL and balance its stack before the reader advances to the next byte. */
static int
character_output(const source_program_t *p, const symbol_table_t *symbols, size_t i)
{
	const char *saved[4];
	size_t depth = 0;
	int saves_h = 0;
	long value;
	if (i >= p->count) return 0;
	if (match(&p->records[i].statement, "ret", "", "")) return 1;
	while (i < p->count && match(&p->records[i].statement, "push", NULL, "")) {
		if (depth == 4) return 0;
		saved[depth++] = p->records[i].statement.first;
		if (symbol_equal(saved[depth-1], "h")) saves_h = 1;
		i = next_op(p, i + 1);
	}
	if (!saves_h || i >= p->count || !match(&p->records[i].statement, "mov", "e", "a")) return 0;
	i = next_op(p, i + 1);
	if (i >= p->count || !match(&p->records[i].statement, "mvi", "c", NULL) ||
	    !symbols_constant(symbols, p->records[i].statement.second, &value) || value != 2) return 0;
	i = next_op(p, i + 1);
	if (i >= p->count || !match(&p->records[i].statement, "call", NULL, "") ||
	    p->bindings[i].address != 5) return 0;
	while (depth) {
		i = next_op(p, i + 1);
		if (i >= p->count || !match(&p->records[i].statement, "pop", saved[--depth], "")) return 0;
	}
	i = next_op(p, i + 1);
	return i < p->count && match(&p->records[i].statement, "ret", "", "");
}

/* XTHL / byte loop / XTHL / RET. The two exchanges are a pair.
 * Every entrance must supply a message and no outside jump may enter
 * the loop. The output body either calls a local character routine or
 * saves HL around a direct BDOS character write. */
static int
reader(const source_program_t *p, const symbol_table_t *symbols,
    const unsigned char *sections, compact_site_t *sites, size_t start)
{
	/* A fall-through or DW entry would arrive without the private DS
	 * offset. Include label-only aliases in the check. */
	size_t entry = start;
	while (entry && !*p->records[entry-1].statement.opcode) --entry;
	if (!entry) return 0;
	const char *prev = p->records[entry-1].statement.opcode;
	if (strcmp(prev, "ret") && strcmp(prev, "jmp")) return 0;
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
		    symbols_constant(symbols, ops[k]->first, &value) && value == 127) mask = 1;
		else if (!copy && match(ops[k], "mov", "e", "a")) copy = 1;
		else break;
	}
	if (!step || !mask || !match(ops[k], "jz", NULL, "") ||
	    destination(p, line[k]) != line[n-2]) return 0;
	size_t exit_branch = line[k++];
	if (!copy && k < n-3 && match(ops[k], "mov", "e", "a")) { copy = 1; ++k; }
	if (n-3-k == 1) {
		if (!match(ops[k], "call", NULL, "") ||
		    !character_output(p, symbols, destination(p, line[k]))) return 0;
	} else {
		long value;
		if (n-3-k != 4 || !copy || !match(ops[k], "push", "h", "") ||
		    !match(ops[k+1], "mvi", "c", NULL) ||
		    !symbols_constant(symbols, ops[k+1]->second, &value) || value != 2 ||
		    !match(ops[k+2], "call", NULL, "") || p->bindings[line[k+2]].address != 5 ||
		    !match(ops[k+3], "pop", "h", "")) return 0;
	}
	for (size_t i = 0; i < p->count; ++i) {
		if (i >= entry && i < line[n-1] &&
		    (p->bindings[i].indirect_entry || sites[i].jump_entry)) return 0;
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

/* A command scanner advances three bytes on a mismatch. A matching
 * key loads the next two bytes into HL, then XTHL/RET replaces the
 * caller's return address with the selected CS offset. Require every
 * DW to be a bound instruction entry, and an explicit zero sentinel. */
static int
dispatch(const source_program_t *p, const symbol_table_t *symbols,
    const unsigned char *sections, compact_site_t *sites, size_t exchange)
{
	static const struct { const char *op, *a, *b; } pattern[] = {
		{"lxi","h",NULL}, {"mov","b","a"}, {"mov","a","m"}, {"ora","a",""},
		{"rz","",""}, {"cmp","b",""}, {"jz",NULL,""}, {"inx","h",""},
		{"inx","h",""}, {"inx","h",""}, {"jmp",NULL,""}, {"inx","h",""},
		{"mov","a","m"}, {"inx","h",""}, {"mov","h","m"}, {"mov","l","a"},
		{"xthl","",""}, {"ret","",""}
	};
	size_t line[sizeof(pattern)/sizeof(*pattern)];
	size_t last = sizeof(line)/sizeof(*line) - 1;
	line[last] = next_op(p, exchange + 1);
	if (line[last] >= p->count) return 0;
	for (size_t j = last; j > 0; --j) {
		size_t i = line[j];
		do {
			if (!i) return 0;
			--i;
		} while (!*p->records[i].statement.opcode);
		line[j-1] = i;
	}
	for (size_t j = 0; j <= last; ++j)
		if (!match(&p->records[line[j]].statement, pattern[j].op, pattern[j].a, pattern[j].b))
			return 0;
	if (destination(p, line[6]) != line[11] || destination(p, line[10]) != line[2]) return 0;
	for (size_t i = 0; i < p->count; ++i) {
		if (i > line[0] && i <= exchange &&
		    (p->bindings[i].indirect_entry || sites[i].jump_entry)) return 0;
		if (i == line[6] || i == line[10] || !flow_transfer(&p->records[i].statement)) continue;
		size_t to = destination(p, i);
		if (to > line[0] && to <= exchange) return 0;
	}
	const symbol_t *table = symbol_find(symbols, p->records[line[0]].statement.second);
	if (!table || table->is_equ) return 0;
	size_t i = next_op(p, table->line - 1);
	while (i < p->count && sections[i] == section_data) {
		const statement_t *key = &p->records[i].statement;
		long value;
		if (strcmp(key->opcode, "db") || source_size(key, symbols, -1) != 1 ||
		    !symbols_constant(symbols, key->first, &value) || value < 0 || value > 255) return 0;
		sites[i].guard = guard_key;
		if (!value) return 1;
		i = next_op(p, i + 1);
		if (i >= p->count || sections[i] != section_data) return 0;
		const statement_t *word = &p->records[i].statement;
		const symbol_t *entry = symbol_find(symbols, word->first);
		if (strcmp(word->opcode, "dw") || !entry || entry->is_equ ||
		    sections[entry->line - 1] != section_code || !p->bindings[entry->line - 1].indirect_entry)
			return 0;
		sites[i].guard = guard_word;
		i = next_op(p, i + 1);
	}
	return 0;
}

/* PCHL and JP (IX/IY) can consume a code label or a single DW code pointer.
 * The jump must be reachable only through that load. */
static int
loaded_jump(const source_program_t *p, const symbol_table_t *symbols,
    const unsigned char *sections, compact_site_t *sites, size_t jump)
{
	size_t i = jump;
	do {
		if (!i || *p->records[i].statement.label || p->bindings[i].internal ||
		    p->bindings[i].indirect_entry) return 0;
		--i;
	} while (!*p->records[i].statement.opcode);
	const statement_t *load = &p->records[i].statement;
	char index = p->records[jump].statement.index_reg;
	if (load->index_reg != index) return 0;
	const char *name;
	if (index && match(load, "ixload", NULL, "")) name = load->first;
	else if (!index && match(load, "lxi", "h", NULL)) name = load->second;
	else if (match(load, index ? "ixread" : "lhld", NULL, "")) {
		const symbol_t *ptr = symbol_find(symbols, load->first);
		if (!ptr || ptr->is_equ || sections[ptr->line-1] != section_data) return 0;
		const statement_t *word = &p->records[ptr->line-1].statement;
		if (strcmp(word->opcode, "dw")) return 0;
		sites[ptr->line-1].guard = guard_word;
		name = word->first;
	} else return 0;
	const symbol_t *dest = symbol_find(symbols, name);
	if (!dest || dest->is_equ || sections[dest->line-1] != section_code) return 0;
	size_t to = next_op(p, dest->line-1);
	if (to >= p->count) return 0;
	const statement_t *s = &p->records[to].statement;
	const char *op = s->opcode;
	if (!strcmp(op, "db") || !strcmp(op, "dw") || !strcmp(op, "ds") ||
	    !strcmp(op, "org") || !strcmp(op, "align") || source_size(s, symbols, -1) <= 0) return 0;
	sites[i].jump_load = 1;
	sites[to].jump_entry = 1;
	return 1;
}

int
compact_transfers(const source_program_t *p, const symbol_table_t *symbols,
    const unsigned char *sections, compact_site_t *sites, FILE *diagnostics)
{
	/* Collect all indirect destinations before checking any single-entry
	 * pattern, including jumps that occur later in the source. */
	for (size_t i = 0; i < p->count; ++i) {
		const statement_t *s = &p->records[i].statement;
		if (!strcmp(s->opcode, "end")) break;
		if (!strcmp(s->opcode, "pchl") && !loaded_jump(p, symbols, sections, sites, i)) {
			source_report(diagnostics, &p->records[i], "compact layout: PCHL requires a proven code pointer");
			return 0;
		}
	}
	for (size_t i = 0; i < p->count; ++i) {
		const statement_t *s = &p->records[i].statement;
		if (!strcmp(s->opcode, "end")) break;
		if (!strcmp(s->opcode, "xthl") && !sites[i].exchange &&
		    !dispatch(p, symbols, sections, sites, i) &&
		    !reader(p, symbols, sections, sites, i)) {
			source_report(diagnostics, &p->records[i], "compact layout: unverified XTHL return or inline data");
			return 0;
		}
	}
	return 1;
}
