/* CP/M-86 compact placement. Source offsets stay in the 8080 address
 * space for control-flow analysis. The target assembler resolves relocated
 * labels against independent CS and DS location counters. */
#include <stdlib.h>
#include <string.h>
#include "regions.h"
#include "flow.h"

static int
storage(const char *op)
{
	return !strcmp(op, "db") || !strcmp(op, "dw") || !strcmp(op, "ds");
}

static int check_accesses(const source_program_t *, const symbol_table_t *, const region_plan_t *, FILE *);

/* Verify the emitted instruction stream after shrinking. Input byte counts
 * alone miss native expansion. Round up at each alignment, independently
 * in each segment. DS can refer to an earlier data label or a location
 * EQU. Reuse the bound symbol expressions, with a private copy of their
 * offsets. CS offsets are upper bounds and cannot define reserve counts. */
int
compact_fits(const source_program_t *source, const symbol_table_t *symbols,
    const target_program_t *target, const region_plan_t *plan, long limit, FILE *diagnostics)
{
	long pc = 0;
	int data = 0;
	symbol_table_t placed = *symbols;
	placed.items = calloc(symbols->count ? symbols->count : 1, sizeof(*placed.items));
	placed.addresses = malloc((source->count ? source->count : 1) * sizeof(*placed.addresses));
	if (!placed.items || !placed.addresses) {
		fputs("xlt88: cannot allocate compact symbol offsets\n", diagnostics);
		goto failure;
	}
	for (size_t i = 0; i < source->count; ++i) placed.addresses[i] = -1;
	for (size_t i = 0; i < placed.count; ++i) {
		placed.items[i] = symbols->items[i];
		placed.items[i].source_address = placed.items[i].definition_address = -1;
	}
	for (size_t i = 0; i < target->count; ++i) {
		const output_t *event = &target->events[i];
		const source_record_t *record = event->source_line && event->source_line <= source->count ?
		    &source->records[event->source_line - 1] : NULL;
		long size;
		if (event->kind == output_header) continue;
		if (event->kind == output_data_segment) {
			data = 1;
			pc = 0x100;
			continue;
		}
		if (data && event->kind == output_label && record) {
			const symbol_t *item = symbol_find(&placed, record->statement.label);
			if (item) {
				symbol_t *label = &placed.items[item->id - 1];
				label->definition_address = pc;
				if (!item->is_equ) label->source_address = pc;
			}
		}
		int storage_event = event->kind == output_data_bytes || event->kind == output_data_words ||
		    event->kind == output_reserve_bytes;
		/* DB and DW lists expand to several events sharing one source
		 * record. Retain the first offset, including for unnamed entries. */
		if (data && storage_event && record && placed.addresses[event->source_line - 1] < 0)
			placed.addresses[event->source_line - 1] = pc;
		if (storage_event && data && !event->source_line) {
			/* The backend emits literal initializer lists and reserves
			 * without a source record. Count their bound expressions. */
			const expr_t *expr = event->operands[0].expression;
			if (event->kind == output_reserve_bytes) {
				if (!expr_eval(expr, NULL, NULL, pc, &size)) size = -1;
			} else size = initializer_size(expr, event->kind == output_data_words ? 2 : 1);
		} else if (storage_event && (!record || !storage(record->statement.opcode))) {
			if (record) source_report(diagnostics, record,
			    "compact layout: inline service storage requires the 8080 model");
			else fputs("xlt88: compact layout cannot place inline service storage\n", diagnostics);
			goto failure;
		} else if (event->kind == output_origin) {
			size = event->operands[0].value - pc;
			if (!data || size < 0) {
				source_report(diagnostics, record, "compact ORG overlaps placed data");
				goto failure;
			}
		} else if (event->kind == output_alignment) size = (-pc) & (event->operands[0].value - 1);
		else if (event->kind == output_reserve_bytes)
			size = source_size(&record->statement, &placed, data ? pc : -1);
		else size = target_byte_bound(event);
		/* GENCMD needs a final initialized byte for DSEG and for any
		 * trailing CSEG reservation. Leave space at those boundaries. */
		int anchor = data || event->kind == output_reserve_bytes || event->kind == output_alignment;
		if (size < 0 || size > limit - anchor - pc) {
			char problem[160];
			snprintf(problem, sizeof(problem), "compact %s segment size is unknown or exceeds the %ld-byte CMD limit",
			    data ? "data" : "code", limit);
			if (record) source_report(diagnostics, record, problem);
			else fprintf(diagnostics, "xlt88: %s\n", problem);
			goto failure;
		}
		pc += size;
	}
	if (!check_accesses(source, &placed, plan, diagnostics)) goto failure;
	free(placed.addresses);
	free(placed.items);
	return 1;
failure:
	free(placed.addresses);
	free(placed.items);
	return 0;
}

