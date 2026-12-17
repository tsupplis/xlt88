#include <stdlib.h>
#include <string.h>
#include "target.h"

static const char *const conditions[] = {
	"jz", "jnz", "jc", "jnc", "jp", "jnp", "js", "jns", "jo", "jno",
	"je", "jne", "ja", "jbe", "jae", "jb", "jnae", "jnb", "jpe", "jpo"
};

static int
condition(const output_t *event)
{
	size_t i;
	if (event->kind != output_instruction) return -1;
	for (i = 0; i < sizeof(conditions)/sizeof(conditions[0]); ++i)
		if (!strcmp(event->text, conditions[i])) return (int)i;
	return -1;
}

static int
same(const char *a, const char *b)
{
	return a && b ? !strcmp(a, b) : a == b;
}

static int
matches(const output_t *branch, const output_t *label)
{
	const operand_t *destination = &branch->operands[0];
	if (destination->kind == operand_internal_label)
		return label->kind == output_internal_definition && same(destination->text, label->text) &&
		    branch->operands[1].value == label->operands[0].value;
	return destination->kind == operand_branch && destination->text &&
	    label->kind == output_label && label->operands[0].value && same(destination->text, label->text);
}

static int
byte_register(const operand_t *op)
{
	return op->kind == operand_register && op->text && strlen(op->text) == 2 &&
	    strchr("abcd", op->text[0]) && strchr("lh", op->text[1]);
}

/* Branch proofs need the longest encoding. Flat overflow rejection needs
 * the shortest, since assemblers can relax jumps and displacements. */
static int
byte_bound(const output_t *event, int minimum)
{
	const char *op = event->text;
	const operand_t *first = &event->operands[0], *second = &event->operands[1];
	switch (event->kind) {
	case output_instruction:
		if (condition(event) >= 0) return minimum || event->short_branch ? 2 : 5;
		if (!strcmp(op, "loop")) return 2;
		if (!strcmp(op, "lodsb")) return 1;
		{
			static const char *const known[] = {
				"mov", "add", "adc", "sub", "sbb", "cmp", "inc", "dec",
				"and", "or", "xor", "test", "xchg", "push", "pop", "pushf", "popf",
				"lahf", "sahf", "shl", "shr", "sar", "rol", "ror", "rcl", "rcr",
				"call", "jmp", "ret", "int", "in", "out", "nop", "hlt",
				"cli", "sti", "clc", "stc", "cmc", "not", "daa"
			};
			size_t i;
			for (i = 0; i < sizeof(known)/sizeof(known[0]); ++i)
				if (!strcmp(op, known[i])) break;
			if (i == sizeof(known)/sizeof(known[0])) return -1;
		}
		for (size_t i = 0; i < 2; ++i) {
			const operand_t *mem = &event->operands[i], *other = &event->operands[1-i];
			if (mem->kind != operand_memory && mem->kind != operand_byte_memory) continue;
			int indirect = !mem->expression && (same(mem->text, "bx") ||
			    same(mem->text, "si") || same(mem->text, "di"));
			int bytes = indirect ? 2 + !!mem->use_es : 5;
			if (!indirect && minimum) {
				int accumulator = other->kind == operand_register &&
				    (same(other->text, "al") || same(other->text, "ax"));
				bytes = accumulator && !strcmp(op, "mov") ? 3 : 4;
			}
			if (indirect && mem->value) bytes += minimum ? 1 : 2;
			if (other->kind != operand_register && (!minimum || !strcmp(op, "mov")))
				bytes += mem->kind == operand_byte_memory ? 1 : 2;
			return bytes;
		}
		if (!strcmp(op, "jmp")) return minimum || event->short_branch ? 2 : 3;
		if (!strcmp(op, "call")) return minimum && first->kind == operand_register ? 2 : 3;
		if (!strcmp(op, "mov")) return second->kind == operand_register || byte_register(first) ? 2 : 3;
		if (!strcmp(op, "push") || !strcmp(op, "pop")) return first->kind == operand_register ? 1 : 3;
		if ((!strcmp(op, "inc") || !strcmp(op, "dec")) && first->kind == operand_register && first->text &&
		    (!strcmp(first->text, "ax") || !strcmp(first->text, "bx") || !strcmp(first->text, "cx") ||
		     !strcmp(first->text, "dx") || !strcmp(first->text, "si") || !strcmp(first->text, "di") ||
		     !strcmp(first->text, "bp") || !strcmp(first->text, "sp"))) return 1;
		if (minimum && !strcmp(op, "xchg") &&
		    (same(first->text, "ax") || same(second->text, "ax"))) return 1;
		if (minimum && (!strcmp(op, "in") || !strcmp(op, "out")) &&
		    (same(first->text, "dx") || same(second->text, "dx"))) return 1;
		if (!strcmp(op, "inc") || !strcmp(op, "dec") || !strcmp(op, "xchg") ||
		    !strcmp(op, "not") || !strcmp(op, "int") || !strcmp(op, "in") || !strcmp(op, "out")) return 2;
		if (!strcmp(op, "shl") || !strcmp(op, "shr") || !strcmp(op, "sar") || !strcmp(op, "rol") ||
		    !strcmp(op, "ror") || !strcmp(op, "rcl") || !strcmp(op, "rcr"))
			return minimum || (second->kind == operand_immediate && second->value == 1) ? 2 : 3;
		if (!strcmp(op, "add") || !strcmp(op, "adc") || !strcmp(op, "sub") ||
		    !strcmp(op, "sbb") || !strcmp(op, "cmp") || !strcmp(op, "and") ||
		    !strcmp(op, "or") || !strcmp(op, "xor") || !strcmp(op, "test"))
			return second->kind == operand_register ? 2 :
			    byte_register(first) ? (same(first->text, "al") ? 2 : 3) : minimum ? 3 : 4;
		if (!strcmp(op, "ret")) return (first->kind == operand_register && !first->text && !first->expression) ? 1 : 3;
		if (!strcmp(op, "lahf") || !strcmp(op, "sahf") || !strcmp(op, "nop") ||
		    !strcmp(op, "pushf") || !strcmp(op, "popf") || !strcmp(op, "hlt") ||
		    !strcmp(op, "cli") || !strcmp(op, "sti") || !strcmp(op, "clc") ||
		    !strcmp(op, "stc") || !strcmp(op, "cmc") || !strcmp(op, "daa")) return 1;
		return -1;
	case output_data_bytes: case output_data_words:
		/* The translator splits initializers into individual events.
		 * DW strings have assembler-dependent packing. */
		if (!first->expression || first->expression->kind == expr_list) return -1;
		if (first->expression->kind == expr_string) {
			if (event->kind != output_data_bytes) return -1;
			size_t length = strlen(first->expression->text);
			return length >= 2 && length <= 129 ? (int)length - 2 : -1;
		}
		return event->kind == output_data_bytes ? 1 : 2;
	case output_comment: case output_line_end: case output_label:
	case output_internal_definition: case output_equate: return 0;
	default: return -1;
	}
}

