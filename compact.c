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

/* Verify the emitted instruction stream after shrinking. Input byte counts
 * alone miss native expansion. Round up at each alignment, independently
 * in each segment. DS can refer to an earlier data label or a location
 * EQU. Reuse the bound symbol expressions, with a private copy of their
 * offsets. CS offsets are upper bounds and cannot define reserve counts. */
int
compact_fits(const source_program_t *source, const symbol_table_t *symbols,
    const target_program_t *target, long limit, FILE *diagnostics)
{
	long pc = 0;
	int data = 0;
	symbol_table_t placed = *symbols;
	placed.items = calloc(symbols->count ? symbols->count : 1, sizeof(*placed.items));
	if (!placed.items) {
		fputs("xlt88: cannot allocate compact symbol offsets\n", diagnostics);
		return 0;
	}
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
		if (event->kind == output_data_bytes || event->kind == output_data_words ||
		    event->kind == output_reserve_bytes) {
			if (data && !event->source_line) {
				statement_t literal = {0};
				const char *text = event->operands[0].text;
				if (!text || strlen(text) >= sizeof(literal.first)) goto failure;
				strcpy(literal.first, text);
				strcpy(literal.opcode, event->kind == output_data_bytes ? "db" :
				    event->kind == output_data_words ? "dw" : "ds");
				size = source_size(&literal, &placed, pc);
				goto check_size;
			}
			/* CALL/POP adapters with writable inline bytes need CS=DS. */
			if (!record || !storage(record->statement.opcode)) {
				if (record) source_report(diagnostics, record,
				    "compact layout: inline service storage requires the 8080 model");
				else fputs("xlt88: compact layout cannot place inline service storage\n", diagnostics);
				goto failure;
			}
		}
		if (event->kind == output_origin) {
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
check_size:
		;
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
	free(placed.items);
	return 1;
failure:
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

/* Distinguish an immediately dereferenced pair from a scalar constant.
 * Follow address adjustments and XCHG, stopping at an unknown use. */
static int
dereferenced(const source_program_t *source, size_t i, const char *pair)
{
	if (symbol_equal(pair, "sp")) return 1;
	for (++i; i < source->count; ++i) {
		const statement_t *s = &source->records[i].statement;
		const char *op = s->opcode;
		if (!*op || !strcmp(op, "nop") || !strcmp(op, "equ") ||
		    !strcmp(op, "inx") || !strcmp(op, "dcx")) continue;
		if (!strcmp(op, "xchg")) {
			if (symbol_equal(pair, "h")) pair = "d";
			else if (symbol_equal(pair, "d")) pair = "h";
			continue;
		}
		if (!strcmp(op, "ldax") || !strcmp(op, "stax")) return symbol_equal(s->first, pair);
		return symbol_equal(pair, "h") && (!strcmp(op, "sphl") ||
		    symbol_equal(s->first, "m") || symbol_equal(s->second, "m"));
	}
	return 0;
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
		int code = relocation_type(source, sections, word, j, 1, 0) == section_code;
		expr_destroy(tree);
		return code;
	}
	return 0;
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
	    !strcmp(op, "lhld") || !strcmp(op, "shld");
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
	if (!strcmp(op, "equ")) type = relocation_symbol(source, sections, s->label, 1, 0);
	else {
		const char *error;
		expr_t *tree = expr_parse(text, NULL, NULL, word || !strcmp(op, "db"), &error);
		type = relocation_type(source, sections, tree, i, 1, 0);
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
		if (!strcmp(op, "lhld") && dereferenced(source, i, "h") &&
		    code_word(source, symbols, sections, i))
			return "compact layout: code pointer from DW cannot be dereferenced through DS";
		if (!type && (direct || dereferenced(source, i, s->first))) {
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
	plan->order = malloc((count ? count : 1) * sizeof(*plan->order));
	plan->sites = calloc(source->count ? source->count : 1, sizeof(*plan->sites));
	if (!sections || !plan->order || !plan->sites) goto failure;
	classify(source, count, sections);
	if (!compact_transfers(source, symbols, sections, plan->sites, diagnostics)) {
		free(sections);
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
			    !symbols_eval(symbols, s->first, symbols->addresses[i], &address)) goto failure;
			if (!started) {
				if (origin || address != 0x100) goto failure;
				origin = 1;
				sections[i] = section_auto;
			} else if (section != section_data || falls || address < 0x100 ||
			    address > 65535 || address < symbols->addresses[i]) goto failure;
			continue;
		}
		if (!*op) continue;
		problem = check_operand(source, symbols, sections, i);
		if (problem) goto failure;
		if (!strcmp(op, "equ")) continue;
		if (!strcmp(op, "pchl")) {
			problem = "compact layout: PCHL requires a proven code pointer";
			goto failure;
		}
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
			falls = strcmp(op, "jmp") && strcmp(op, "ret") && strcmp(op, "rst");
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
	free(sections);
	return 1;

failure:
	if (i < source->count) source_report(diagnostics, &source->records[i], problem);
	else fprintf(diagnostics, "xlt88: %s\n", problem);
	free(sections);
	regions_destroy(plan);
	return 0;
}
