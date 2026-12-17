#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include "flags.h"
#include "flow.h"

static int
listed(const char *op, const char *const *names, size_t count)
{
	for (size_t i = 0; i < count; ++i)
		if (!strcmp(op, names[i])) return 1;
	return 0;
}

static int
same_name(const char *a, const char *b)
{
	while (*a && *b) {
		if (tolower((unsigned char)*a++) != tolower((unsigned char)*b++)) return 0;
	}
	return *a == *b;
}

static const char *const write[] = {
	"add", "adi", "adc", "aci", "sub", "sui", "sbb", "sbi",
	"cmp", "cpi", "ana", "ani", "xra", "xri", "ora", "ori", "inr", "dcr"
};
typedef struct effects {
	unsigned short use, kill;
} effects_t;

static unsigned
byte_mask(const char *name)
{
	static const char *const names[] = {"a", "b", "c", "d", "e", "h", "l"};
	for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
		if (same_name(name, names[i])) return reg_a << i;
	return 0;
}

static unsigned
pair_mask(const char *name)
{
	if (same_name(name, "b")) return reg_bc;
	if (same_name(name, "d")) return reg_de;
	if (same_name(name, "h")) return reg_hl;
	if (same_name(name, "psw")) return reg_a | flag_all;
	return 0;
}

int
unused_copy(const statement_t *stmt, unsigned live)
{
	if (strcmp(stmt->opcode, "mov")) return 0;
	unsigned dst = byte_mask(stmt->first), src = byte_mask(stmt->second);
	return dst && src && (dst == src || !(live & dst));
}

/* Model source operands, including address reads. Reading both sides of
 * XCHG conservatively avoids needing a permutation in call summaries. */
static effects_t
effects(const statement_t *stmt)
{
	const char *op = stmt->opcode, *arg = stmt->first;
	unsigned use = 0, kill = 0;
	/* Alternate banks and indexed memory have no 8080 alias model. */
	if (stmt->zsize) return (effects_t){live_all, 0};
	if (!strcmp(op, "mov") || !strcmp(op, "mvi")) {
		kill = byte_mask(arg);
		if (same_name(arg, "m")) use = reg_hl;
		if (!strcmp(op, "mov"))
			use |= same_name(stmt->second, "m") ? reg_hl : byte_mask(stmt->second);
	} else if (!strcmp(op, "lxi") || !strcmp(op, "pop")) kill = pair_mask(arg);
	else if (!strcmp(op, "push") || !strcmp(op, "inx") || !strcmp(op, "dcx")) use = pair_mask(arg);
	else if (!strcmp(op, "lhld")) kill = reg_hl;
	else if (!strcmp(op, "shld") || !strcmp(op, "sphl") || !strcmp(op, "xthl")) use = reg_hl;
	else if (!strcmp(op, "xchg")) use = reg_hl | reg_de;
	else if (!strcmp(op, "lda") || !strcmp(op, "in")) kill = reg_a;
	else if (!strcmp(op, "sta") || !strcmp(op, "out") || !strcmp(op, "cma")) use = reg_a;
	else if (!strcmp(op, "ldax")) { use = pair_mask(arg); kill = reg_a; }
	else if (!strcmp(op, "stax")) use = pair_mask(arg) | reg_a;
	else if (!strcmp(op, "dad")) { use = pair_mask(arg) | reg_hl; kill = flag_carry; }
	else if (!strcmp(op, "stc")) kill = flag_carry;
	else if (!strcmp(op, "cmc")) use = flag_carry;
	else if (!strcmp(op, "daa")) { use = reg_a | flag_auxiliary | flag_carry; kill = flag_all; }
	else if (!strcmp(op, "ral") || !strcmp(op, "rar")) use = reg_a | flag_carry;
	else if (!strcmp(op, "rlc") || !strcmp(op, "rrc")) { use = reg_a; kill = flag_carry; }
	else if (!strcmp(op, "inr") || !strcmp(op, "dcr")) {
		use = same_name(arg, "m") ? reg_hl : byte_mask(arg);
		kill = flag_all & ~flag_carry;
	} else if (listed(op, write, sizeof(write) / sizeof(*write))) {
		use = reg_a | (same_name(arg, "m") ? reg_hl : byte_mask(arg));
		kill = flag_all;
		if (!strcmp(op, "adc") || !strcmp(op, "aci") || !strcmp(op, "sbb") || !strcmp(op, "sbi"))
			use |= flag_carry;
		if ((!strcmp(op, "xra") || !strcmp(op, "sub")) && same_name(arg, "a")) {
			use = 0;
			kill |= reg_a;
		}
	}
	return (effects_t){use, kill};
}

