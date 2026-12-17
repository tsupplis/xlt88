#ifndef control_h
#define control_h

/* Indexed by expanded record number, with slot zero for generated code.
 * An absent plan and an all-zero plan both select the ordinary translation. */
enum return_flags { return_auto, return_all, return_unused };

typedef struct control {
	enum return_flags returns;
	int no_short, blocks, list80, list86;
	int allow_sections, section, allow_size, no_size;
} control_t;

#endif
