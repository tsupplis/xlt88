#include <stdlib.h>
#include <string.h>
#include "fcb.h"
#include "flow.h"
#include "fcbaddr.h"
#include "fcbapi.h"
#include "fcbdef.h"
#include "storage.h"

static int
equal(const char *a, const char *b)
{
	return symbol_equal(a, b);
}

static int
bdos_entry(const source_program_t *source, const symbol_table_t *symbols, size_t i)
{
	const statement_t *stmt = &source->records[i].statement;
	long address;
	if (source->bindings)
		return source->bindings[i].target < 0 && source->bindings[i].address == 5;
	return flow_transfer(stmt) && symbols_eval(symbols, stmt->first, -1, &address) && address == 5;
}

static size_t
previous(const source_program_t *source, size_t i)
{
	while (i) {
		--i;
		if (source->records[i].statement.opcode[0] || source->records[i].statement.label[0]) return i;
	}
	return source->count;
}

static const symbol_t *
binding(const symbol_table_t *symbols, const char *text)
{
	const char *alias = symbol_alias(symbols, text);
	return alias ? symbol_find(symbols, alias) : NULL;
}

static long
object_size(const source_program_t *source, const symbol_table_t *symbols, const symbol_t *object)
{
	long size = 0;
	size_t record;
	if (!storage_find(source, symbols, object, &record, &size)) return 0;
	return size;
}

/* Reviewed COM files retain initialized FCBs as DB runs. Only separate
 * DOS slots can use those bytes without replacing their initial contents.
 * Stop at any other label or directive, even when its address is adjacent. */
static long
initialized_fcb(const source_program_t *source, const symbol_table_t *symbols,
    const symbol_t *object, size_t *record)
{
	long total = 0;
	if (!object || object->is_equ || !object->line || object->source_address < 0) return 0;
	*record = object->line - 1;
	for (size_t i = *record; i < source->count && total < 36; ++i) {
		const statement_t *s = &source->records[i].statement;
		if ((i != *record && s->label[0]) || strcmp(s->opcode, "db")) break;
		long pc = object->source_address + total;
		long bytes = source_size(s, symbols, pc);
		if (bytes <= 0 || bytes > 65536 - pc) break;
		total += bytes;
	}
	return total;
}

/* R0..R2 are a shared 24-bit, 128-byte-record field. Accept only a
 * relocatable object-plus-constant expression, never a numeric source address.
 * Other metadata and indirect aliases retain the existing storage audit. */
static const symbol_t *
record_field(const symbol_table_t *symbols, const char *text, int width)
{
	const char *error = NULL;
	const symbol_t *object = NULL;
	expr_t *tree = expr_parse(text, NULL, NULL, 0, &error);
	if (tree && tree->kind == expr_binary && tree->op == expr_plus) {
		const expr_t *name = tree->left, *offset = tree->right;
		if (name->kind == expr_integer) { name = tree->right; offset = tree->left; }
		if (name->kind == expr_symbol && offset->kind == expr_integer &&
		    offset->integer >= 33 && offset->integer <= 36 - width)
			object = binding(symbols, name->text);
	}
	expr_destroy(tree);
	return object;
}

static size_t
next_op(const source_program_t *source, size_t i)
{
	while (i < source->count && !source->records[i].statement.opcode[0]) ++i;
	return i;
}

static int
name_count(const statement_t *s)
{
	return equal(s->opcode, "mvi") && equal(s->first, "b") && symbol_number(s->second) == 12;
}

/* Return the exclusive end of a verified copier. The counter can be
 * initialized here or immediately before every call. The only internal
 * branch must repeat the read, never reinitialize the counter. */
static size_t
name_copy(const source_program_t *source, const symbol_table_t *symbols,
    size_t start, int *caller_count)
{
	static const char *const ops[] = {"mov", "stax", "inx", "inx", "dcr", "jnz", "ret"};
	static const char *const first[] = {"a", "d", "h", "d", "b"};
	size_t loop, i = start;
	*caller_count = !name_count(&source->records[start].statement);
	if (!*caller_count) i = next_op(source, i + 1);
	loop = i;
	for (size_t j = 0; j < sizeof(ops) / sizeof(*ops); ++j) {
		const statement_t *stmt;
		if (i >= source->count) return 0;
		stmt = &source->records[i].statement;
		if (j == 1 && equal(stmt->opcode, "ani") && symbol_number(stmt->first) == 127 && !stmt->second[0]) {
			i = next_op(source, i + 1);
			if (i >= source->count) return 0;
			stmt = &source->records[i].statement;
		}
		if (!equal(stmt->opcode, ops[j]) || (j < 5 && !equal(stmt->first, first[j]))) return 0;
		if (j == 0 ? !equal(stmt->second, "m") : stmt->second[0]) return 0;
		if (j == 5) {
			const symbol_t *target = binding(symbols, stmt->first);
			if (!target || target->is_equ || next_op(source, target->line - 1) != loop) return 0;
		}
		if (j == 6) return stmt->first[0] ? 0 : i + 1;
		i = next_op(source, i + 1);
	}
	return 0;
}

