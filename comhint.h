#ifndef comhint_h
#define comhint_h

/* Candidate discovery only: calls invalidate registers but assume balanced
 * caller stack storage. A recovered return target is a hint, not a port proof. */
typedef struct com_hint {
	int reg[8];
	int stack[16];
	unsigned depth;
} com_hint_t;

void com_hint_init(com_hint_t *);
int com_hint_step(com_hint_t *, const unsigned char *);
int com_hint_read(com_hint_t *, const unsigned char *, const unsigned char *, unsigned, unsigned);
/* Return a literal-derived access site in a proposed gap, or -1. */
int com_gap_use(const unsigned char *, const unsigned char *, const unsigned char *,
    unsigned end);
/* Only an unadjusted value can identify an exact entry or message.
 * The consuming instruction is returned for discovery diagnostics. */
enum com_use { com_none, com_address, com_jump, com_message, com_memory };
int com_ptr_used(const unsigned char *, const unsigned char *, const unsigned char *,
    unsigned end, unsigned site, unsigned *consumer);
int com_word_used(const unsigned char *, const unsigned char *, const unsigned char *,
    unsigned end, unsigned site, unsigned *consumer);
unsigned com_scan_end(const unsigned char *, const unsigned char *, const unsigned char *,
    unsigned end, unsigned site);

#endif