/* A label or ALIGN with no storage of its own belongs to the following
 * object. An EQU with $ instead observes the current location, including
 * the end of a preceding data run. Explicit RMAC declarations win. */
static void
classify(const source_program_t *source, size_t count, unsigned char *sections)
{
	int next = section_auto, current = section_code;
	for (size_t i = count; i-- > 0;) {
		const source_record_t *record = &source->records[i];
		const char *op = record->statement.opcode;
		if (record->section) next = record->section;
		else if (!strcmp(op, "equ")) continue;
		else if (*op && strcmp(op, "align") && strcmp(op, "org"))
			next = storage(op) ? section_data : section_code;
		sections[i] = next;
	}
	for (size_t i = 0; i < count; ++i) {
		if (!sections[i]) sections[i] = current;
		else current = sections[i];
	}
	/* A MAC label on a conditional directive may become an EQU $ at
	 * the boundary between data and the next instruction. */
	for (size_t i = 0; i < count; ++i) {
		const statement_t *s = &source->records[i].statement;
		long target = source->bindings[i].target;
		if (!flow_transfer(s) || target < 0 || (size_t)target >= count) continue;
		for (size_t j = target; j-- > 0;) {
			const statement_t *prior = &source->records[j].statement;
			if (!*prior->opcode) continue;
			if (strcmp(prior->opcode, "equ")) break;
			if (!source->records[j].section && symbol_equal(prior->label, s->first))
				sections[j] = section_code;
		}
	}
}

typedef struct pair_use {
	int memory, write_bytes;
	long offset;
} pair_use_t;

/* Follow the first access through a loaded register pair. Only address
 * adjustments and exchanges preserve a known offset across instructions. */
static pair_use_t
pair_use(const source_program_t *source, size_t i, const char *pair)
{
	pair_use_t use = { .memory = symbol_equal(pair, "sp") };
	for (++i; i < source->count; ++i) {
		const statement_t *s = &source->records[i].statement;
		const char *op = s->opcode;
		if (!*op || !strcmp(op, "nop") || !strcmp(op, "equ")) continue;
		if (!strcmp(op, "inx") || !strcmp(op, "dcx")) {
			if (symbol_equal(s->first, pair)) use.offset += !strcmp(op, "inx") ? 1 : -1;
			continue;
		}
		if (!strcmp(op, "xchg")) {
			if (symbol_equal(pair, "h")) pair = "d";
			else if (symbol_equal(pair, "d")) pair = "h";
			continue;
		}
		if (symbol_equal(pair, "sp")) {
			if (!strcmp(op, "push") || !strcmp(op, "call")) {
				use.offset -= 2;
				use.write_bytes = 2;
			}
		} else if (!strcmp(op, "block")) {
			use.memory = symbol_equal(pair, "h") ||
			    (s->first[0] == 'l' && symbol_equal(pair, "d"));
		} else if ((!strcmp(op, "ldax") || !strcmp(op, "stax")) && symbol_equal(s->first, pair)) {
			use.memory = 1;
			use.write_bytes = !strcmp(op, "stax");
		} else if (symbol_equal(pair, "h")) {
			int dest = symbol_equal(s->first, "m");
			use.memory = dest || symbol_equal(s->second, "m") || !strcmp(op, "sphl") ||
			    !strcmp(op, "rld") || !strcmp(op, "rrd");
			use.write_bytes = dest && (!strcmp(op, "mov") || !strcmp(op, "mvi") ||
			    !strcmp(op, "inr") || !strcmp(op, "dcr"));
		}
		break;
	}
	return use;
}

/* A DW table can mix CS and DS offsets. Inspect the selected word, not
 * the type of the whole initializer list, before permitting a DS read. */
