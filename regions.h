#ifndef regions_h
#define regions_h

#include "symbols.h"
#include "target.h"

typedef struct compact_site {
	unsigned long message; /* Shared private label for CALL and first DB. */
	int exchange, dispatch;
	long service;
} compact_site_t;

/* Owns an emission order of original record indices. Source IDs and addresses
 * are unchanged. Fixed regions may be sorted, never relocated or overlaid. */
typedef struct region_plan {
	size_t *order;
	size_t count;
	int reordered;
	size_t code_count; /* Compact layout switches to data at this position. */
	compact_site_t *sites; /* Indexed by source record, compact only. */
} region_plan_t;

int regions_build(const source_program_t *, const symbol_table_t *, region_plan_t *, FILE *);
int compact_regions(const source_program_t *, const symbol_table_t *, region_plan_t *, FILE *);
int compact_transfers(const source_program_t *, const symbol_table_t *,
    const unsigned char *, compact_site_t *, FILE *);
int compact_fits(const source_program_t *, const symbol_table_t *, const target_program_t *, long, FILE *);
void regions_destroy(region_plan_t *);

#endif