int
target_byte_bound(const output_t *event)
{
	return byte_bound(event, 0);
}

int
target_byte_minimum(const output_t *event)
{
	return byte_bound(event, 1);
}

static const char *
range_problem(const target_program_t *program, size_t from, const output_t *branch)
{
	size_t i, found = program->count, low, high;
	int distance = 0;
	for (i = 0; i < program->count; ++i) if (matches(branch, &program->events[i])) {
		if (found != program->count) return "ambiguous branch target";
		found = i;
	}
	if (found == program->count) return "no local branch target";
	/* rel8 is relative to the end of the new two-byte instruction.
	 * In a forward fold the old JMP disappears from the gap. */
	low = found < from ? found + 1 : from + 1;
	high = found < from ? from : found;
	for (i = low; i < high; ++i) {
		if (&program->events[i] == branch) continue;
		int size = target_byte_bound(&program->events[i]);
		if (size < 0) return "variable layout prevents a rel8 proof";
		if ((distance += size) > (found < from ? 126 : 127)) return "distance bound exceeds rel8 range";
	}
	return NULL;
}

static int
fits(const target_program_t *program, size_t from, const output_t *branch)
{
	return !range_problem(program, from, branch);
}

static size_t
next(const target_program_t *program, size_t index)
{
	while (++index < program->count) {
		output_kind_t kind = program->events[index].kind;
		if (kind != output_comment && kind != output_line_end) break;
	}
	return index;
}

/* Removed events retain their slot so source/event indices remain stable. */
static void
clear_event(output_t *event)
{
	free((void *)event->text);
	for (size_t i = 0; i < 2; ++i) {
		free((void *)event->operands[i].text);
		expr_destroy(event->operands[i].expression);
	}
	*event = (output_t){ .kind = output_line_end, .source_line = event->source_line };
}

static int
is_instruction(const output_t *event, const char *name)
{
	return event->kind == output_instruction && !strcmp(event->text, name);
}

/* While the saved ES is on the stack, SP and ES differ from their
 * source-level values. Arithmetic on ordinary registers and flag images
 * cannot observe either one. Keep memory and implicit stack uses out. */
static int
segment_neutral(const output_t *event)
{
	static const char *const operations[] = {
		"mov", "xchg", "add", "adc", "sub", "sbb", "cmp", "inc", "dec",
		"and", "or", "xor", "test", "not", "rol", "ror", "rcl", "rcr",
		"shl", "shr", "lahf", "sahf", "stc", "cmc", "clc", "nop"
	};
	if (event->kind != output_instruction) return 0;
	for (size_t i = 0; i < 2; ++i) {
		const operand_t *arg = &event->operands[i];
		if (arg->kind == operand_immediate || arg->kind == operand_expression) continue;
		if (arg->kind != operand_register || same(arg->text, "sp") ||
		    same(arg->text, "es") || same(arg->text, "ss")) return 0;
	}
	for (size_t i = 0; i < sizeof(operations)/sizeof(*operations); ++i)
		if (is_instruction(event, operations[i])) return 1;
	return 0;
}

