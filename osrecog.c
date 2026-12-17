#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "osrecog.h"
#include "symbols.h"

static int
one_of(const char *list, const char *op)
{
	size_t n = strlen(op);
	while (*list) {
		size_t length = strcspn(list, " ");
		if (n == length && !memcmp(list, op, n)) return 1;
		list += length; if (*list) ++list;
	}
	return 0;
}

int
recognize_os_calls(const source_program_t *program, resolve_value_t resolve,
    void *symbols, long **functions)
{
	os_values_t *sets = NULL;
	long *values = malloc((program->count ? program->count : 1) * sizeof(*values));
	*functions = NULL;
	if (!values || !recognize_os_sets(program, resolve, symbols, &sets)) {
		free(values);
		return 0;
	}
	for (size_t i = 0; i < program->count; ++i)
		values[i] = sets[i].count == 1 && !sets[i].guarded ? sets[i].values[0] : -1;
	free(sets);
	*functions = values;
	return 1;
}

/* Bounded byte-value dataflow. Unknown is absorbing at joins. Calls have
 * unknown return registers; indirect control flow invalidates label inputs. */
typedef struct os_state {
	os_values_t reg[7]; /* a,b,c,d,e,h,l */
	int reached;
} os_state_t;

static int
reg_index(const char *name)
{
	const char *p;
	if (strlen(name) != 1) return -1;
	p = strchr("abcdehl", tolower((unsigned char)*name));
	return p ? (int)(p - "abcdehl") : -1;
}

static os_values_t
constant(long value)
{
	os_values_t result = {0};
	if (value >= 0 && value <= 255) { result.count = 1; result.values[0] = (unsigned char)value; }
	return result;
}

/* Union only adds possibilities, ending at unknown when the bound is crossed.
 * Reached distinguishes absent predecessors from genuinely unknown inputs. */
static int
merge_state(os_state_t *to, const os_state_t *from)
{
	int changed = 0;
	if (!from->reached) return 0;
	if (!to->reached) { *to = *from; return 1; }
	for (int r = 0; r < 7; ++r) {
		os_values_t *a = &to->reg[r];
		const os_values_t *b = &from->reg[r];
		if (!a->count) continue;
		if (b->guarded && !a->guarded) { a->guarded = 1; changed = 1; }
		if (!b->count) { a->count = 0; changed = 1; continue; }
		for (int j = 0; j < b->count; ++j) {
			int k;
			for (k = 0; k < a->count && a->values[k] != b->values[j]; ++k) {}
			if (k < a->count) continue;
			changed = 1;
			if (a->count == os_value_limit) { a->count = 0; break; }
			a->values[a->count++] = b->values[j];
		}
	}
	return changed;
}

static long
branch_record(const source_program_t *program, const char *name,
    resolve_value_t resolve, void *symbols)
{
	long found = -1, address = resolve(symbols, name);
	for (size_t i = 0; i < program->count; ++i) {
		const statement_t *s = &program->records[i].statement;
		if (!s->label[0] || !strcmp(s->opcode, "equ") || !strcmp(s->opcode, "set")) continue;
		if (symbol_equal(name, s->label)) return (long)i;
		if (address >= 0 && resolve(symbols, s->label) == address) {
			if (found >= 0) return -1;
			found = (long)i;
		}
	}
	return found;
}

/* Transfer one instruction without inspecting target OS contracts. A load
 * annotation supplies guarded candidates; stack contents remain unknown. */
