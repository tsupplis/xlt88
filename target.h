#ifndef target_h
#define target_h

#include "emitter.h"
#include "control.h"

/* An owned target program can be rendered repeatedly after lowering ends. */
typedef struct target_program {
	output_t *events;
	size_t count;
	size_t capacity;
	int failed;
	const char *error;
	unsigned long error_line;
	unsigned long source_line;
	/* Optional borrowed observer. Negative estimates mean unknown size. */
	void *report_context;
	void (*report)(void *, unsigned long, const char *, int, int, const char *);
	int opt_size; /* Permit near helpers using one additional stack word. */
	int compact; /* Requested separate code/data layout. Zero retains flat output. */
	/* Borrowed optional per-record inputs and analysis output. */
	const control_t *controls;
	struct live_record *trace;
	/* Optional render offsets, one per event plus the end of the body.
	 * Measured before legacy CRLF conversion. */
	long *offsets;
} target_program_t;

void target_note(const target_program_t *, unsigned long, const char *, int, int, const char *);
emitter_t target_builder(target_program_t *);
int target_shrink(target_program_t *);
/* Upper and lower encoded sizes. Negative if layout-dependent. */
int target_byte_bound(const output_t *);
int target_byte_minimum(const output_t *);
int target_write(const target_program_t *, const emitter_t *);
int target_render(const target_program_t *, const emitter_t *, FILE *);
void target_destroy(target_program_t *);

#endif
