#ifndef sccz80_h
#define sccz80_h

#include <stdio.h>

typedef struct sccz80 {
	unsigned stack, tail, modes, restore, resume, gateway;
	unsigned pointers[3];
} sccz80_t;

/* Arrays are indexed by original CP/M address. Match only decoded code. */
int sccz80_match(sccz80_t *, const unsigned char *bytes, const unsigned char *width,
    const unsigned char *kind, unsigned start, unsigned end);
/* Candidate entry or short routine between decoded blocks. The caller
 * independently decodes widths before committing a classification. */
int sccz80_prefix(const unsigned char *, const unsigned char *, const unsigned char *,
    unsigned first, unsigned next, unsigned end);
unsigned sccz80_replace(FILE *, unsigned pc, const sccz80_t *);
void sccz80_finish(FILE *);

#endif