/* Keep the saved segment on the stack across register-only setup.
 * A label, memory access or stack observation ends the window. Only
 * the backend can certify that the next body ignores incoming ES. */
static void
coalesce_segment_saves(target_program_t *program)
{
	for (size_t i = 0; i < program->count; ++i) {
		output_t *pop = &program->events[i];
		if (!is_instruction(pop, "pop") || pop->operands[0].kind != operand_register ||
		    !same(pop->operands[0].text, "es")) continue;
		size_t j = next(program, i);
		while (j < program->count && segment_neutral(&program->events[j])) j = next(program, j);
		if (j == program->count) continue;
		output_t *push = &program->events[j];
		if (is_instruction(push, "push") && push->operands[0].save_only &&
		    push->operands[0].kind == operand_register && same(push->operands[0].text, "es")) {
			target_note(program, push->source_line, "share-es", 1, 2, "register setup leaves saved ES untouched");
			clear_event(pop);
			clear_event(push);
		} else target_note(program, pop->source_line, "share-es", 0, 0,
		    "no compatible save before the next barrier");
	}
}

static int
word_step(const output_t *event)
{
	const operand_t *op = &event->operands[0];
	return (is_instruction(event, "inc") || is_instruction(event, "dec")) &&
	    op->kind == operand_register && op->text &&
	    (!strcmp(op->text, "bx") || !strcmp(op->text, "cx") ||
	     !strcmp(op->text, "dx") || !strcmp(op->text, "sp"));
}

/* MOV, including indirect byte transfers, preserves native flags. Exclude
 * writes to AX or AH because the saved image must also survive. */
static int
flag_neutral(const output_t *event)
{
	const operand_t *dst = &event->operands[0];
	return is_instruction(event, "nop") || (is_instruction(event, "mov") &&
	    (dst->kind != operand_register || (!same(dst->text, "ax") && !same(dst->text, "ah"))));
}

static size_t
next_flag_event(const target_program_t *program, size_t i)
{
	do {
		i = next(program, i);
	} while (i < program->count && flag_neutral(&program->events[i]));
	return i;
}

/* LAHF fixes AH bits 1/3/5 to 1/0/0. Immediate changes confined to flag
 * bits retain that representation. */
static int
canonical_flags(const output_t *event)
{
	const operand_t *dst = &event->operands[0], *src = &event->operands[1];
	if (dst->kind != operand_register || !same(dst->text, "ah") ||
	    src->kind != operand_immediate || src->value < 0 || src->value > 255) return 0;
	if (is_instruction(event, "xor")) return !(src->value & 0x2a);
	if (is_instruction(event, "or")) return !(src->value & 0x28);
	if (is_instruction(event, "and")) return (src->value & 2) != 0;
	return 0;
}

static void
reuse_flag_image(target_program_t *program)
{
	/* A canonical image can outlive a change to native flags. Only SAHF
	 * makes it current again. Untrusted AH (e.g. POP PSW) may contain
	 * different reserved bits, even immediately after SAHF. */
	int canonical = 0, current = 0;
	for (size_t i = 0; i < program->count; ++i) {
		output_t *event = &program->events[i];
		if (event->kind == output_comment || event->kind == output_line_end ||
		    flag_neutral(event) || condition(event) >= 0) continue;
		if (is_instruction(event, "lahf")) {
			if (current) {
				target_note(program, event->source_line, "reuse-ah", 1, 1, "AH already holds the current flags");
				clear_event(event);
			}
			canonical = current = 1;
		} else if (is_instruction(event, "sahf")) current = canonical;
		else if (word_step(event) || canonical_flags(event)) current = 0;
		else canonical = current = 0;
	}
}

/* A word step neither reads SAHF's flags nor changes AH. When another SAHF
 * follows, only that final restore is observable. INC/DEC's OF is unchanged
 * by either SAHF; labels, byte steps and other instructions stop the proof. */
static void
defer_flag_restore(target_program_t *program)
{
	for (size_t i = 0; i < program->count; ++i) {
		size_t cursor;
		if (!is_instruction(&program->events[i], "sahf")) continue;
		cursor = next_flag_event(program, i);
		if (cursor == program->count || !word_step(&program->events[cursor])) continue;
		do {
			cursor = next_flag_event(program, cursor);
		} while (cursor < program->count && word_step(&program->events[cursor]));
		if (cursor < program->count && is_instruction(&program->events[cursor], "sahf")) {
			target_note(program, program->events[i].source_line, "defer-sahf", 1, 1, "word step does not read flags");
			clear_event(&program->events[i]);
		}
	}
}

