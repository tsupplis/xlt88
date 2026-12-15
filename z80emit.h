#ifndef z80emit_h
#define z80emit_h

#include "backend.h"
#include "dialect.h"

/* Emit private state once, before source storage. The instruction hook
 * returns zero for ordinary instructions handled by the 8080 translator. */
void z80_storage(const emitter_t *, int compact);
int z80_emit(const emitter_t *, const statement_t *, unsigned long,
    operand_t (*)(const char *, int), operand_t, int, const backend_t *);

#endif
