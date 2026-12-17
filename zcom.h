#ifndef zcom_h
#define zcom_h

/* A single @ in text marks a relocatable operand. Literal pair loads
 * acquire a label only when the reviewed map marks them as pointers. */
typedef struct zcom_instruction {
	char text[48];
	unsigned width, address;
	int literal, transfer, stop, word, store, indirect;
} zcom_instruction_t;

int zcom_decode(const unsigned char *, unsigned, unsigned, zcom_instruction_t *);

#endif