static int
code_word(const source_program_t *source, const symbol_table_t *symbols,
    const unsigned char *sections, size_t load)
{
	long address;
	if (!symbols_eval(symbols, source->records[load].statement.first,
	    symbols->addresses[load], &address)) return 0;
	address &= 0xffff;
	for (size_t j = 0; j < source->count; ++j) {
		const statement_t *s = &source->records[j].statement;
		long base = symbols->addresses[j];
		if (base < 0 || base > address || strcmp(s->opcode, "dw")) continue;
		long offset = address - base, bytes = source_size(s, symbols, base);
		if (offset % 2 || offset >= bytes) continue;
		const char *error;
		expr_t *tree = expr_parse(s->first, NULL, NULL, 1, &error);
		const expr_t *word = tree;
		long last = bytes - 2;
		while (word && word->kind == expr_list) {
			word = offset == last ? word->right : word->left;
			last -= 2;
		}
		int code = compact_type(source, sections, word, j) == section_code;
		expr_destroy(tree);
		return code;
	}
	return 0;
}

/* Z80 bit operations put (HL) in operand two. Other writes use operand
 * one. Indexed operations also use the internal M spelling but not HL. */
static int
hl_write(const statement_t *s)
{
	const char *op = s->opcode;
	if (s->index_reg) return 0;
	if (!strcmp(op, "rld") || !strcmp(op, "rrd")) return 1;
	if (!strcmp(op, "res") || !strcmp(op, "setbit"))
		return !strcmp(s->second, "m");
	if (!symbol_equal(s->first, "m")) return 0;
	if (!strcmp(op, "mov") || !strcmp(op, "mvi") || !strcmp(op, "inr") || !strcmp(op, "dcr"))
		return 1;
	return s->zsize && (!strcmp(op, "rlc") || !strcmp(op, "rrc") ||
	    !strcmp(op, "rl") || !strcmp(op, "rr") || !strcmp(op, "sla") ||
	    !strcmp(op, "sra") || !strcmp(op, "srl"));
}

/* A gap between data declarations can disappear when code moves to CS.
 * Check the original contract and the actual DS layout independently. */
static int
check_accesses(const source_program_t *source, const symbol_table_t *symbols,
    const region_plan_t *plan, FILE *diagnostics)
{
	/* One bit per possible offset. A store can straddle two objects. */
	unsigned char guarded[65536/8] = {0};
	int guards = 0;
	for (size_t j = plan->code_count; j < plan->count; ++j) {
		size_t k = plan->order[j];
		const compact_site_t *site = &plan->sites[k];
		if (!site->guard) continue;
		const source_record_t *record = &source->records[k];
		long first = symbols->addresses[k];
		if (site->guard == guard_terminator && first >= 0)
			first += source_size(&record->statement, symbols, first) - 1;
		long last = first + (site->guard == guard_word);
		if (first < 0 || last > 65535) {
			source_report(diagnostics, record, "compact layout: unknown offset for protected data");
			return 0;
		}
		for (long at = first; at <= last; ++at) guarded[at/8] |= 1u << (at%8);
		guards = 1;
	}
	/* Native Z80 extensions require a proven destination. Existing 8080
	 * applications also use computed buffers outside the literal tracker. */
	int native_z80 = 0;
	for (size_t i = 0; guards && i < source->count; ++i) {
		const statement_t *s = &source->records[i].statement;
		if (!strcmp(s->opcode, "end")) break;
		if (s->zsize) { native_z80 = 1; break; }
	}
	long hl = -1;
	for (size_t i = 0; i < source->count; ++i) {
		const source_record_t *record = &source->records[i];
		const statement_t *s = &record->statement;
		if (!strcmp(s->opcode, "end")) break;
		if (((!strcmp(s->opcode, "lhld") && pair_use(source, i, "h").memory) ||
		    (!strcmp(s->opcode, "ixread") && !plan->sites[i].jump_load) ||
		    !strcmp(s->opcode, "rdpair")) &&
		    code_word(source, symbols, plan->sections, i)) {
			source_report(diagnostics, record, "compact layout: code pointer from DW cannot be dereferenced through DS");
			return 0;
		}
		if (!guards) continue;
		const char *op = s->opcode;
		/* Check at the write, so an intervening test or an unknown entry
		 * cannot bypass protection. Only straight-line offsets are proven. */
		const source_binding_t *b = &source->bindings[i];
		if (*s->label || b->internal || b->indirect_entry || b->opaque_entry ||
		    plan->sites[i].jump_entry) hl = -1;
		if (hl_write(s)) {
			if (hl < 0 ? native_z80 : (guarded[hl/8] & (1u << (hl%8)))) {
				source_report(diagnostics, record, "compact layout: cannot exclude an (HL) write to protected data");
				return 0;
			}
		} else if (!strcmp(op, "lxi") && symbol_equal(s->first, "h")) {
			if (!symbols_eval(symbols, s->second, symbols->addresses[i], &hl) ||
			    hl < 0 || hl > 65535) hl = -1;
		} else if ((!strcmp(op, "inx") || !strcmp(op, "dcx")) && hl >= 0) {
			if (symbol_equal(s->first, "h")) hl = (hl + (*op == 'i' ? 1 : -1)) & 65535;
		} else if (!strcmp(op, "mov") || !strcmp(op, "mvi") || !strcmp(op, "inr") ||
		    !strcmp(op, "dcr") || !strcmp(op, "ixget")) {
			if (symbol_equal(s->first, "h") || symbol_equal(s->first, "l")) hl = -1;
		} else if (*op && strcmp(op, "nop") && strcmp(op, "equ") && strcmp(op, "bit"))
			hl = -1;
		/* No IX/IY alias proof for a protected compact object. Indexed
		 * CB forms other than BIT always write the addressed byte. */
		if (!strcmp(op, "block") && (s->first[0] == 'l' || s->first[0] == 'i')) {
			source_report(diagnostics, record, "compact layout: cannot exclude a block write to protected data");
			return 0;
		}
		int indexed_cb = s->index_reg && s->zsize == 4 && strncmp(op, "ix", 2);
		if (s->index_reg && (!strcmp(op, "ixstore") || !strcmp(op, "iximm") ||
		    !strcmp(op, "ixsp") || !strcmp(op, "inr") || !strcmp(op, "dcr") ||
		    (indexed_cb && strcmp(op, "bit")))) {
			source_report(diagnostics, record, "compact layout: cannot exclude an indexed write to protected data");
			return 0;
		}
		const char *text = s->first;
		pair_use_t use = {0};
		if (!strcmp(s->opcode, "lxi")) {
			text = s->second;
			use = pair_use(source, i, s->first);
		} else if (!strcmp(s->opcode, "sta")) use.write_bytes = 1;
		else if (!strcmp(op, "shld") || !strcmp(op, "ixwrite") || !strcmp(op, "wrpair")) use.write_bytes = 2;
		if (!use.write_bytes) continue;
		long address = 0;
		int known = symbols_eval(symbols, text, symbols->addresses[i], &address);
		for (int byte = 0; byte < use.write_bytes; ++byte) {
			unsigned at = ((unsigned long)address + use.offset + byte) & 0xffff;
			if (!known || (guarded[at/8] & (1u << (at%8)))) {
				source_report(diagnostics, record,
				    "compact layout: cannot exclude a write to a jump table, code pointer or message terminator");
				return 0;
			}
		}
	}
	return 1;
}

