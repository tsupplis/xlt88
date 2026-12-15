#ifndef fcb_h
#define fcb_h

#include "symbols.h"
#include "osrecog.h"

typedef struct fcb_plan {
	/* One entry per source record; nonzero only after the selected FCB contract is checked. */
	unsigned char *calls;
	unsigned char *grow;
	unsigned slots; /* Separate native storage in reviewed sequential mode. */
} fcb_plan_t;

int fcb_analyze(const source_program_t *, const symbol_table_t *,
    const long *, fcb_plan_t *, FILE *);
/* Supply all candidate services as well as proven singletons when the
 * emitter can dispatch to more than one BDOS service at a call site. */
int fcb_analyze_sets(const source_program_t *, const symbol_table_t *,
    const long *, const os_values_t *, fcb_plan_t *, FILE *);
int fcb_sequential(const source_program_t *, const symbol_table_t *,
    const long *, const os_values_t *, fcb_plan_t *, FILE *);
void fcb_destroy(fcb_plan_t *);

#endif
