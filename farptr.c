/* Must analysis for indirect reads of an OS result in ES:HL. Bits 0..2
 * describe BC, DE and HL. Each higher bit describes one saved stack word,
 * starting at the top. Truncation loses facts, never creates them. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "flow.h"

enum { bc = 1, de = 2, hl = 4, pairs = 7, top = 8 };

typedef struct facts {
	unsigned bits;
	int reached, incoming;
} facts_t;

static int
merge(facts_t *to, unsigned bits)
{
	if (to->reached) {
		bits &= to->bits;
		if (bits == to->bits) return 0;
	}
	to->bits = bits;
	to->reached = 1;
	return 1;
}

static unsigned
pair(const char *name)
{
	if (!name[0] || name[1]) return 0;
	switch (tolower((unsigned char)*name)) {
	case 'b': case 'c': return bc;
	case 'd': case 'e': return de;
	case 'h': case 'l': return hl;
	default: return 0;
	}
}

static unsigned
step(const statement_t *s, unsigned bits)
{
	const char *op = s->opcode;
	unsigned dest = pair(s->first);
	if (!strcmp(op, "xchg"))
		return (bits & ~(de | hl)) | ((bits & de) << 1) | ((bits & hl) >> 1);
	if (!strcmp(op, "push"))
		return (bits & pairs) | ((bits & ~pairs) << 1) | ((bits & dest) ? top : 0);
	if (!strcmp(op, "pop"))
		return (bits & pairs & ~dest) | ((bits & top) ? dest : 0) | ((bits >> 1) & ~pairs);
	if (!strcmp(op, "xthl")) return bits & bc;
	if (!strcmp(op, "dad") || !strcmp(op, "lhld")) return bits & ~hl;
	if (!strcmp(op, "sphl") || ((!strcmp(op, "lxi") || !strcmp(op, "inx") ||
	    !strcmp(op, "dcx")) && !dest)) return bits & pairs;
	if (!strcmp(op, "sta") || !strcmp(op, "shld") || !strcmp(op, "stax"))
		return bits & pairs; /* Unproven stores may alias saved words. */
	if (!strcmp(op, "lxi") || !strcmp(op, "mov") || !strcmp(op, "mvi") ||
	    !strcmp(op, "inr") || !strcmp(op, "dcr")) {
		if (tolower((unsigned char)s->first[0]) == 'm') return bits & pairs;
		return bits & ~dest;
	}
	return bits;
}

int
flow_far_reads(const source_program_t *source, const long *functions,
    int (*far_result)(long), unsigned char **reads)
{
	flow_graph_t graph = {0};
	size_t n = source->count;
	facts_t *in = calloc(n ? n : 1, sizeof(*in));
	int changed = 1, indirect = 0, disconnected = 0;
	*reads = calloc(n ? n : 1, 1);
	if (!in || !*reads || !flow_build(source, &graph)) {
		free(in);
		free(*reads);
		*reads = NULL;
		return 0;
	}
	for (size_t i = 0; i < n; ++i) {
		const flow_node_t *node = &graph.nodes[i];
		if (node->target >= 0) in[node->target].incoming = 1;
		if (node->kind == flow_indirect) indirect = 1;
		/* Vector entries cannot inherit ES provenance from direct edges. */
		if (source->bindings[i].indirect_entry) merge(&in[i], 0);
	}
	for (size_t i = 0; i < n; ++i) {
		const statement_t *s = &source->records[i].statement;
		int entry = (s->label[0] && strcmp(s->opcode, "equ")) || source->bindings[i].internal;
		/* After a terminator, seed the next instruction or entry. An
		 * intervening comment or EQU cannot fall through to a jump target. */
		if (i && !entry && (!*s->opcode || !strcmp(s->opcode, "equ") ||
		    source->bindings[i].transparent)) continue;
		if (!i || (entry && (indirect || !in[i].incoming)) ||
		    (disconnected && !in[i].incoming)) merge(&in[i], 0);
		disconnected = graph.nodes[i].next < 0;
	}
	while (changed) {
		changed = 0;
		for (size_t i = 0; i < n; ++i) {
			const flow_node_t *node = &graph.nodes[i];
			const statement_t *s = &source->records[i].statement;
			unsigned out;
			if (!in[i].reached) continue;
			out = step(s, in[i].bits);
			if (node->kind == flow_call) {
				if (node->target >= 0) changed |= merge(&in[node->target], 0);
				out = !node->conditional && source->bindings[i].address == 5 &&
				    far_result(functions[i]) ? hl : 0;
			} else if (node->kind == flow_branch && node->target >= 0)
				changed |= merge(&in[node->target], out);
			if (node->next >= 0) changed |= merge(&in[node->next], out);
			/* Padding can be empty in the emitted layout. A reachable
			 * fallthrough must then participate even at a branch target. */
			else if (i + 1 < n && (!strcmp(s->opcode, "align") || !strcmp(s->opcode, "ds")))
				changed |= merge(&in[i+1], 0);
		}
	}
	for (size_t i = 0; i < n; ++i) {
		const statement_t *s = &source->records[i].statement;
		unsigned base = !strcmp(s->opcode, "ldax") ? pair(s->first) : hl;
		(*reads)[i] = (in[i].bits & base) != 0;
	}
	free(in);
	flow_destroy(&graph);
	return 1;
}