/* Word steps separated by flag-neutral moves can share the saved image.
 * Labels and unrecognized instructions terminate the proof. */
static void
coalesce_flags(target_program_t *program)
{
	for (size_t i = 0; i < program->count; ++i) {
		size_t cursor;
		if (!is_instruction(&program->events[i], "lahf")) continue;
		cursor = next_flag_event(program, i);
		while (cursor < program->count) {
			output_t *event = &program->events[cursor];
			if (word_step(event)) {
				cursor = next_flag_event(program, cursor);
				continue;
			}
			if (is_instruction(event, "sahf")) {
				size_t following = next_flag_event(program, cursor);
				size_t step = following < program->count ? next_flag_event(program, following) : program->count;
				if (step < program->count && is_instruction(&program->events[following], "lahf") &&
				    word_step(&program->events[step])) {
					target_note(program, event->source_line, "share-flags", 1, 2, "word steps preserve the saved AH image");
					clear_event(event);
					clear_event(&program->events[following]);
					cursor = step;
					continue;
				}
			}
			break;
		}
	}
}

/* Only marked decrements have a proof that the flags can be discarded.
 * The original JNZ is emitted as JZ skip / JMP target / skip. Measure
 * the replacement at DEC, including the two bytes of LOOP itself. */
static int
disabled(const target_program_t *program, const output_t *event)
{
	return program->controls && program->controls[event->source_line].no_short;
}

static int
counted_loops(target_program_t *program)
{
	for (size_t i = 0; i < program->count; ++i) {
		output_t *dec = &program->events[i];
		if (!dec->operands[0].loop_counter || !is_instruction(dec, "dec")) continue;
		size_t test = next(program, i);
		size_t jump = test < program->count ? next(program, test) : program->count;
		size_t label = jump < program->count ? next(program, jump) : program->count;
		if (label == program->count || !is_instruction(&program->events[test], "jz") ||
		    !is_instruction(&program->events[jump], "jmp") ||
		    !matches(&program->events[test], &program->events[label])) {
			target_note(program, dec->source_line, "loop", 0, 0, "no adjacent JNZ");
			continue;
		}
		if (disabled(program, dec) || disabled(program, &program->events[test]) ||
		    disabled(program, &program->events[jump])) {
			target_note(program, dec->source_line, "loop", 0, 0, "disabled by jump control");
			continue;
		}
		const char *problem = range_problem(program, i, &program->events[jump]);
		if (problem) {
			target_note(program, dec->source_line, "loop", 0, 0, problem);
			continue;
		}
		char *name = malloc(sizeof("loop"));
		if (!name) return 0;
		strcpy(name, "loop");
		unsigned long line = dec->source_line;
		clear_event(dec);
		clear_event(&program->events[test]);
		output_t *transfer = &program->events[jump];
		free((void *)transfer->text);
		transfer->text = name;
		transfer->short_branch = 1;
		target_note(program, line, "loop", 1, 1, "CX countdown fits a short branch");
	}
	return 1;
}

static int
shorten_branches(target_program_t *program)
{
	int changed = 0;
	for (size_t i = 0; i < program->count; ++i) {
		output_t *branch = &program->events[i];
		int code = condition(branch);
		size_t jump, label;
		if (disabled(program, branch)) continue;
		if (code < 0) {
			if (!branch->short_branch && is_instruction(branch, "jmp") && fits(program, i, branch)) {
				target_note(program, branch->source_line, "short-jmp", 1, 1, "target fits rel8");
				branch->short_branch = changed = 1;
			}
			continue;
		}
		jump = next(program, i);
		label = jump < program->count ? next(program, jump) : program->count;
		if (label < program->count && !disabled(program, &program->events[jump]) &&
		    program->events[jump].kind == output_instruction &&
		    !strcmp(program->events[jump].text, "jmp") && matches(branch, &program->events[label]) &&
		    fits(program, i, &program->events[jump])) {
			output_t *transfer = &program->events[jump];
			char *name = malloc(strlen(conditions[code ^ 1]) + 1);
			if (!name) return -1;
			strcpy(name, conditions[code ^ 1]);
			free((void *)branch->text);
			branch->text = name;
			for (size_t operand = 0; operand < 2; ++operand) {
				free((void *)branch->operands[operand].text);
				expr_destroy(branch->operands[operand].expression);
				branch->operands[operand] = transfer->operands[operand];
			}
			free((void *)transfer->text);
			int saved = transfer->short_branch ? 2 : 3;
			*transfer = (output_t){ .kind = output_line_end, .source_line = transfer->source_line };
			target_note(program, branch->source_line, "fold-jump", 1, saved, "conditional target fits rel8");
			branch->short_branch = changed = 1;
		} else if (!branch->short_branch && fits(program, i, branch)) {
			branch->short_branch = changed = 1;
		}
	}
	return changed;
}

static int
plain_return(const output_t *event)
{
	return is_instruction(event, "ret") && event->operands[0].kind == operand_register &&
	    !event->operands[0].text;
}