typedef struct call_summary {
	unsigned short known, read, pass, depth;
	int words; /* Words above the saved return address, -1 until a RET is reached. */
} call_summary_t;

static int
balanced(call_summary_t summary)
{
	return summary.known && summary.words == 0;
}

/* Memory writes might alias the saved return address. PUSH and POP are
 * handled separately by tracking the stack depth required at each join. */
static int
stack_neutral(const statement_t *stmt)
{
	const char *op = stmt->opcode;
	if (stmt->zsize || !strcmp(op, "push") || !strcmp(op, "pop") || !strcmp(op, "xthl") ||
	    !strcmp(op, "sphl") || !strcmp(op, "sta") || !strcmp(op, "shld") ||
	    !strcmp(op, "stax")) return 0;
	if ((!strcmp(op, "mov") || !strcmp(op, "mvi") || !strcmp(op, "inr") ||
	     !strcmp(op, "dcr")) && same_name(stmt->first, "m")) return 0;
	if ((!strcmp(op, "lxi") || !strcmp(op, "inx") || !strcmp(op, "dcx")) &&
	    same_name(stmt->first, "sp")) return 0;
	return 1;
}

static unsigned char
tested_flag(const char *op)
{
	if (!strcmp(op, "djnz")) return reg_b;
	const char *condition = op + 1;
	if (!strcmp(condition, "z") || !strcmp(condition, "nz")) return flag_zero;
	if (!strcmp(condition, "c") || !strcmp(condition, "nc")) return flag_carry;
	if (!strcmp(condition, "m") || !strcmp(condition, "p")) return flag_sign;
	if (!strcmp(condition, "pe") || !strcmp(condition, "po")) return flag_parity;
	return 0;
}

/* Monotone summaries describe reads of incoming values and values passed back
 * unchanged. Start fully live; unresolved successors poison the proof. Loops
 * converge conservatively, without assuming they terminate. */
static void
call_summaries(const source_program_t *source, const flow_graph_t *graph,
    call_summary_t *summary, const effects_t *steps, const control_t *controls)
{
	/* Saturate recursive call chains instead of assuming they return. */
	enum { max_depth = 8, max_words = 32 };
	int changed;
	for (size_t i = 0; i < source->count; ++i)
		summary[i] = (call_summary_t){1, live_all, live_all, 0, -1};
	do {
		changed = 0;
		for (size_t i = source->count; i-- > 0;) {
			const flow_node_t *node = &graph->nodes[i];
			const statement_t *stmt = &source->records[i].statement;
			const char *op = stmt->opcode;
			call_summary_t value = {0};
			unsigned use = steps[i].use, kill = steps[i].kill;
			if (node->kind == flow_return) {
				enum return_flags policy = controls ? controls[i+1].returns : return_auto;
				/* The taken edge can consume incoming flags even if the
				 * caller would otherwise overwrite them immediately. */
				value = (call_summary_t){1, policy == return_all ? flag_all : 0,
				    policy == return_unused ? live_all & ~flag_all : live_all, 0, 0};
			}
			else if (node->kind == flow_branch && node->target >= 0) value = summary[node->target];
			else if (source->bindings && source->bindings[i].ignores_flags &&
			    source->bindings[i].address == 0)
				value = (call_summary_t){1, 0, 0, 0, 0};
			else if (node->kind == flow_call && node->next >= 0 &&
			    source->bindings && source->bindings[i].ignores_flags) {
				value = summary[node->next];
				value.read |= live_all & ~flag_all;
			}
			else if (node->kind == flow_next && node->next >= 0) {
				value = summary[node->next];
				/* Work backwards. A POP needs a saved word, and a PUSH
				 * must supply a word consumed before every return. */
				if (!strcmp(op, "pop")) {
					if (value.words >= 0 && ++value.words > max_words) value.known = 0;
				}
				else if (!strcmp(op, "push")) {
					if (!value.words) value.known = 0;
					else if (value.words > 0) --value.words;
				}
				else if (!stack_neutral(stmt)) value.known = 0;
			}
			else if (node->kind == flow_call && node->target >= 0 && node->next >= 0) {
				call_summary_t callee = summary[node->target];
				value = summary[node->next];
				value.known &= callee.known && callee.words <= 0 && callee.depth < max_depth;
				if (value.depth <= callee.depth) value.depth = callee.depth + 1;
				value.read = callee.read | (callee.pass & value.read);
				value.pass &= callee.pass;
			}
			if ((node->kind == flow_return || node->kind == flow_branch || node->kind == flow_call) && node->conditional) {
				call_summary_t skipped = node->next >= 0 ? summary[node->next] : (call_summary_t){0};
				value.known &= skipped.known;
				if (value.words < 0) value.words = skipped.words;
				else if (skipped.words >= 0 && skipped.words != value.words) value.known = 0;
				if (value.depth < skipped.depth) value.depth = skipped.depth;
				value.read |= skipped.read;
				value.pass |= skipped.pass;
				use = tested_flag(op);
			}
			value.read = use | (value.read & ~kill);
			value.pass &= ~kill;
			if (!value.known) value = (call_summary_t){0, live_all, live_all, max_depth, -1};
			if (value.known != summary[i].known || value.depth != summary[i].depth ||
			    value.words != summary[i].words ||
			    value.read != summary[i].read || value.pass != summary[i].pass) {
				summary[i] = value;
				changed = 1;
			}
		}
	} while (changed);
}