/* Data offsets can be used as native pointers. Code offsets are valid
 * in DW tables, but a normal memory operation always selects DS. */
static const char *
check_operand(const source_program_t *source, const symbol_table_t *symbols,
    const unsigned char *sections, size_t i)
{
	const statement_t *s = &source->records[i].statement;
	const source_binding_t *b = &source->bindings[i];
	const char *op = s->opcode, *text = s->first;
	int direct = !strcmp(op, "lda") || !strcmp(op, "sta") ||
	    !strcmp(op, "lhld") || !strcmp(op, "shld") || !strcmp(op, "ixload") ||
	    !strcmp(op, "ixread") || !strcmp(op, "ixwrite") ||
	    !strcmp(op, "rdpair") || !strcmp(op, "wrpair");
	int transfer = flow_transfer(s);
	int pair = !strcmp(op, "lxi");
	int word = !strcmp(op, "dw");
	int type;
	if (pair || !strcmp(op, "mvi")) text = s->second;
	else if (!direct && !transfer && !word && !storage(op) && strcmp(op, "equ") &&
	    strcmp(op, "align") && strcmp(op, "adi") && strcmp(op, "aci") &&
	    strcmp(op, "sui") && strcmp(op, "sbi") && strcmp(op, "ani") &&
	    strcmp(op, "xri") && strcmp(op, "ori") && strcmp(op, "cpi") &&
	    strcmp(op, "in") && strcmp(op, "out") && strcmp(op, "rst")) return NULL;
	if (!strcmp(op, "align")) {
		long boundary;
		if (!symbols_constant(symbols, text, &boundary)) return "compact ALIGN requires a constant boundary";
	}
	if (!strcmp(op, "equ")) type = compact_type(source, sections, NULL, i);
	else {
		const char *error;
		expr_t *tree = expr_parse(text, NULL, NULL, word || !strcmp(op, "db"), &error);
		type = compact_type(source, sections, tree, i);
		expr_destroy(tree);
	}
	if (type < 0) return "compact layout: unresolved or incompatible segment expression";
	if (transfer) {
		if (b->problem) return b->problem;
		if (type == section_data || (b->target >= 0 && sections[b->target] != section_code))
			return "compact layout: transfer must target code";
		if (b->target < 0 && (type || (b->address != 0 && b->address != 5)))
			return "compact layout: external transfer needs a symbolic code target";
	} else if (direct || pair) {
		if (type == section_code) return "compact layout: code address cannot be used as a DS pointer";
		if (!type && (direct || pair_use(source, i, s->first).memory)) {
			long value;
			if (!symbols_eval(symbols, text, symbols->addresses[i], &value) || value < 0 || value >= 256)
				return "compact layout: use a data label for an absolute memory address";
		}
	} else if (type && !word && strcmp(op, "equ"))
		return "compact layout: this operand needs an absolute value";
	return NULL;
}