static os_state_t
transfer_state(const source_record_t *record, os_state_t out,
    resolve_value_t resolve, void *symbols, os_values_t load)
{
	const statement_t *s = &record->statement;
	const char *op = s->opcode;
	os_state_t unknown = { .reached = 1 };
	int r = reg_index(s->first), q = reg_index(s->second);
	if (record->problem) out = unknown;
	else if (!strcmp(op, "djnz")) out.reg[1] = constant(-1);
	else if (one_of("ixget inreg", op) && r >= 0) out.reg[r] = constant(-1);
	else if (!strcmp(op, "rdpair")) {
		if (q == 1 || q == 3) out.reg[q] = out.reg[q+1] = constant(-1);
	}
	else if (one_of("setbit res rlc rrc rl rr sla sra srl", op) && s->zsize) {
		int dst = one_of("setbit res", op) ? q : r;
		if (dst >= 0) out.reg[dst] = constant(-1);
	} else if (!strcmp(op, "lda") && load.count) out.reg[0] = load;
	else if (!strcmp(op, "mvi") && r >= 0) out.reg[r] = constant(resolve(symbols, s->second));
	else if (!strcmp(op, "mov") && r >= 0) out.reg[r] = q >= 0 ? out.reg[q] : constant(-1);
	else if (!strcmp(op, "lxi") && (r == 1 || r == 3 || r == 5)) {
		long v = resolve(symbols, s->second);
		out.reg[r] = constant(v >= 0 && v <= 65535 ? v >> 8 : -1);
		out.reg[r + 1] = constant(v >= 0 && v <= 65535 ? v & 255 : -1);
	} else if (one_of("inr dcr", op) && r >= 0) {
		for (int k = 0; k < out.reg[r].count; ++k)
			out.reg[r].values[k] += !strcmp(op, "inr") ? 1 : -1;
	} else if (one_of("inx dcx pop", op)) {
		if (r == 1 || r == 3 || r == 5) out.reg[r] = out.reg[r + 1] = constant(-1);
		else if (!strcmp(op, "pop")) out.reg[0] = constant(-1);
	} else if (!strcmp(op, "xchg")) {
		os_values_t t = out.reg[3];
		out.reg[3] = out.reg[5];
		out.reg[5] = t;
		t = out.reg[4];
		out.reg[4] = out.reg[6];
		out.reg[6] = t;
	} else if (!strcmp(op, "block")) {
		out.reg[1] = out.reg[5] = out.reg[6] = constant(-1);
		if (s->first[0] == 'l' || s->first[0] == 'c') out.reg[2] = constant(-1);
		if (s->first[0] == 'l') out.reg[3] = out.reg[4] = constant(-1);
	} else if (one_of("lhld xthl dad adc16 sbc16", op)) out.reg[5] = out.reg[6] = constant(-1);
	else if (one_of("neg rld rrd exaf popaf lda ldax in add adc sub sbb ana xra ora adi aci sui sbi ani xri ori "
	    "rlc rrc ral rar daa cma", op)) {
		out.reg[0] = !strcmp(op, "xra") && r == 0 ? constant(0) : constant(-1);
	} else if (one_of("call cz cnz cc cnc cp cm cpe cpo rst", op)) out = unknown;
	else if (!one_of("nop wrpair outreg ixload ixread ixwrite ixstore iximm ixinc ixdec ixadd ixex ixpush ixpop ixsp "
	    "bit pushaf inr dcr mov mvi lxi stax sta shld push cmp cpi stc cmc out di ei "
	    "jmp jz jnz jc jnc jp jm jpe jpo ret rz rnz rc rnc rp rm rpe rpo "
	    "pchl sphl hlt equ set", op) && *op)
		out = unknown;
	return out;
}

/* Establish direct edges and conservative roots before fixed-point iteration.
 * Native entries 0/5 have no source successor. Unknown transfers may enter
 * any labelled block, so those blocks cannot inherit a guessed input value. */
