/* Must analysis for indirect reads of an OS result in ES:HL. The low
 * byte tracks the two register banks and IX/IY. Each higher bit describes
 * one saved stack word. Truncation loses facts, never creates them. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "flow.h"

typedef unsigned long long mask_t;
enum { bc = 1, de = 2, hl = 4, pairs = 7, alternate = pairs << 3,
	ix = 64, iy = 128, registers = 255, top = 256 };

typedef struct facts {
	mask_t bits;
	int reached, incoming;
} facts_t;

static int
merge(facts_t *to, mask_t bits)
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

static mask_t
step(const statement_t *s, mask_t bits)
{
	const char *op = s->opcode;
	mask_t dest = pair(s->first);
	mask_t index = s->index_reg == 'X' ? ix : iy;
	/* AF occupies a stack slot but carries no pointer fact. */
	if (!strcmp(op, "ixpush") || !strcmp(op, "ixpop") || !strcmp(op, "ixex"))
		dest = index;
	if (!strcmp(op, "push") || !strcmp(op, "ixpush") || !strcmp(op, "pushaf"))
		return (bits & registers) | ((bits & ~registers) << 1) | ((bits & dest) ? top : 0);
	if (!strcmp(op, "pop") || !strcmp(op, "ixpop") || !strcmp(op, "popaf"))
		return (bits & registers & ~dest) | ((bits & top) ? dest : 0) | ((bits >> 1) & ~registers);
	if (!strcmp(op, "ixex") || !strcmp(op, "xthl")) {
		if (!strcmp(op, "xthl")) dest = hl;
		return (bits & ~(dest | top)) | ((bits & top) ? dest : 0) | ((bits & dest) ? top : 0);
	}
	if (s->zsize) {
		if (!strcmp(op, "rdpair"))
			return !strcmp(s->second, "sp") ? bits & registers : bits & ~(mask_t)pair(s->second);
		if (!strcmp(op, "wrpair") || !strcmp(op, "rld") || !strcmp(op, "rrd"))
			return bits & registers;
		if (!strcmp(op, "inreg")) return bits & ~dest;
		if (!strcmp(op, "exx"))
			return (bits & ~(pairs | alternate)) | ((bits & pairs) << 3) | ((bits & alternate) >> 3);
		if (!strcmp(op, "ixload") || !strcmp(op, "ixread") || !strcmp(op, "ixadd"))
			return bits & ~index;
		if (!strcmp(op, "ixsp") || !strcmp(op, "ixwrite") ||
		    !strcmp(op, "ixstore") || !strcmp(op, "iximm")) return bits & registers;
		if (!strcmp(op, "djnz")) return bits & ~bc;
		if (!strcmp(op, "adc16") || !strcmp(op, "sbc16")) return bits & ~hl;
		if (!strcmp(op, "ixget")) return bits & ~dest;
		if (!strcmp(op, "block")) {
			/* HL advances through the same segment on reads. Input
			 * writes through DS, and either kind of store may alias SS. */
			switch (*s->first) {
			case 'l': return bits & registers & ~(bc | de);
			case 'i': return bits & registers & ~(bc | hl);
			default: return bits & ~bc;
			}
		}
		if (!strcmp(op, "setbit") || !strcmp(op, "res") ||
		    !strcmp(op, "rlc") || !strcmp(op, "rrc") || !strcmp(op, "rl") ||
		    !strcmp(op, "rr") || !strcmp(op, "sla") || !strcmp(op, "sra") || !strcmp(op, "srl")) {
			const char *dst = !strcmp(op, "setbit") || !strcmp(op, "res") ? s->second : s->first;
			return s->index_reg || !strcmp(dst, "m") ? bits & registers : bits & ~(mask_t)pair(dst);
		}
		/* The remaining extensions leave BC, DE, HL and SP unchanged.
		 * Indexed INC/DEC still write memory. */
		if (!strcmp(op, "inr") || !strcmp(op, "dcr")) return bits & registers;
		return bits;
	}
	if (!strcmp(op, "xchg"))
		return (bits & ~(de | hl)) | ((bits & de) << 1) | ((bits & hl) >> 1);
	if (!strcmp(op, "dad") || !strcmp(op, "lhld")) return bits & ~hl;
	if (!strcmp(op, "sphl") || ((!strcmp(op, "lxi") || !strcmp(op, "inx") ||
	    !strcmp(op, "dcx")) && !dest)) return bits & registers;
	if (!strcmp(op, "sta") || !strcmp(op, "shld") || !strcmp(op, "stax"))
		return bits & registers; /* Unproven stores may alias saved words. */
	if (!strcmp(op, "lxi") || !strcmp(op, "mov") || !strcmp(op, "mvi") ||
	    !strcmp(op, "inr") || !strcmp(op, "dcr")) {
		if (tolower((unsigned char)s->first[0]) == 'm') return bits & registers;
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
			mask_t out;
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
		if (s->index_reg) base = s->index_reg == 'X' ? ix : iy;
		(*reads)[i] = (in[i].bits & base) != 0;
	}
	free(in);
	flow_destroy(&graph);
	return 1;
}
