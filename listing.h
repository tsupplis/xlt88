#ifndef listing_h
#define listing_h

#include "flags.h"
#include "symbols.h"
#include "target.h"

/* Configure a native translation before symbol binding. Only explicit
 * bracket directives are converted to comments. Caller frees the plan. */
int listing_controls(source_program_t *, control_t *, int directives, int raw,
    int *blocks, int *assembly, int *listing, FILE *diagnostics);
int listing_write(const source_program_t *, const symbol_table_t *,
    const target_program_t *, FILE *assembly, FILE *out);

#endif
