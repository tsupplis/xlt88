#ifndef comread_h
#define comread_h

#include "dialect.h"

/* Borrow both binary and annotation streams. The result owns ordinary source
 * records and feeds the same symbol/lowering pipeline as assembly readers. */
int com_read(FILE *, FILE *, source_program_t *, FILE *);

/* Conservative discovery for review, never a declaration of port correctness.
 * Write a draft map and return normalized source with local TODO comments. */
int com_analyze(FILE *, FILE *, source_program_t *, FILE *);

/* Supply exactly one of a reviewed map or a draft map stream. */
int zcom_read(FILE *, FILE *, FILE *, source_program_t *, FILE *);

/* Explicit console adaptation of a reviewed SCCZ80 image. */
int sccz80_read(FILE *, FILE *, source_program_t *, FILE *);

#endif