/* A straight-line register helper cannot dereference a caller's FCB.
 * Conditional returns are safe when the remaining path ends in RET. */
static size_t
register_leaf(const source_program_t *source, size_t start)
{
	static const char *const ops[] = {
		"mov", "cmp", "add", "adc", "sub", "sbb", "ora", "ana", "xra", "inr", "dcr",
		"cma", "cmc", "stc", "ral", "rar", "rlc", "rrc", "nop",
		"rz", "rnz", "rc", "rnc", "rp", "rm", "rpe", "rpo"
	};
	for (size_t i = start; i < source->count; i = next_op(source, i + 1)) {
		const statement_t *s = &source->records[i].statement;
		const char *op = s->opcode;
		if (equal(op, "ret")) return i + 1;
		if (equal(s->first, "m") || equal(s->second, "m")) return 0;
		if ((equal(op, "ani") || equal(op, "cpi")) && symbol_number(s->first) >= 0) continue;
		size_t j;
		for (j = 0; j < sizeof(ops) / sizeof(*ops); ++j) if (equal(op, ops[j])) break;
		if (j == sizeof(ops) / sizeof(*ops)) return 0;
	}
	return 0;
}

void
fcb_destroy(fcb_plan_t *plan)
{
	free(plan->calls);
	free(plan->grow);
	memset(plan, 0, sizeof(*plan));
}

int
fcb_analyze(const source_program_t *source, const symbol_table_t *symbols,
    const long *functions, fcb_plan_t *plan, FILE *diagnostics)
{
	return fcb_analyze_sets(source, symbols, functions, NULL, plan, diagnostics);
}

