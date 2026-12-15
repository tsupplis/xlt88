#ifndef flags_h
#define flags_h

#include "dialect.h"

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