typedef struct return_path {
	unsigned short need, incoming;
} return_path_t;

/* Unbounded entries invalidate the caller set. Exact vectors contribute
 * all registers and flags at their destinations in return_masks instead. */
static int
bounded_entries(const source_program_t *source, const flow_graph_t *graph)
{
	if (!source->bindings) return 0;
	for (size_t i = 0; i < source->count; ++i) {
		const flow_node_t *node = &graph->nodes[i];
		const source_binding_t *b = &source->bindings[i];
		if (b->opaque_entry || b->problem || node->kind == flow_indirect) return 0;
	}
	return 1;
}

/* Carry the caller's register and flag requirements forward to each possible RET.
 * The marker distinguishes a proven empty mask from a disconnected entry.
 * Start each loop with actual caller requirements. Propagate them to a
 * fixed point before letting backward liveness rely on a missing bit. */
static int
return_masks(const source_program_t *source, const flow_graph_t *graph,
    const call_summary_t *summary, const unsigned short *before, return_path_t *paths)
{
	enum { reached = live_all + 1, targeted = reached << 1 };
	int changed = 0, revisit;
	for (size_t i = 0; i < source->count; ++i) {
		const flow_node_t *node = &graph->nodes[i];
		if (node->target < 0) continue;
		if (node->kind == flow_call) {
			unsigned need = node->next >= 0 && balanced(summary[node->target]) ?
			    before[node->next] : live_all;
			paths[node->target].incoming |= reached | need;
		}
		else paths[node->target].incoming |= targeted;
	}
	do {
		unsigned fall = reached | live_all;
		revisit = 0;
		for (size_t i = 0; i < source->count; ++i) {
			const flow_node_t *node = &graph->nodes[i];
			const statement_t *stmt = &source->records[i].statement;
			unsigned entry = fall | paths[i].incoming;
			if (source->bindings[i].indirect_entry) entry |= reached | live_all;
			/* A branch target can still be waiting for a backward edge.
			 * A disconnected instruction has unknown entry conditions. */
			if (!entry && *stmt->opcode && strcmp(stmt->opcode, "equ"))
				entry = reached | live_all;
			paths[i].incoming = entry;
			if (node->kind == flow_branch && node->target >= 0 && (entry & reached)) {
				return_path_t *dest = &paths[node->target];
				if ((entry & ~dest->incoming) && (size_t)node->target < i) revisit = 1;
				dest->incoming |= entry;
			}
			/* A region can start at startup or after inline data. */
			if (node->kind == flow_barrier) fall = reached | live_all;
			else if (node->next < 0) fall = 0;
			else if ((node->kind == flow_next && !stack_neutral(stmt) &&
			    (!summary[i].known || summary[i].words < 0)) ||
			    (node->kind == flow_call && (node->target < 0 || !balanced(summary[node->target]))))
				fall = reached | live_all;
			else fall = entry;
		}
	} while (revisit);
	for (size_t i = 0; i < source->count; ++i) {
		unsigned entry = paths[i].incoming;
		paths[i].incoming = 0;
		unsigned need = (entry & reached) ? entry & live_all : live_all;
		if (need != paths[i].need) {
			paths[i].need = need;
			changed = 1;
		}
	}
	return changed;
}

/* Each row lists byte registers known to equal that register. Joins
 * intersect the incoming proofs. Missing predecessors are not evidence. */
typedef struct copies {
	unsigned char row[7], reached;
} copies_t;

static int
merge_copies(copies_t *to, copies_t from)
{
	if (!to->reached) {
		*to = from;
		return 1;
	}
	int changed = 0;
	for (int i = 0; i < 7; ++i) {
		if (to->row[i] & ~from.row[i]) changed = 1;
		to->row[i] &= from.row[i];
	}
	return changed;
}

