#ifndef z80emit_h
#define z80emit_h

#include "backend.h"
#include "dialect.h"

/* Emit private state once, before source storage. The instruction hook
 * returns zero for ordinary instructions handled by the 8080 translator. */
void z80_storage(const emitter_t *, int compact);
enum z80_helper { z80_inline, z80_add, z80_exx, z80_exaf, z80_helper_count };
enum z80_helper z80_helper_for(const statement_t *);
void z80_helpers(const emitter_t *, const unsigned counts[z80_helper_count]);
void z80_shared_call(const emitter_t *, enum z80_helper, operand_t);
int z80_emit(const emitter_t *, const statement_t *, unsigned long,
    operand_t (*)(const char *, int), operand_t, int, const backend_t *);

#endif