/* A repeated long jump can reach a previous copy with rel8. Keep the
 * first jump intact, so a taken path never follows a chain of relays.
 * The ordinary folding pass can then turn Jcc/JMP into a single Jcc.
 * A conditional skip over a plain RET can branch to an earlier RET. */
static int
share_jumps(target_program_t *program)
{
	long serial = 0;
	for (size_t i = 0; i < program->count; ++i) {
		const output_t *e = &program->events[i];
		if (e->kind == output_internal_definition && same(e->text, "relay") &&
		    e->operands[0].value > serial) serial = e->operands[0].value;
	}
	for (size_t i = 0; i < program->count; ++i) {
		output_t *jump = &program->events[i];
		const operand_t *dst = jump->operands;
		if (disabled(program, jump)) continue;
		int code = condition(jump);
		size_t ret = 0;
		if (code >= 0) {
			ret = next(program, i);
			if (ret == program->count || !plain_return(&program->events[ret]) ||
			    disabled(program, &program->events[ret])) continue;
			size_t skip = next(program, ret);
			if (skip == program->count || !matches(jump, &program->events[skip])) continue;
		} else if (!is_instruction(jump, "jmp") || jump->short_branch ||
		    !((dst->kind == operand_branch && dst->text) ||
		    (dst->kind == operand_internal_label && !same(dst->text, "relay")))) continue;
		int distance = 2;
		for (size_t j = i; j-- > 0;) {
			output_t *prior = &program->events[j];
			int size = target_byte_bound(prior);
			if (size < 0 || (distance += size) > 128) break;
			if (disabled(program, prior)) continue;
			if (ret ? !plain_return(prior) : (!is_instruction(prior, "jmp") ||
			    prior->operands[0].kind != dst->kind || !same(prior->operands[0].text, dst->text) ||
			    prior->operands[1].value != jump->operands[1].value)) continue;
			/* NASM keeps a source label on the instruction line. Place
			 * the relay before that label so each has its own line. */
			size_t at = j;
			if (at && program->events[at-1].kind == output_label) --at;
			long id;
			if (at && program->events[at-1].kind == output_internal_definition &&
			    same(program->events[at-1].text, "relay")) {
				id = program->events[at-1].operands[0].value;
			} else {
				/* Append through the owning builder, then move the zero-byte
				 * definition in front of the earlier jump. */
				emitter_t out = target_builder(program);
				unsigned long line = program->source_line;
				program->source_line = prior->source_line;
				id = ++serial;
				emit(&out, output_internal_definition, "relay", value(operand_immediate, id), no_operand);
				program->source_line = line;
				if (program->failed) return 0;
				output_t label = program->events[program->count-1];
				memmove(program->events+at+1, program->events+at,
				    (program->count-1-at) * sizeof(label));
				program->events[at] = label;
				jump = &program->events[++i];
				if (ret) ++ret;
			}
			if (ret) {
				char *inverse = malloc(strlen(conditions[code ^ 1])+1);
				if (!inverse) return 0;
				free((void *)jump->text);
				jump->text = strcpy(inverse, conditions[code ^ 1]);
				clear_event(&program->events[ret]);
			}
			char *name = malloc(sizeof("relay"));
			if (!name) return 0;
			free((void *)jump->operands[0].text);
			jump->operands[0] = operand(operand_internal_label, strcpy(name, "relay"));
			jump->operands[1] = value(operand_immediate, id);
			jump->short_branch = 1;
			target_note(program, jump->source_line, ret ? "share-ret" : "share-jump",
			    1, 1, "same destination within rel8");
			break;
		}
	}
	return 1;
}

/* Opt-in only. A near call needs an extra writable stack word. Match
 * indivisible, register-only flag fixes and backend-marked balanced ES
 * saves. A label, layout directive or other entry splits the sequence. */
enum helper { no_helper, restore_ac, interrupt_only, increment_status, compare_status, test_status, helpers };

static int
reg_is(const operand_t *arg, const char *name)
{
	return arg->kind == operand_register && same(arg->text, name);
}

/* A backend can repeat a selector already loaded by the source. Never
 * cross an entry point or discard a memory read or symbolic expression. */
static void
duplicate_bytes(target_program_t *p)
{
	for (size_t i = 0; i < p->count; ++i) {
		output_t *a = &p->events[i];
		if (!is_instruction(a,"mov") || !byte_register(&a->operands[0])) continue;
		const operand_t *src = &a->operands[1];
		long n;
		if (src->kind == operand_immediate) n = src->value;
		else if (src->kind != operand_expression || !src->expression ||
		    src->expression->kind != expr_integer ||
		    !expr_eval(src->expression,NULL,NULL,-1,&n)) continue;
		size_t j = next(p,i);
		if (j == p->count || n < 0 || n > 255) continue;
		const output_t *b = &p->events[j];
		if (is_instruction(b,"mov") && reg_is(&b->operands[0],a->operands[0].text) &&
		    b->operands[1].kind == operand_immediate && b->operands[1].value == n) {
			target_note(p,a->source_line,"duplicate-byte",1,2,"next instruction loads the same byte");
			clear_event(a);
		}
	}
}