static void
forget(copies_t *state, unsigned mask)
{
	unsigned bytes = mask / reg_a;
	for (int i = 0; i < 7; ++i) {
		if (bytes & (1u << i)) state->row[i] = 0;
		else state->row[i] &= ~bytes;
	}
}

/* Preserve only untouched registers across a proved call. A read may
 * also be a read/modify/write, so pass alone cannot establish identity.
 * Callee entries start empty even for a single known caller. */
static int
copy_plan(const source_program_t *source, const flow_graph_t *graph, effects_t *steps,
    const call_summary_t *summary, unsigned char *redundant)
{
	const copies_t empty = { .reached = 1 };
	copies_t *in = calloc(source->count ? source->count : 1, sizeof(*in));
	if (!in) return -1;
	int changed, removed = 0;
	for (size_t i = 0; i < source->count; ++i) {
		const flow_node_t *node = &graph->nodes[i];
		if (node->kind == flow_call && node->target >= 0) in[node->target] = empty;
		if (source->bindings[i].indirect_entry) in[i] = empty;
		/* A layout barrier can emit no bytes (DS 0). A direct edge to
		 * the next record cannot prove equality on that fall-through. */
		if (node->kind == flow_barrier && i + 1 < source->count) in[i+1] = empty;
	}
	do {
		changed = 0;
		for (size_t i = 0; i < source->count; ++i) {
			const flow_node_t *node = &graph->nodes[i];
			const statement_t *s = &source->records[i].statement;
			if (!in[i].reached) in[i] = empty;
			copies_t out = in[i];
			if (!strcmp(s->opcode, "djnz")) forget(&out, reg_b);
			if (node->kind == flow_branch && node->target >= 0)
				changed |= merge_copies(&in[node->target], out);
			else if (node->kind == flow_call) {
				if (node->target < 0 || !balanced(summary[node->target])) out = empty;
				else {
					call_summary_t callee = summary[node->target];
					forget(&out, callee.read | (live_all & ~callee.pass));
				}
			} else if (node->kind == flow_next) {
				if (!strcmp(s->opcode, "mov")) {
					unsigned dst = byte_mask(s->first), src = byte_mask(s->second);
					if (dst && dst != src) {
						forget(&out, dst);
						/* Join the entire equality class of the copied
						 * byte. A memory source carries no equality. */
						unsigned peers = src / reg_a;
						for (int j = 0; j < 7; ++j)
							if (src == ((unsigned)reg_a << j)) peers |= out.row[j];
						for (int j = 0; j < 7; ++j) {
							if (dst == ((unsigned)reg_a << j)) out.row[j] = peers;
							if (peers & (1u << j)) out.row[j] |= dst / reg_a;
						}
					}
				} else forget(&out, steps[i].use | steps[i].kill);
			}
			if (node->next >= 0) changed |= merge_copies(&in[node->next], out);
		}
	} while (changed);
	for (size_t i = 0; i < source->count; ++i) {
		const statement_t *s = &source->records[i].statement;
		if (strcmp(s->opcode, "mov")) continue;
		unsigned dst = byte_mask(s->first), src = byte_mask(s->second);
		for (int j = 0; j < 7; ++j) {
			if (dst != ((unsigned)reg_a << j) || !(in[i].row[j] & (src / reg_a))) continue;
			redundant[i] = 1;
			steps[i] = (effects_t){0};
			removed = 1;
		}
	}
	free(in);
	return removed;
}

int
register_plan(const source_program_t *source, unsigned short **after,
    unsigned short **entry, unsigned char *redundant)
{
	return register_analysis(source, after, entry, redundant, NULL, NULL);
}

