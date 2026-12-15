#ifndef flags_h
#define flags_h

#include "control.h"
#include "flow.h"

typedef struct live_record {
	flow_node_t node;
	unsigned short use, kill, before, after;
} live_record_t;

enum {
	flag_carry = 1, flag_auxiliary = 2, flag_zero = 4,
	flag_sign = 8, flag_parity = 16, flag_all = 31
};

/* The low bits are the existing flag mask. Register pairs share their
 * component bits. SP, memory and native scratch registers are never dead
 * by this analysis. The caller owns the returned per-record array. */
enum {
	reg_a = 32, reg_b = 64, reg_c = 128, reg_d = 256,
	reg_e = 512, reg_h = 1024, reg_l = 2048,
	reg_bc = reg_b | reg_c, reg_de = reg_d | reg_e, reg_hl = reg_h | reg_l,
	live_all = flag_all | reg_a | reg_bc | reg_de | reg_hl
};
int live_plan(const source_program_t *, unsigned short **);
/* Also return owned entry masks if requested and mark copies already
 * satisfied on every incoming path in the caller's per-record array. */
int register_plan(const source_program_t *, unsigned short **after,
    unsigned short **entry, unsigned char *redundant);
/* Optional controls use 1-based ordinals. If supplied, trace has one
 * slot per record, in the same order as the live-after array. */
int register_analysis(const source_program_t *, unsigned short **after,
    unsigned short **entry, unsigned char *redundant, const control_t *, live_record_t *trace);
/* Only register copies may disappear. Memory accesses remain observable. */
int unused_copy(const statement_t *, unsigned live);

/* Return an owned array of live-after masks, indexed by original source
 * record. A clear bit proves that flag unobservable before replacement.
 * The source is borrowed and unchanged. In a bound direct graph a return
 * needs the union of all callers' flags. Indirect or exposed code entries,
 * unknown stacks and unbound sources retain all return flags.
 * Store-free direct calls with intact return
 * stacks use their own continuation through up to eight nested calls.
 * Recursion and unresolved paths retain the conservative plan.
 * On allocation failure, return zero and set output to NULL.
 * The caller releases the array with free(). No OS/emitter dependency. */
int flags_live_plan(const source_program_t *, unsigned char **);

#endif