static int
size_disabled(const target_program_t *p, const output_t *event)
{
	return p->controls && p->controls[event->source_line].no_size;
}

static enum helper
helper_at(const target_program_t *p, size_t i, size_t at[4], long *vector)
{
	const output_t *a = &p->events[i];
	if (!is_instruction(a, "lahf") && !is_instruction(a, "push")) return no_helper;
	at[0] = i;
	at[1] = next(p, i);
	if (at[1] == p->count) return no_helper;
	at[2] = next(p, at[1]);
	if (at[2] == p->count) return no_helper;
	const output_t *b = &p->events[at[1]], *c = &p->events[at[2]];
	if (size_disabled(p,a) || size_disabled(p,b) || size_disabled(p,c)) return no_helper;
	if (is_instruction(a, "lahf")) {
		if (is_instruction(b, "xor") && reg_is(&b->operands[0], "ah") &&
		    b->operands[1].kind == operand_immediate && b->operands[1].value == 16 &&
		    is_instruction(c, "sahf")) return restore_ac;
		return no_helper;
	}
	if (!a->operands[0].save_only || !reg_is(&a->operands[0], "es") ||
	    !is_instruction(b, "int") || b->operands[0].kind != operand_interrupt ||
	    !is_instruction(c, "pop") || !reg_is(&c->operands[0], "es")) return no_helper;
	if (*vector < 0) *vector = b->operands[0].value;
	if (*vector != b->operands[0].value) return no_helper;
	at[3] = next(p, at[2]);
	if (at[3] < p->count && !size_disabled(p, &p->events[at[3]])) {
		const output_t *d = &p->events[at[3]];
		if (reg_is(&d->operands[0], "al")) {
			if (is_instruction(d, "inc")) return increment_status;
			if (is_instruction(d, "or") && reg_is(&d->operands[1], "al")) return test_status;
			long n;
			const operand_t *arg = &d->operands[1];
			if (is_instruction(d, "cmp") &&
			    ((arg->kind == operand_immediate && arg->value == 255) ||
			    (arg->kind == operand_expression && arg->expression &&
			    expr_eval(arg->expression, NULL, NULL, -1, &n) && n == 255))) return compare_status;
		}
	}
	return interrupt_only;
}

/* Factor MOV reg,constant / CALL routine into a shared entry that loads
 * the register and jumps to the original routine. The original return
 * address remains on top of the stack. A direct load must be from a
 * named object, never SP-relative or a location-dependent expression. */
typedef struct setup {
	output_t *load, *call;
} setup_t;

static int
compare_setup(const void *x, const void *y)
{
	const setup_t *a = x, *b = y;
	const operand_t *src = &a->load->operands[1], *other = &b->load->operands[1];
	int order = strcmp(a->call->operands[0].text, b->call->operands[0].text);
	if (!order) order = strcmp(a->load->operands[0].text, b->load->operands[0].text);
	if (!order) order = (int)src->kind - (int)other->kind;
	if (!order) order = strcmp(src->text, other->text);
	return order;
}

static int
fixed_argument(const expr_t *e)
{
	if (e->kind == expr_integer) return 1;
	if (e->kind == expr_symbol) return e->symbol_id && !e->is_equ;
	return e->kind == expr_binary && (e->op == expr_plus || e->op == expr_minus) &&
	    e->left->kind == expr_symbol && fixed_argument(e->left) && e->right->kind == expr_integer;
}

static size_t
collect_setups(target_program_t *p, setup_t *sites, int direct)
{
	size_t count = 0;
	for (size_t i = 1; i < p->count; ++i) {
		output_t *load = &p->events[i];
		if (direct && (load->kind == output_alignment || load->kind == output_origin)) return 0;
		const operand_t *dst = &load->operands[0], *src = &load->operands[1];
		if (!is_instruction(load, "mov") || !src->expression || !src->text ||
		    !(byte_register(dst) || reg_is(dst,"bx") || reg_is(dst,"cx") || reg_is(dst,"dx"))) continue;
		if (direct) {
			if (src->kind != operand_expression || !fixed_argument(src->expression)) continue;
		} else if (src->kind == operand_memory) {
			if (!reg_is(dst,"bx") || src->use_es || src->expression->kind != expr_symbol ||
			    !src->expression->symbol_id || src->expression->is_equ) continue;
		} else if (src->kind != operand_expression || src->expression->kind != expr_integer) continue;
		size_t j = next(p, i);
		if (j == p->count) continue;
		output_t *call = &p->events[j];
		if (!size_disabled(p,load) && !size_disabled(p,call) &&
		    is_instruction(call,"call") && call->operands[0].kind == operand_branch &&
		    call->operands[0].text) sites[count++] = (setup_t){load, call};
	}
	qsort(sites, count, sizeof(*sites), compare_setup);
	return count;
}