int
register_analysis(const source_program_t *source, unsigned short **after,
    unsigned short **entry, unsigned char *redundant, const control_t *controls, live_record_t *trace)
{
	size_t count = source->count;
	unsigned short *before = calloc(count ? count : 1, sizeof(*before));
	unsigned short *result = calloc(count ? count : 1, sizeof(*result));
	effects_t *steps = calloc(count ? count : 1, sizeof(*steps));
	call_summary_t *summary = calloc(count ? count : 1, sizeof(*summary));
	return_path_t *paths = NULL;
	flow_graph_t graph = {0};
	int changed;

	*after = NULL;
	if (entry) *entry = NULL;
	if (!steps || !before || !result || !summary || !flow_build(source, &graph) ||
	    (bounded_entries(source, &graph) && !(paths = calloc(count ? count : 1, sizeof(*paths))))) {
		free(steps);
		free(before);
		free(result);
		free(summary);
		flow_destroy(&graph);
		return 0;
	}
	for (size_t i = 0; i < count; ++i) {
		before[i] = live_all;
		if (paths) paths[i].need = live_all;
		if (graph.nodes[i].kind == flow_next)
			steps[i] = effects(&source->records[i].statement);
	}
	call_summaries(source, &graph, summary, steps, controls);
	if (redundant) {
		memset(redundant, 0, count);
		int copies = paths ? copy_plan(source, &graph, steps, summary, redundant) : 0;
		if (copies < 0) {
			free(paths);
			free(steps);
			free(before);
			free(result);
			free(summary);
			flow_destroy(&graph);
			return 0;
		}
		/* Removing a write can make the old destination live, including
		 * across calls. Recompute the summaries before removing dead copies. */
		if (copies) call_summaries(source, &graph, summary, steps, controls);
	}
	/* Start conservatively live. A value becomes dead only once every
	 * successor proves it overwritten before observation; loops converge. */
	do {
		changed = paths && return_masks(source, &graph, summary, before, paths);
		for (size_t i = count; i-- > 0;) {
			const source_record_t *record = &source->records[i];
			const statement_t *stmt = &record->statement;
			const char *op = stmt->opcode;
			const flow_node_t *node = &graph.nodes[i];
			unsigned short live = node->next >= 0 ? before[node->next] : live_all;
			int is_branch = node->kind == flow_branch;
			const source_binding_t *b = source->bindings ? &source->bindings[i] : NULL;
			if (is_branch) {
				unsigned short taken = node->target >= 0 ? before[node->target] : live_all;
				if (b && b->ignores_flags && !b->address) taken = 0;
				live = !strcmp(op, "jmp") ? taken : live | taken;
			}
			if (node->kind == flow_return) {
				unsigned returned = paths ? paths[i].need : live_all;
				/* An override applies only to the taken edge. */
				if (controls && controls[i+1].returns == return_all) returned |= flag_all;
				if (controls && controls[i+1].returns == return_unused) returned &= ~flag_all;
				live = node->conditional ? live | returned : returned;
			}
			result[i] = live;
			if (record->problem || node->kind == flow_barrier) live = live_all;
			else if (node->kind == flow_call) {
				/* A proved call uses this continuation. Otherwise retain
				 * the shared-entry plan with conservative return requirements.
				 * Conditional calls also account for their skipped path. */
				unsigned short entry = node->target >= 0 ? before[node->target] : live_all;
				/* Ordinary services can pass flags on to the caller. */
				if (b && b->ignores_flags)
					entry = b->address ? (live_all & ~flag_all) | (live & flag_all) : 0;
				if (node->target >= 0 && balanced(summary[node->target]))
					entry = summary[node->target].read | (live & summary[node->target].pass);
				live = !strcmp(op, "call") ? entry : live | entry;
			}
			/* A removed copy no longer keeps its own input live. Iterate
			 * this proof across branch joins and caller continuations. */
			else if (node->kind == flow_next) {
				if (!unused_copy(stmt, live))
					live = steps[i].use | (live & ~steps[i].kill);
			}
			else if (!is_branch && node->kind != flow_return) live = live_all;
			if ((is_branch || node->kind == flow_call || node->kind == flow_return) && node->conditional)
				live |= tested_flag(op);
			if (before[i] != live) { before[i] = live; changed = 1; }
		}
	} while (changed);
	if (trace) for (size_t i = 0; i < count; ++i) {
		flow_node_t node = graph.nodes[i];
		const statement_t *stmt = &source->records[i].statement;
		effects_t e = node.kind == flow_next ? effects(stmt) : (effects_t){0};
		if ((node.kind == flow_return || node.kind == flow_branch || node.kind == flow_call) &&
		    node.conditional) e.use |= tested_flag(stmt->opcode);
		if (!strcmp(stmt->opcode, "pchl") && !stmt->index_reg) e.use |= reg_hl;
		trace[i] = (live_record_t){node, e.use, e.kill, before[i], result[i]};
	}
	free(paths);
	free(steps);
	if (entry) *entry = before;
	else free(before);
	free(summary);
	flow_destroy(&graph);
	*after = result;
	return 1;
}

int
live_plan(const source_program_t *source, unsigned short **after)
{
	return register_plan(source, after, NULL, NULL);
}

int
flags_live_plan(const source_program_t *source, unsigned char **after)
{
	unsigned short *plan;
	*after = NULL;
	if (!live_plan(source, &plan)) return 0;
	*after = malloc(source->count ? source->count : 1);
	if (*after)
		for (size_t i = 0; i < source->count; ++i) (*after)[i] = plan[i] & flag_all;
	free(plan);
	return *after != NULL;
}