static int
analyze(const source_program_t *source, const symbol_table_t *symbols,
    const long *functions, const os_values_t *sets, fcb_plan_t *plan, FILE *diagnostics, int separate)
{
	unsigned char *objects = NULL, *allowed = NULL;
	size_t *regions = NULL;
	size_t i, j, count = source->count;
	const char *problem = "cannot allocate FCB analysis";
	int found = 0, result = 0;
	unsigned size_slot = 0;
	plan->calls = calloc(count ? count : 1, 1);
	plan->grow = calloc(count ? count : 1, 1);
	objects = calloc(symbols->count ? symbols->count : 1, 1);
	allowed = calloc(count ? count : 1, 1);
	regions = calloc(count ? count : 1, sizeof(*regions));
	if (!plan->calls || !plan->grow || !objects || !allowed || !regions) goto done;
	if (!separate) {
		result = fcb_default_plan(source, symbols, functions, plan->calls, &problem);
		if (result) { result = result > 0; goto done; }
	}
	/* A call must receive an exact object address through a proven-safe
	 * straight-line path; metadata safety is checked separately below. */
	for (i = 0; i < count; ++i) {
		const statement_t *stmt = &source->records[i].statement;
		size_t load;
		const symbol_t *object;
		if (!bdos_entry(source, symbols, i)) continue;
		if (separate && functions[i] < 0 && sets) {
			for (unsigned k = 0; k < sets[i].count; ++k)
				if (fcb_function(sets[i].values[k])) {
					problem = "sequential file calls require a single proven service";
					goto done;
				}
		}
		if (!fcb_function(functions[i])) continue;
		if (separate && functions[i] >= 33 && functions[i] != 35) {
			problem = "random calls require the standard FCB analysis";
			goto done;
		}
		found = 1;
		{
			fcb_address_t address;
			long value;
			problem = "file call needs a proven FCB address in DE";
			if (!fcb_address_before(source, i, &address)) goto done;
			load = address.definition;
			if (symbols_eval(symbols, address.expression, -1, &value) &&
			    (value == 0x5c || value == 0x6c)) {
				problem = "default CP/M FCB recognized; native storage and whole-program field-use proof are required";
				goto done;
			}
		}
		stmt = &source->records[load].statement;
		object = binding(symbols, stmt->second);
		if (!object || object->is_equ) goto done;
		if (!objects[object->id - 1]) {
			if (separate && plan->slots == 255) {
				problem = "too many sequential FCBs";
				goto done;
			}
			objects[object->id - 1] = separate ? ++plan->slots : 1;
		}
		allowed[load] = 1;
		plan->calls[i] = objects[object->id - 1];
		if (separate && functions[i] == 35) {
			/* The query must not invalidate an open native FCB. */
			problem = "file size requires 36 bytes for the CP/M record count";
			size_t start;
			if (object_size(source, symbols, object) < 36 &&
			    initialized_fcb(source, symbols, object, &start) < 36) goto done;
			if (!size_slot) {
				if (plan->slots == 255) { problem = "too many sequential FCBs"; goto done; }
				size_slot = ++plan->slots;
			}
			plan->calls[i] = size_slot;
		}
	}
	if (!found) { result = 1; goto done; }
	/* Require a dedicated zero-initialized reservation. 33-byte CP/M FCBs
	 * grow to 36 bytes; symbolic addressing relocates following objects. */
	for (j = 0; j < symbols->count; ++j) if (objects[j]) {
		const symbol_t *object = &symbols->items[j];
		long size;
		problem = "FCB must have dedicated DS storage of at least 33 bytes";
		if (!storage_find(source, symbols, object, &i, &size)) {
			if (!separate) goto done;
			problem = "separate FCB requires dedicated DS or initialized DB storage";
			size = initialized_fcb(source, symbols, object, &i);
		}
		if (size < 33) goto done;
		plan->grow[i] = !separate && size < 36;
		allowed[i] = 1;
		/* Another label at the object address is an untracked alias. */
		for (size_t k = 0; k < symbols->count; ++k)
			if (k != j && !symbols->items[k].is_equ && object->source_address >= 0 &&
			    symbols->items[k].source_address == object->source_address) {
				problem = "FCB storage has an untracked label alias"; goto done;
			}
	}
	/* No source bytes are repurposed in this mode. The caller reviews
	 * the DMA bounds and use of CP/M-only fields, including indirect uses. */
	if (separate) {
		fputs("xlt88: separate DOS sequential FCBs: review DMA bounds, file lifetime and CP/M metadata use (RC and allocation map are not synthesized)\n", diagnostics);
		result = 1;
		goto done;
	}
	/* Audit every entry to a helper, including each caller's own count. */
	for (i = 0; i < count; ++i) {
		const statement_t *stmt = &source->records[i].statement;
		const symbol_t *routine, *object;
		size_t start, end;
		int caller_count;
		if (!equal(stmt->opcode, "call") || bdos_entry(source, symbols, i)) continue;
		problem = "unrecognized subroutine may expose FCB storage";
		routine = binding(symbols, stmt->first);
		if (!routine || routine->is_equ) goto done;
		start = next_op(source, routine->line - 1);
		if (start == count) goto done;
		end = name_copy(source, symbols, start, &caller_count);
		if (end) {
			size_t load = previous(source, i), origin;
			long address;
			if (load == count || fcb_entry(source, i) || fcb_entry(source, load)) goto done;
			if (caller_count) {
				if (!name_count(&source->records[load].statement)) goto done;
				load = previous(source, load);
				if (load == count || fcb_entry(source, load)) goto done;
			}
			origin = previous(source, load);
			if (origin == count) goto done;
			stmt = &source->records[load].statement;
			object = binding(symbols, stmt->second);
			if (!equal(stmt->opcode, "lxi") || !equal(stmt->first, "d") || !object || !objects[object->id - 1]) goto done;
			stmt = &source->records[origin].statement;
			if (!equal(stmt->opcode, "lxi") || !equal(stmt->first, "h") ||
			    !symbols_eval(symbols, stmt->second, -1, &address) || (address != 0x5c && address != 0x6c)) goto done;
			allowed[load] = 1;
		} else if (!(end = register_leaf(source, start))) goto done;
		allowed[i] = 1;
		for (j = start; j < end; ++j) {
			if (regions[j] && regions[j] != start + 1) goto done;
			regions[j] = start + 1;
		}
	}
	for (i = 0; i < count; ++i) {
		const statement_t *stmt = &source->records[i].statement;
		const symbol_t *dest;
		/* Only the verified loop edge may enter the middle of a helper. */
		if (flow_transfer(stmt) && (source->bindings ? source->bindings[i].target >= 0 :
		    (dest = binding(symbols, stmt->first)) && !dest->is_equ)) {
			size_t entry = source->bindings ? (size_t)source->bindings[i].target : dest->line - 1;
			entry = next_op(source, entry);
			if (entry < count && (equal(source->records[entry].statement.opcode, "db") ||
			    equal(source->records[entry].statement.opcode, "dw") || equal(source->records[entry].statement.opcode, "ds"))) {
				problem = "transfer to data cannot be audited"; goto done;
			}
			if (entry < count && regions[entry] &&
			    !(allowed[i] && equal(stmt->opcode, "call") && entry + 1 == regions[entry]) &&
			    !(regions[i] == regions[entry] && equal(stmt->opcode, "jnz"))) {
				problem = "control transfer enters audited FCB helper"; goto done;
			}
		}
		if (regions[i]) {
			if (regions[i] == i + 1) {
				size_t before = i;
				while (before && !source->records[before-1].statement.opcode[0]) --before;
				if (!before || (!equal(source->records[before-1].statement.opcode, "jmp") &&
				    !equal(source->records[before-1].statement.opcode, "ret"))) {
					problem = "FCB helper can be entered by fallthrough"; goto done;
				}
			}
			continue;
		}
		if (equal(stmt->opcode, "ldax") || equal(stmt->opcode, "ret") ||
		    (stmt->opcode[0] == 'r' && strlen(stmt->opcode) <= 3 &&
		    !equal(stmt->opcode, "rlc") && !equal(stmt->opcode, "rrc") &&
		    !equal(stmt->opcode, "ral") && !equal(stmt->opcode, "rar") && !equal(stmt->opcode, "rst"))) {
			problem = "unproved indirect memory or return in FCB program"; goto done;
		}
		/* All indirect reads outside the copier need a straight-line address
		 * definition. This prevents synthesized aliases to repurposed fields. */
		if ((equal(stmt->opcode, "mov") && equal(stmt->second, "m")) ||
		    equal(stmt->first, "m")) {
			size_t load = previous(source, i);
			long offset = 0, address;
			if (fcb_entry(source, i)) { problem = "indirect read has an alternate entry"; goto done; }
			while (load != count && equal(source->records[load].statement.opcode, "inx") &&
			    equal(source->records[load].statement.first, "h") && !fcb_entry(source, load)) {
				++offset; load = previous(source, load);
			}
			problem = "indirect read address is not proven outside FCB metadata";
			if (load == count || !equal(source->records[load].statement.opcode, "lxi") ||
			    !equal(source->records[load].statement.first, "h") ||
			    !binding(symbols, source->records[load].statement.second) ||
			    !symbols_eval(symbols, source->records[load].statement.second, -1, &address)) goto done;
			for (j = 0; j < symbols->count; ++j) if (objects[j]) {
				long base = symbols->items[j].source_address;
				if (base < 0 || (address + offset >= base && address + offset < base + object_size(source, symbols, &symbols->items[j]))) goto done;
			}
		}
		if (equal(stmt->opcode, "rdpair") && equal(stmt->second, "sp")) {
			problem = "stack storage is not proven separate from FCBs"; goto done;
		}
		int store_record = equal(stmt->opcode, "sta") || equal(stmt->opcode, "shld") ||
		    equal(stmt->opcode, "wrpair");
		if (store_record || equal(stmt->opcode, "lda") || equal(stmt->opcode, "lhld") ||
		    equal(stmt->opcode, "rdpair")) {
			const symbol_t *address = binding(symbols, stmt->first);
			const symbol_t *record = record_field(symbols, stmt->first,
			    equal(stmt->opcode, "lda") || equal(stmt->opcode, "sta") ? 1 : 2);
			if (record && !record->is_equ && objects[record->id - 1] &&
			    object_size(source, symbols, record) >= 36) {
				if (store_record) continue;
				allowed[i] = 1;
			}
			if (!allowed[i] && (!address || address->is_equ || address->source_address < 0)) {
				problem = "direct memory address cannot be audited for FCB aliases"; goto done;
			}
		}
		if (equal(stmt->opcode, "lxi") && equal(stmt->first, "sp")) {
			const symbol_t *top = binding(symbols, stmt->second);
			size_t reserve = top ? previous(source, top->line - 1) : count;
			long size;
			problem = "stack storage is not proven separate from FCBs";
			if (reserve == count || !equal(source->records[reserve].statement.opcode, "ds") ||
			    !symbols_eval(symbols, source->records[reserve].statement.first, -1, &size) || size < 128) goto done;
		}
		if ((equal(stmt->opcode, "inx") || equal(stmt->opcode, "dcx")) && equal(stmt->first, "sp")) {
			problem = "stack pointer arithmetic cannot be audited"; goto done;
		}
		if (bdos_entry(source, symbols, i) && (functions[i] == 26 ||
		    (sets && memchr(sets[i].values, 26, sets[i].count)))) {
			fcb_address_t address;
			const symbol_t *buffer;
			long size;
			size_t storage;
			problem = "DMA must reference dedicated DS storage of at least 128 bytes";
			if (!fcb_address_before(source, i, &address)) goto done;
			buffer = binding(symbols, address.expression);
			if (!buffer || objects[buffer->id - 1] ||
			    !storage_find(source, symbols, buffer, &storage, &size) || size < 128) goto done;
		}

		/* Apart from R0..R2 only the proved copier may write memory.
		 * Reject stack/pointer tricks and dynamically computed transfers too. */
		problem = "unproven memory write or pointer escape in FCB program";
		if (equal(stmt->opcode, "sta") || equal(stmt->opcode, "shld") || equal(stmt->opcode, "stax") ||
		    equal(stmt->opcode, "wrpair") || equal(stmt->opcode, "xthl") ||
		    equal(stmt->opcode, "pchl") || equal(stmt->opcode, "sphl") ||
		    equal(stmt->opcode, "push") || equal(stmt->opcode, "pop") ||
		    ((equal(stmt->opcode, "mov") || equal(stmt->opcode, "mvi") || equal(stmt->opcode, "inr") ||
		    equal(stmt->opcode, "dcr")) && equal(stmt->first, "m"))) goto done;
		if (equal(stmt->opcode, "lxi") && !equal(stmt->first, "sp")) {
			long address;
			if (!binding(symbols, stmt->second) &&
			    (!symbols_eval(symbols, stmt->second, -1, &address) || address >= 0x100)) {
				problem = "computed address cannot be relocated with FCB storage"; goto done;
			}
		}
		if (flow_transfer(stmt)) {
			long address = symbol_value(symbols, stmt->first);
			if (address >= 0 && address != 0 && address != 5) { problem = "numeric transfer cannot be audited for FCB aliases"; goto done; }
			if (!equal(stmt->opcode, "jmp") && stmt->opcode[0] == 'c' && !bdos_entry(source, symbols, i) && !allowed[i]) {
				problem = "unrecognized subroutine may expose FCB storage"; goto done;
			}
		}
		/* Reject every unapproved occurrence of an FCB symbol, including
		 * arithmetic expressions and EQU aliases. Values are source offsets. */
		for (j = 0; j < symbols->count; ++j) if (objects[j]) {
			const symbol_t *object = &symbols->items[j];
			const char *operands[] = {stmt->first, stmt->second};
			for (size_t k = 0; k < 2; ++k) {
				long value;
				const symbol_t *direct = binding(symbols, operands[k]);
				if (allowed[i]) continue;
				if ((direct && direct->id == object->id) ||
				    (symbols_eval(symbols, operands[k], -1, &value) && object->source_address >= 0 &&
				    value >= object->source_address && value < object->source_address + object_size(source, symbols, object))) {
					problem = "FCB field access or address escape needs translation"; goto done;
				}
			}
		}
	}
	result = 1;
done:
	if (!result) fprintf(diagnostics, "xlt88: DOS FCB analysis: %s\n", problem);
	free(objects); free(allowed); free(regions);
	return result;
}

int
fcb_analyze_sets(const source_program_t *source, const symbol_table_t *symbols,
    const long *functions, const os_values_t *sets, fcb_plan_t *plan, FILE *diagnostics)
{
	return analyze(source, symbols, functions, sets, plan, diagnostics, 0);
}

int
fcb_sequential(const source_program_t *source, const symbol_table_t *symbols,
    const long *functions, const os_values_t *sets, fcb_plan_t *plan, FILE *diagnostics)
{
	return analyze(source, symbols, functions, sets, plan, diagnostics, 1);
}
