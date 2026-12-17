#ifndef rel_h
#define rel_h
#include <stdio.h>

/* Link ordered LINK-80 modules at 0100h. Streams are borrowed.
 * Write the image only after all definitions and relocations resolve. */
int rel_link(FILE *const *, size_t, FILE *, FILE *);
/* Nonzero library flags select members for outstanding externals in
 * one forward pass. A NULL flag array means all inputs are explicit. */
int rel_link_search(FILE *const *, const unsigned char *, size_t, FILE *, FILE *);
#endif