static int
redirect_setup(setup_t *site, const char *label, long id)
{
	char *name = malloc(strlen(label)+1);
	if (!name) return 0;
	clear_event(site->load);
	free((void *)site->call->operands[0].text);
	site->call->operands[0] = operand(operand_internal_label, strcpy(name,label));
	site->call->operands[1] = value(operand_immediate,id);
	return 1;
}

/* Insert one extra entry before an isolated routine. Ordinary callers
 * retain the original label. Only pure, location-independent arguments
 * can move across the stack write performed by the existing CALL. */
static int
share_arguments(target_program_t *p)
{
	if (p->compact || !p->count || p->events[0].kind != output_header) return 1;
	setup_t *sites = malloc(p->count * sizeof(*sites));
	if (!sites) return 0;
	size_t count = collect_setups(p, sites, 1);
	if (count < 2) { free(sites); return 1; }
	size_t *entry = calloc(p->count, sizeof(*entry));
	target_program_t extra = {0};
	emitter_t out = target_builder(&extra);
	if (!entry) goto failed;
	for (size_t i = 0, end; i < count; i = end) {
		end = i+1;
		while (end < count && !compare_setup(&sites[i], &sites[end])) ++end;
		if (end == i+1) continue;
		size_t j = 1;
		while (j < p->count && !matches(sites[i].call, &p->events[j])) ++j;
		if (j == p->count || entry[j] || size_disabled(p, &p->events[j])) continue;
		size_t before = j;
		while (before && (p->events[before-1].kind == output_comment ||
		    p->events[before-1].kind == output_line_end)) --before;
		if (!before || (!plain_return(&p->events[before-1]) &&
		    !is_instruction(&p->events[before-1], "jmp"))) continue;
		output_t *load = sites[i].load;
		int bytes = byte_register(&load->operands[0]) ? 2 : 3;
		extra.source_line = load->source_line;
		entry[j] = extra.count+1;
		emit(&out, output_internal_definition, "arg", value(operand_immediate,i), no_operand);
		emit(&out, output_line_end, NULL, no_operand, no_operand);
		emit(&out, output_line_end, NULL, no_operand, no_operand);
		if (extra.failed) goto failed;
		extra.events[extra.count-2] = *load;
		*load = (output_t){ .kind = output_line_end, .source_line = load->source_line };
		for (size_t k = i; k < end; ++k)
			if (!redirect_setup(&sites[k], "arg", i)) goto failed;
		target_note(p, extra.source_line, "share-argument", 1, (int)(end-i-1)*bytes,
		    "one fixed argument at a separate callee entry");
	}
	if (extra.count) {
		size_t total = p->count+extra.count, at = total;
		output_t *events = realloc(p->events, total*sizeof(*events));
		if (!events) goto failed;
		for (size_t j = p->count; j-- > 0;) {
			events[--at] = events[j];
			if (!entry[j]) continue;
			at -= 3;
			memcpy(events+at, extra.events+entry[j]-1, 3*sizeof(*events));
		}
		p->events = events;
		p->count = p->capacity = total;
	}
	free(extra.events);
	free(entry);
	free(sites);
	return 1;
failed:
	target_destroy(&extra);
	free(entry);
	free(sites);
	return 0;
}

static int
share_setups(target_program_t *p, target_program_t *prefix, long *gain)
{
	emitter_t out = target_builder(prefix);
	setup_t *sites = malloc(p->count * sizeof(*sites));
	if (!sites) return 0;
	size_t count = collect_setups(p, sites, 0);
	for (size_t i = 0, end; i < count; i = end) {
		end = i+1;
		while (end < count && !compare_setup(&sites[i], &sites[end])) ++end;
		output_t *load = sites[i].load;
		int bytes = load->operands[1].kind == operand_memory ? 4 : byte_register(&load->operands[0]) ? 2 : 3;
		long saving = (long)(end-i-1)*bytes - 3;
		if (saving <= 0) continue;
		*gain += saving;
		if (!prefix) continue; /* Price the groups before moving any loads. */
		emit(&out, output_internal_definition, "setup", value(operand_immediate,i), no_operand);
		/* Move the owned expression tree, preserving its original binding. */
		emit(&out, output_line_end, NULL, no_operand, no_operand);
		if (prefix->failed) goto failed;
		prefix->events[prefix->count-1] = *load;
		*load = (output_t){ .kind = output_line_end, .source_line = load->source_line };
		emit(&out, output_line_end, NULL, no_operand, no_operand);
		instruction(&out, "jmp", sites[i].call->operands[0], no_operand);
		emit(&out, output_line_end, NULL, no_operand, no_operand);
		if (prefix->failed) goto failed;
		for (size_t j = i; j < end; ++j)
			if (!redirect_setup(&sites[j], "setup", i)) goto failed;
	}
	free(sites);
	return 1;
failed:
	free(sites);
	return 0;
}

