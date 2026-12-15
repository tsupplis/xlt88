#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "flow.h"

static int
same_name(const char *a, const char *b)
{
	while (*a && *b)
		if (tolower((unsigned char)*a++) != tolower((unsigned char)*b++)) return 0;
	return *a == *b;
}

static int
condition(const char *op)
{
	static const char *const names[] = {"z", "nz", "c", "nc", "p", "m", "pe", "po"};
	for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
		if (!strcmp(op, names[i])) return 1;
	return 0;
}

int
flow_transfer(const statement_t *stmt)
{
	const char *op = stmt->opcode;
	return !strcmp(op, "jmp") || !strcmp(op, "call") || !strcmp(op, "djnz") ||
	    ((*op == 'c' || *op == 'j') && condition(op + 1));
}

static int
data(const char *op)
{
	return !strcmp(op, "db") || !strcmp(op, "dw") || !strcmp(op, "ds") ||
	    !strcmp(op, "equ") || !strcmp(op, "set") || !strcmp(op, "end");
}

static long
destination(const source_program_t *source, const char *name)
{
	long result = -1;
	for (size_t i = 0; i < source->count; ++i) {
		const statement_t *stmt = &source->records[i].statement;
		if (!*stmt->label || !same_name(stmt->label, name)) continue;
		if (result >= 0 || data(stmt->opcode)) return -1;
		result = (long)i;
	}
	return result;
}

static int
ordinary(const char *op)
{
	static const char *const names[] = {
		"", "mov", "mvi", "lxi", "lda", "sta", "lhld", "shld", "ldax", "stax",
		"xchg", "xthl", "sphl", "push", "pop", "nop", "di", "ei", "in", "out",
		"add", "adi", "adc", "aci", "sub", "sui", "sbb", "sbi", "cmp", "cpi",
		"ana", "ani", "xra", "xri", "ora", "ori", "inr", "dcr", "inx", "dcx",
		"dad", "daa", "cma", "stc", "cmc", "rlc", "rrc", "ral", "rar"
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
		if (!strcmp(op, names[i])) return 1;
	return 0;
}

void
flow_destroy(flow_graph_t *graph)
{
	free(graph->nodes);
	memset(graph, 0, sizeof(*graph));
}

int
flow_build(const source_program_t *source, flow_graph_t *graph)
{
	graph->nodes = calloc(source->count ? source->count : 1, sizeof(*graph->nodes));
	if (!graph->nodes) return 0;
	graph->count = source->count;
	for (size_t i = 0; i < source->count; ++i) {
		const source_record_t *record = &source->records[i];
		const statement_t *stmt = &record->statement;
		const char *op = stmt->opcode;
		flow_node_t *node = &graph->nodes[i];
		node->next = i + 1 < source->count ? (long)i + 1 : -1;
		node->target = -1;
		node->conditional = (*op && condition(op + 1)) || !strcmp(op, "djnz");
		/* EQU defines a symbol but emits no bytes and has no entry point. */
		if (record->problem) node->kind = flow_barrier;
		else if (!strcmp(op, "equ") || (source->bindings && source->bindings[i].transparent))
			node->kind = flow_next;
		else if (data(op)) node->kind = flow_barrier;
		else if (!strcmp(op, "jmp") || !strcmp(op, "djnz") || (*op == 'j' && node->conditional)) node->kind = flow_branch;
		else if (!strcmp(op, "call") || (*op == 'c' && node->conditional)) node->kind = flow_call;
		else if (!strcmp(op, "ret") || (*op == 'r' && node->conditional)) node->kind = flow_return;
		else if (!strcmp(op, "pchl") || !strcmp(op, "rst")) node->kind = flow_indirect;
		else node->kind = stmt->zsize || ordinary(op) ? flow_next : flow_barrier;
		if (node->kind == flow_branch || node->kind == flow_call)
			node->target = source->bindings ? source->bindings[i].target : destination(source, stmt->first);
		if ((node->kind == flow_branch || node->kind == flow_return) && !node->conditional)
			node->next = -1;
		if (node->kind == flow_indirect || node->kind == flow_barrier) node->next = -1;
	}
	return 1;
}

static size_t
code_at(const source_program_t *source, long index)
{
	if (index < 0) return source->count;
	size_t i = (size_t)index;
	while (i < source->count && !source->records[i].statement.opcode[0]) ++i;
	return i;
}

/* A capacity loop compares the last permitted byte in DE with the next
 * buffer endpoint in HL. Prove the comparison and its back edge before
 * allowing the target to treat overflow as an out-of-range endpoint. */
size_t
flow_limit_step(const source_program_t *source, size_t load, long (*number)(const char *))
{
	static const struct { const char *op, *first, *second; } scan[] = {
		{"dcx","h",NULL}, {"xchg",NULL,NULL}, {"lhld",NULL,NULL},
		{"inx","b",NULL}, {"push","d",NULL}, {"lxi","d",NULL},
		{"dad","d",NULL}, {"pop","d",NULL}, {"call",NULL,NULL},
		{"jnc",NULL,NULL}, {"dcx","b",NULL}
	}, compare[] = {
		{"mov","a","d"}, {"cmp","h",NULL}, {"rnz",NULL,NULL},
		{"mov","a","e"}, {"cmp","l",NULL}, {"ret",NULL,NULL}
	};
	size_t i = load, loop = 0, step = 0, branch = 0, check = 0;
	if (!source->bindings) return 0;
	for (size_t j = 0; j < sizeof(scan) / sizeof(*scan); ++j) {
		i = code_at(source, (long)i + 1);
		if (i >= source->count) return 0;
		const statement_t *s = &source->records[i].statement;
		if (strcmp(s->opcode, scan[j].op) ||
		    (scan[j].first && !same_name(s->first, scan[j].first))) return 0;
		/* Other strides, including FFFFh for decrement, need wrapping DAD. */
		if (!strcmp(s->opcode, "lxi") && number(s->second) != 128) return 0;
		if (!strcmp(s->opcode, "inx")) loop = i;
		if (!strcmp(s->opcode, "dad")) step = i;
		if (!strcmp(s->opcode, "call")) check = code_at(source, source->bindings[i].target);
		if (!strcmp(s->opcode, "jnc")) branch = i;
	}
	if (code_at(source, source->bindings[branch].target) != loop) return 0;
	for (size_t j = 0; j < sizeof(compare) / sizeof(*compare); ++j) {
		if (check >= source->count) return 0;
		const statement_t *s = &source->records[check].statement;
		if (strcmp(s->opcode, compare[j].op) ||
		    (compare[j].first && !same_name(s->first, compare[j].first)) ||
		    (compare[j].second && !same_name(s->second, compare[j].second))) return 0;
		check = code_at(source, (long)check + 1);
	}
	for (size_t j = 0; j < source->count; ++j) {
		if (!strcmp(source->records[j].statement.opcode, "pchl")) return 0;
		if (j == branch || source->bindings[j].target < 0) continue;
		size_t entry = code_at(source, source->bindings[j].target);
		if (entry > load && entry <= branch) return 0;
	}
	return step + 1;
}