static void
seed_states(const source_program_t *program, resolve_value_t resolve,
    void *symbols, os_state_t *states, long *edges, unsigned char *incoming)
{
	size_t n = program->count;
	os_state_t unknown = { .reached = 1 };
	int indirect = 0;
	for (size_t i = 0; i < n; ++i) {
		const statement_t *s = &program->records[i].statement;
		edges[i] = -1;
		if (one_of("djnz jmp jz jnz jc jnc jp jm jpe jpo call cz cnz cc cnc cp cm cpe cpo", s->opcode)) {
			long address = program->bindings ? program->bindings[i].address : resolve(symbols, s->first);
			edges[i] = program->bindings ? program->bindings[i].target :
			    branch_record(program, s->first, resolve, symbols);
			if (edges[i] >= 0) incoming[edges[i]] = 1;
			else if (address != 0 && address != 5) indirect = 1;
		}
		if (!strcmp(s->opcode, "pchl")) indirect = 1;
		/* Start disconnected blocks at the next instruction or entry.
		 * Comments and constant definitions cannot introduce a path. */
		if (one_of("jmp ret pchl hlt", s->opcode)) {
			for (size_t j = i + 1; j < n; ++j) {
				const statement_t *next = &program->records[j].statement;
				if (one_of("equ set", next->opcode) ||
				    (program->bindings && program->bindings[j].transparent)) continue;
				if (next->label[0] || (program->bindings && program->bindings[j].internal)) break;
				if (!next->opcode[0]) continue;
				states[j] = unknown;
				break;
			}
		}
	}
	if (n) states[0] = unknown;
	/* A vector can enter with any selector even when direct edges also
	 * reach its destination. Local assignments can prove a new value. */
	for (size_t i = 0; i < n; ++i) {
		const statement_t *s = &program->records[i].statement;
		if (program->bindings && program->bindings[i].indirect_entry) states[i] = unknown;
		if (((s->label[0] && !one_of("equ set", s->opcode)) ||
		    (program->bindings && program->bindings[i].internal)) &&
		    (indirect || !incoming[i])) states[i] = unknown;
	}
}

/* A byte cell's direct stores supply candidates, not an alias proof. Other
 * writes may reach native memory, so every consumer must check the selector
 * at runtime. Only dedicated DS 1 cells with known direct stores qualify. */
static int
memory_loads(const source_program_t *program, resolve_value_t resolve,
    void *symbols, const os_state_t *states, os_values_t *loads)
{
	int found = 0;
	for (size_t i = 0; i < program->count; ++i) {
		const statement_t *load = &program->records[i].statement;
		long address;
		int cell = 0, stores = 0, invalid = 0;
		os_state_t combined = {0};
		if (strcmp(load->opcode, "lda")) continue;
		address = resolve(symbols, load->first);
		if (address < 0) continue;
		for (size_t j = 0; j < program->count; ++j) {
			const statement_t *stmt = &program->records[j].statement;
			if (stmt->label[0] && resolve(symbols, stmt->label) == address) {
				size_t declaration = j;
				while (declaration < program->count &&
				    !program->records[declaration].statement.opcode[0]) ++declaration;
				if (declaration < program->count) {
					const statement_t *data = &program->records[declaration].statement;
					if (!strcmp(data->opcode, "ds") && resolve(symbols, data->first) == 1) cell = 1;
				}
			}
			if (strcmp(stmt->opcode, "sta") || resolve(symbols, stmt->first) != address) continue;
			++stores;
			if (!states[j].reached || !states[j].reg[0].count) { invalid = 1; break; }
			merge_state(&combined, &states[j]);
		}
		if (cell && stores && !invalid && combined.reg[0].count) {
			loads[i] = combined.reg[0];
			loads[i].guarded = 1;
			found = 1;
		}
	}
	return found;
}

/* A small straight-line leaf can update a counter without changing C.
 * Reject branches, stack operations and any unrecognized side effects. */
static int
counter_leaf(const source_program_t *p, long start)
{
	if (start < 0) return 0;
	for (size_t j = start; j < p->count && j-(size_t)start < 16; ++j) {
		const statement_t *s = &p->records[j].statement;
		if (p->records[j].problem) return 0;
		if (!strcmp(s->opcode, "ret")) return 1;
		if (*s->opcode && !one_of("lda sta adi sui ani ori xri cpi nop", s->opcode) &&
		    !(one_of("inr dcr", s->opcode) && reg_index(s->first) == 0)) return 0;
	}
	return 0;
}

/* The join at the loop header loses C after a POP. Recover only the
 * guarded preheader candidates for the enclosed CALL 5. Never export
 * these as register facts, even if the set has a single member. */
