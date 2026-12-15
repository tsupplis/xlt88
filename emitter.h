#ifndef emitter_h
#define emitter_h

#include <stdio.h>
#include "expr.h"

typedef enum operand_kind {
	operand_register, operand_interrupt, operand_immediate, operand_expression, operand_memory, operand_byte_memory, operand_branch, operand_internal_label
} operand_kind_t;

typedef struct operand {
	operand_kind_t kind;
	const char *text;
	long value; /* Signed displacement for register-indirect memory. */
	expr_resolve_t resolve;
	void *symbols;
	expr_t *expression;
	unsigned long source_line;
	int use_es; /* Register-indirect memory through ES. */
	int save_only; /* PUSH preserves the register for a matching POP.
	                * The enclosed service does not read its entry value. */
	int loop_counter; /* DEC CX supplies only the following JNZ. */
} operand_t;

/* output_alignment takes the boundary and an optional fill byte (default zero). */
typedef enum output_kind {
	output_header, output_instruction, output_label, output_internal_definition, output_equate, output_data_bytes,
	output_data_words, output_reserve_bytes, output_alignment, output_origin, output_comment, output_line_end, output_error_comment,
	output_data_segment
} output_kind_t;

typedef struct output {
	output_kind_t kind;
	const char *text;
	operand_t operands[2];
	int short_branch; /* Proven rel8 range; never inferred by an emitter. */
	unsigned long source_line; /* Expanded source record, zero for synthetic setup. */
} output_t;

/* Events and their strings are borrowed for the duration of the callback. */
typedef struct emitter {
	void *context;
	void (*write)(void *context, const output_t *);
} emitter_t;

void emit(const emitter_t *, output_kind_t, const char *, operand_t,
    operand_t);
void instruction(const emitter_t *, const char *, operand_t, operand_t);

#define no_operand ((operand_t){0})
#define operand(type, name) ((operand_t){.kind = type, .text = name})
#define value(type, number) ((operand_t){.kind = type, .value = number})

extern const emitter_t nasm_emitter;

#endif