int
compact_regions(const source_program_t *source, const symbol_table_t *symbols,
    region_plan_t *plan, FILE *diagnostics)
{
	size_t i = 0, count = 0;
	int origin = 0, started = 0, falls = 1;
	const char *problem = "cannot allocate compact placement";
	while (count < source->count && strcmp(source->records[count].statement.opcode, "end")) ++count;
	unsigned char *sections = calloc(source->count ? source->count : 1, 1);
	plan->sections = sections;
	plan->order = malloc((count ? count : 1) * sizeof(*plan->order));
	plan->sites = calloc(source->count ? source->count : 1, sizeof(*plan->sites));
	if (!sections || !plan->order || !plan->sites) goto failure;
	classify(source, count, sections);
	if (!compact_transfers(source, symbols, sections, plan->sites, diagnostics)) {
		regions_destroy(plan);
		return 0;
	}
	for (i = 0; i < count; ++i) {
		const statement_t *s = &source->records[i].statement;
		const char *op = s->opcode;
		int section = sections[i];
		if (section == section_absolute) {
			problem = "compact layout cannot relocate an explicit ASEG"; goto failure;
		}
		if (!strcmp(op, "org")) {
			long address;
			problem = "compact ORG requires initial 100h or a forward data origin";
			if (*s->label || *s->second ||
			    !symbols_constant(symbols, s->first, &address)) goto failure;
			if (!started) {
				if (origin || address != 0x100) goto failure;
				origin = 1;
				sections[i] = section_auto;
			} else if (section != section_data || falls || address < 0x100 ||
			    address > 65535 || address < symbols->addresses[i]) goto failure;
			continue;
		}
		if (!*op) continue;
		problem = plan->sites[i].jump_load ? NULL : check_operand(source, symbols, sections, i);
		if (problem) goto failure;
		if (!strcmp(op, "equ")) continue;
		if (storage(op)) {
			if (plan->sites[i].message) falls = 0;
			if (falls) {
				problem = "compact layout: fall-through into data or inline arguments requires a port";
				goto failure;
			}
		} else if (strcmp(op, "align")) {
			if (section == section_data) {
				problem = "compact layout: instruction in DSEG"; goto failure;
			}
			started = 1;
			falls = strcmp(op, "jmp") && strcmp(op, "ret") && strcmp(op, "rst") && strcmp(op, "pchl");
		}
	}
	if (!started) { problem = "compact layout needs a code entry"; goto failure; }
	if (i < source->count) {
		const statement_t *end = &source->records[i].statement;
		long value;
		problem = "compact END must designate the initial instruction";
		if (*end->second || (*end->first && (!symbols_eval(symbols, end->first,
		    symbols->addresses[i], &value) || value != 0x100))) goto failure;
	}
	/* Stable partition keeps source ordinals, native labels, and diagnostic
	 * locations intact. The original ORG describes the input only. */
	for (int section = section_code; section <= section_data; ++section) {
		for (i = 0; i < count; ++i) {
			if (sections[i] != section) continue;
			plan->order[plan->count++] = i;
		}
		if (section == section_code) plan->code_count = plan->count;
	}
	plan->reordered = 1;
	if (!check_accesses(source, symbols, plan, diagnostics)) {
		regions_destroy(plan);
		return 0;
	}
	return 1;

failure:
	if (i < source->count) source_report(diagnostics, &source->records[i], problem);
	else fprintf(diagnostics, "xlt88: %s\n", problem);
	regions_destroy(plan);
	return 0;
}