void
guard_saved_selectors(const source_program_t *p, os_values_t *sets)
{
	const source_binding_t *b = p->bindings;
	for (size_t end = 0; end < p->count; ++end) {
		long start = b[end].target;
		if (start <= 0 || (size_t)start >= end || end-start > 32 ||
		    !one_of("jz jnz jc jnc jp jm jpe jpo", p->records[end].statement.opcode)) continue;
		const statement_t *prev = &p->records[start-1].statement;
		os_values_t saved = sets[start-1];
		if (!saved.guarded || !saved.count ||
		    !(!*prev->opcode || one_of("nop cpi ani", prev->opcode) ||
		      (one_of("mov mvi", prev->opcode) && reg_index(prev->first) != 2))) continue;
		int stack[8], depth = 0;
		size_t call = 0, i;
		for (i = start; i < end; ++i) {
			const statement_t *s = &p->records[i].statement;
			if (p->records[i].problem || b[i].indirect_entry ||
			    (i != (size_t)start && (*s->label || b[i].internal))) break;
			if (!*s->opcode) continue;
			if (!call && !strcmp(s->opcode, "push") && depth < 8) {
				stack[depth++] = reg_index(s->first);
				if (stack[0] != 1) break;
			} else if (!call && depth && !strcmp(s->opcode, "call") &&
			    b[i].address == 5 && b[i].target < 0) call = i;
			else if (call && depth && !strcmp(s->opcode, "pop") &&
			    stack[depth-1] == reg_index(s->first)) --depth;
			else if (call && !depth && (one_of("ani cpi ora nop", s->opcode) ||
			    (!strcmp(s->opcode, "call") && counter_leaf(p, b[i].target)))) continue;
			else break;
		}
		if (i != end || depth || !call || sets[call].count) continue;
		for (i = 0; i < p->count; ++i)
			if (i != end && b[i].target >= start && b[i].target <= (long)end) break;
		if (i == p->count) sets[call] = saved;
	}
}

int
recognize_os_sets(const source_program_t *program, resolve_value_t resolve,
    void *symbols, os_values_t **functions)
{
	size_t n = program->count;
	os_state_t *states = calloc(n ? n : 1, sizeof(*states));
	os_values_t *result = calloc(n ? n : 1, sizeof(*result));
	os_values_t *loads = calloc(n ? n : 1, sizeof(*loads));
	long *edges = malloc((n ? n : 1) * sizeof(*edges));
	unsigned char *incoming = calloc(n ? n : 1, 1);
	int changed = 1;

	*functions = NULL;
	if (!states || !result || !loads || !edges || !incoming) {
		free(states);
		free(result);
		free(loads);
		free(edges);
		free(incoming);
		return 0;
	}
	for (int phase = 0; phase < 2; ++phase) {
		memset(states, 0, n * sizeof(*states));
		memset(incoming, 0, n);
		changed = 1;
		seed_states(program, resolve, symbols, states, edges, incoming);
		while (changed) {
			changed = 0;
			for (size_t i = 0; i < n; ++i) {
				const source_record_t *record = &program->records[i];
				const statement_t *s = &record->statement;
				const char *op = s->opcode;
				os_state_t out;
				if (!states[i].reached) continue;
				out = program->bindings && program->bindings[i].transparent ? states[i] :
				    transfer_state(record, states[i], resolve, symbols, loads[i]);
				if (edges[i] >= 0) changed |= merge_state(&states[edges[i]],
				    one_of("call cz cnz cc cnc cp cm cpe cpo", op) ? &states[i] : &out);
				if (!one_of("jmp ret pchl hlt end", op) && i + 1 < n)
					changed |= merge_state(&states[i + 1], &out);
			}
		}
		if (phase || !memory_loads(program, resolve, symbols, states, loads)) break;
	}
	for (size_t i = 0; i < n; ++i) result[i] = states[i].reg[2];
	free(states);
	free(loads);
	free(edges);
	free(incoming);
	*functions = result;
	return 1;
}
