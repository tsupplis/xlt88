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

/* Model source operands, including address reads. Reading both sides of
 * XCHG conservatively avoids needing a permutation in call summaries. */
static effects_t
effects(const statement_t *stmt)
{
	const char *op = stmt->opcode, *arg = stmt->first;
	unsigned use = 0, kill = 0;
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
} call_summary_t;

/* Prove a call's return stack untouched. Memory writes might alias the saved
 * return address. Exclude even balanced PUSH/POP. A nested CALL is handled
 * separately only when it returns with its own stack frame intact. */
static int
stack_neutral(const statement_t *stmt)
{
	const char *op = stmt->opcode;
	if (!strcmp(op, "push") || !strcmp(op, "pop") || !strcmp(op, "xthl") ||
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
    call_summary_t *summary, const effects_t *steps)
{
	/* Saturate recursive call chains instead of assuming they return. */
	enum { max_depth = 8 };
	int changed;
	for (size_t i = 0; i < source->count; ++i)
		summary[i] = (call_summary_t){1, live_all, live_all, 0};
	do {
		changed = 0;
		for (size_t i = source->count; i-- > 0;) {
			const flow_node_t *node = &graph->nodes[i];
			const statement_t *stmt = &source->records[i].statement;
			const char *op = stmt->opcode;
			call_summary_t value = {0};
			unsigned use = steps[i].use, kill = steps[i].kill;
			if (node->kind == flow_return) value = (call_summary_t){1, 0, live_all, 0};
			else if (node->kind == flow_branch && node->target >= 0) value = summary[node->target];
			else if (node->kind == flow_next && stack_neutral(stmt) && node->next >= 0) value = summary[node->next];
			else if (node->kind == flow_call && node->target >= 0 && node->next >= 0) {
				call_summary_t callee = summary[node->target];
				value = summary[node->next];
				value.known &= callee.known && callee.depth < max_depth;
				if (value.depth <= callee.depth) value.depth = callee.depth + 1;
				value.read = callee.read | (callee.pass & value.read);
				value.pass &= callee.pass;
			}
			if ((node->kind == flow_return || node->kind == flow_branch || node->kind == flow_call) && node->conditional) {
				call_summary_t skipped = node->next >= 0 ? summary[node->next] : (call_summary_t){0};
				value.known &= skipped.known;
				if (value.depth < skipped.depth) value.depth = skipped.depth;
				value.read |= skipped.read;
				value.pass |= skipped.pass;
				use = tested_flag(op);
			}
			value.read = use | (value.read & ~kill);
			value.pass &= ~kill;
			if (!value.known) value = (call_summary_t){0, live_all, live_all, max_depth};
			if (value.known != summary[i].known || value.depth != summary[i].depth ||
			    value.read != summary[i].read || value.pass != summary[i].pass) {
				summary[i] = value;
				changed = 1;
			}
		}
	} while (changed);
}

int
live_plan(const source_program_t *source, unsigned short **after)
{
	size_t count = source->count;
	unsigned short *before = calloc(count ? count : 1, sizeof(*before));
	unsigned short *result = calloc(count ? count : 1, sizeof(*result));
	effects_t *steps = calloc(count ? count : 1, sizeof(*steps));
	call_summary_t *summary = calloc(count ? count : 1, sizeof(*summary));
	flow_graph_t graph = {0};
	int changed;

	*after = NULL;
	if (!steps || !before || !result || !summary || !flow_build(source, &graph)) {
		free(steps);
		free(before);
		free(result);
		free(summary);
		flow_destroy(&graph);
		return 0;
	}
	for (size_t i = 0; i < count; ++i) {
		before[i] = live_all;
		if (graph.nodes[i].kind == flow_next)
			steps[i] = effects(&source->records[i].statement);
	}
	call_summaries(source, &graph, summary, steps);
	/* Start conservatively live. A value becomes dead only once every
	 * successor proves it overwritten before observation; loops converge. */
	do {
		changed = 0;
		for (size_t i = count; i-- > 0;) {
			const source_record_t *record = &source->records[i];
			const statement_t *stmt = &record->statement;
			const char *op = stmt->opcode;
			const flow_node_t *node = &graph.nodes[i];
			unsigned short live = node->next >= 0 ? before[node->next] : live_all;
			int is_branch = node->kind == flow_branch;
			if (is_branch) {
				unsigned short taken = node->target >= 0 ? before[node->target] : live_all;
				live = !strcmp(op, "jmp") ? taken : live | taken;
			}
			result[i] = live;
			if (record->problem || node->kind == flow_barrier) live = live_all;
			else if (node->kind == flow_call) {
				/* A proved call uses this continuation. Otherwise retain
				 * the shared-entry plan, whose RET keeps every value live.
				 * Conditional calls also account for their skipped path. */
				unsigned short entry = node->target >= 0 ? before[node->target] : live_all;
				if (node->target >= 0 && summary[node->target].known)
					entry = summary[node->target].read | (live & summary[node->target].pass);
				live = !strcmp(op, "call") ? entry : live | entry;
			}
			else if (node->kind == flow_next)
				live = steps[i].use | (live & ~steps[i].kill);
			else if (!is_branch) live = live_all;
			if ((is_branch || node->kind == flow_call) && node->conditional)
				live |= tested_flag(op);
			if (before[i] != live) { before[i] = live; changed = 1; }
		}
	} while (changed);
	free(steps);
	free(before);
	free(summary);
	flow_destroy(&graph);
	*after = result;
	return 1;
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