static int
outline(target_program_t *p)
{
	size_t counts[helpers] = {0}, at[4];
	long vector = -1;
	int emitted[helpers] = {0};
	if (!p->count || p->events[0].kind != output_header) return 1;
	for (size_t i = 1; i < p->count; ++i) {
		enum helper h = helper_at(p, i, at, &vector);
		if (h) ++counts[h];
	}
	/* A shared suffix costs two more bytes and saves two per site.
	 * Small groups can still share the plain interrupt body. */
	for (int h = increment_status; h < helpers; ++h) {
		if (counts[h] < 4) {
			counts[interrupt_only] += counts[h];
			counts[h] = 0;
		}
	}
	long gain = -3; /* Entry jump, conservatively near. */
	for (int h = restore_ac; h < helpers; ++h) {
		int bytes = h == restore_ac ? 5 : h == interrupt_only ? 4 : 6;
		long saving = (long)counts[h] * (bytes-3) - bytes - 1;
		if (saving <= 0) counts[h] = 0;
		else gain += saving;
	}
	if (gain <= 0) {
		long estimate = gain;
		if (!share_setups(p, NULL, &estimate)) return 0;
		if (estimate <= 0) return 1;
	}
	target_program_t prefix = {0};
	emitter_t out = target_builder(&prefix);
	instruction(&out, "jmp", operand(operand_internal_label,"body"), value(operand_immediate,0));
	emit(&out, output_line_end, NULL, no_operand, no_operand);
	for (size_t i = 1; i < p->count; ++i) {
		enum helper h = helper_at(p, i, at, &vector);
		if (h >= increment_status && !counts[h]) h = interrupt_only;
		if (!h || !counts[h]) continue;
		unsigned long line = p->events[i].source_line;
		int length = h >= increment_status ? 4 : 3;
		if (!emitted[h]) {
			emitted[h] = 1;
			emit(&out, output_internal_definition, "size", value(operand_immediate,h), no_operand);
			for (int j = 0; j < length; ++j) {
				const output_t *e = &p->events[at[j]];
				/* The only expression allowed is the proven byte constant. */
				instruction(&out, e->text, e->operands[0],
				    j == 3 && h == compare_status ? value(operand_immediate,255) : e->operands[1]);
				emit(&out, output_line_end, NULL, no_operand, no_operand);
			}
			instruction(&out, "ret", no_operand, no_operand);
			emit(&out, output_line_end, NULL, no_operand, no_operand);
		}
		char *op = malloc(sizeof("call")), *name = malloc(sizeof("size"));
		if (!op || !name) { free(op); free(name); goto failed; }
		for (int j = 0; j < length; ++j) clear_event(&p->events[at[j]]);
		p->events[i] = (output_t){ .kind = output_instruction, .source_line = line,
		    .text = strcpy(op,"call"), .operands = {
		    operand(operand_internal_label,strcpy(name,"size")), value(operand_immediate,h) } };
	}
	if (!share_setups(p, &prefix, &gain)) goto failed;
	emit(&out, output_internal_definition, "body", value(operand_immediate,0), no_operand);
	if (prefix.failed) goto failed;
	size_t total = p->count + prefix.count;
	output_t *events = realloc(p->events, total * sizeof(*events));
	if (!events) goto failed;
	memmove(events+1+prefix.count, events+1, (p->count-1)*sizeof(*events));
	memcpy(events+1, prefix.events, prefix.count*sizeof(*events));
	free(prefix.events);
	p->events = events;
	p->count = p->capacity = total;
	target_note(p, 0, "opt-size", 1, (int)gain, "shared helpers require one extra stack word");
	return 1;
failed:
	target_destroy(&prefix);
	return 0;
}

int
target_shrink(target_program_t *program)
{
	int changed;
	duplicate_bytes(program);
	coalesce_segment_saves(program);
	coalesce_flags(program);
	reuse_flag_image(program);
	defer_flag_restore(program);
	if (!share_arguments(program)) return 0;
	if (program->opt_size && !outline(program)) return 0;
	if (!counted_loops(program)) return 0;
	/* Each success removes a JMP or permanently marks a branch short. */
	do {
		changed = shorten_branches(program);
	} while (changed > 0);
	if (changed < 0 || !share_jumps(program)) return 0;
	do {
		changed = shorten_branches(program);
	} while (changed > 0);
	if (program->report) {
		for (size_t i = 0; i < program->count; ++i) {
			const output_t *event = &program->events[i];
			if (event->short_branch || (condition(event) < 0 && !is_instruction(event, "jmp"))) continue;
			const char *problem = disabled(program, event) ? "disabled by jump control" :
			    range_problem(program, i, event);
			if (problem) target_note(program, event->source_line, "short-jmp", 0, 0, problem);
		}
	}
	return changed == 0;
}
