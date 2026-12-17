#ifndef backend_h
#define backend_h

#include "emitter.h"

/* A native far result is emitted, but its source consumers need a port review. */
typedef enum bdos_result {
	bdos_unsupported = 0,
	bdos_lowered = 1,
	bdos_far_result = 2,
	bdos_buffered_result = 3,
	bdos_name_result = 4,
	bdos_single_user = 5,
	bdos_space_result = 6
} bdos_result_t;

/* Hooks borrow the output builder. They emit typed events, not assembly text. */
typedef int (*bdos_emit_t)(const emitter_t *, long function, unsigned long site);

typedef struct backend {
	const char *name;
	/* Return a bdos_result_t; far results require a caller diagnostic. */
	bdos_emit_t bdos;
	void (*exit_program)(const emitter_t *);
	/* If present, emit segment selection immediately before the CPU layer
	 * emits MOV SP; no intervening instructions may be inserted. */
	void (*stack_segment)(const emitter_t *);
	/* Invoked only for a validated CP/M FCB lowering plan. */
	int (*file_call)(const emitter_t *, long function, unsigned long site);
	/* Optional native fallback: selector is already in the target register.
	 * No source-contract adaptation or segment preservation is implied. */
	void (*native_bdos)(const emitter_t *);
	/* Optional common lowering for a complete candidate set. With NULL out,
	 * only test eligibility; otherwise emit the same body for every selector.
	 * The caller retains guards/fallback. Eligible services must ignore
	 * incoming arithmetic flags. The hook must preserve the selector
	 * and provide the same results/diagnostics as each individual lowering. */
	int (*shared_bdos)(const emitter_t *, const unsigned char *, size_t count);
	/* True for selectors returning an address in ES:BX through a direct call. */
	int (*far_result)(long);
	/* Optional per-program support. Emit shared code/data after the header
	 * and return the service emitter for this translation only. */
	bdos_emit_t (*prepare)(const emitter_t *, const unsigned char used[256]);
	/* Base-page word used as the upper memory bound. Zero disables it. */
	long memory_limit;
	/* Optional separate native state for reviewed sequential programs.
	 * Slots are one-based and belong to this translation only. */
	void (*prepare_sequential)(const emitter_t *, unsigned slots);
	int (*sequential_call)(const emitter_t *, long, unsigned long site, unsigned slot);
	/* Maximum supported bytes per compact group. Zero disables this model. */
	long compact_limit;
	/* Return nonzero when a service needs a private DS buffer. Emit the
	 * code at the call and its storage once per site at the start of DS. */
	int (*split_service)(const emitter_t *, long function, unsigned long site, int data);
} backend_t;

/* Select the reviewed DOS 1.x allocation adapter on a caller-owned copy. */
void msdos_enable_fat12(backend_t *);
extern const backend_t msdos_backend;
extern const backend_t msdos_sequential_backend;
extern const backend_t cpm86_backend;

#endif
