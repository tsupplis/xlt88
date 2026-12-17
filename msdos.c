/* Native DOS 1.0 lowering through the shared target builder interface. */
#include "backend.h"
#include "fcbapi.h"
#include "reset.h"
#include "conbuf.h"

static void user_area(const emitter_t *, unsigned long);
static void free_space(const emitter_t *, unsigned long);
static void file_int(const emitter_t *, long);

static void
exit_program(const emitter_t *out)
{
	/* DOS 1.0 loads a COM file with CS pointing to its PSP. */
	instruction(out, "int", value(operand_interrupt, 0x20), no_operand);
	emit(out, output_comment, "terminate DOS COM program", no_operand, no_operand);
}

static int
bdos(const emitter_t *out, long function, unsigned long site)
{
	int returns_byte = 0;
	(void)site;
	const char *service;
	if (function == 13) { reset_disks(out, file_int, 1, site); return 1; }
	if (function == 10) { dos_console_buffer(out, site); return bdos_buffered_result; }

	switch (function) {
	case 1:
		returns_byte = 1;
		service = "DOS console input with echo";
		break;
	case 2:
		service = "DOS console output, character in DL";
		break;
	case 3:
		returns_byte = 1;
		service = "native reader/auxiliary input";
		break;
	case 4:
		service = "native auxiliary output, character in DL";
		break;
	case 5:
		service = "native list output, character in DL";
		break;
	case 9:
		service = "DOS print dollar-terminated string at DS:DX";
		break;
	case 6:
		returns_byte = 1;
		service = "DOS direct console I/O";
		break;
	case 11:
		returns_byte = 1;
		service = "DOS console input status";
		break;
	case 12:
		/* Report the CP/M interface targeted by the program. DOS 0Ch
		 * would flush console input instead of returning a version. */
		instruction(out, "mov", operand(operand_register, "bx"), value(operand_immediate, 0x22));
		emit(out, output_comment, "CP/M 2.2 interface version", no_operand, no_operand);
		emit(out, output_line_end, NULL, no_operand, no_operand);
		instruction(out, "mov", operand(operand_register, "ch"), operand(operand_register, "bh"));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		instruction(out, "mov", operand(operand_register, "al"), operand(operand_register, "bl"));
		return 1;
	case 14:
		/* CP/M 2.2 defines no result for select disk. DOS returns its
		 * drive count in AL; it is not a CP/M success/error status. */
		service = "DOS select default drive, zero-based drive in DL";
		break;
	case 19:
		returns_byte = 1;
		service = "DOS delete, CP/M name fields at DS:DX";
		break;
	case 23:
		returns_byte = 1;
		service = "DOS rename, old name at +1 and new name at +17";
		break;
	case 32:
		user_area(out, site);
		return bdos_single_user;
	case 25:
		returns_byte = 1;
		service = "DOS get current drive";
		break;
	case 26:
		service = "DOS set DTA from DS:DX";
		break;
	case 46:
		free_space(out, site);
		return bdos_space_result;
	default:
		return 0;
	}
	instruction(out, "mov", operand(operand_register, "ah"), value(operand_immediate, function));
	emit(out, output_comment, service, no_operand, no_operand);
	emit(out, output_line_end, NULL, no_operand, no_operand);
	instruction(out, "int", value(operand_interrupt, 0x21), no_operand);
	if (returns_byte) {
		emit(out, output_line_end, NULL, no_operand, no_operand);
		instruction(out, "mov", operand(operand_register, "bl"), operand(operand_register, "al"));
		emit(out, output_comment, "BDOS byte result in A and L", no_operand, no_operand);
	}
	return 1;
}

static void
file_int(const emitter_t *out, long function)
{
	instruction(out, "mov", operand(operand_register, "ah"), value(operand_immediate, function));
	emit(out, output_line_end, NULL, no_operand, no_operand);
	instruction(out, "int", value(operand_interrupt, 0x21), no_operand);
	emit(out, output_line_end, NULL, no_operand, no_operand);
}

static void
file_branch(const emitter_t *out, const char *op, const char *prefix, unsigned long site)
{
	instruction(out, op, operand(operand_internal_label, prefix), value(operand_immediate, site));
	emit(out, output_line_end, NULL, no_operand, no_operand);
}

static void
file_label(const emitter_t *out, const char *prefix, unsigned long site)
{
	emit(out, output_internal_definition, prefix, value(operand_immediate, site), no_operand);
}

static int
file_call(const emitter_t *out, long function, unsigned long site)
{
	if (!fcb_function(function)) return 0;
	emit(out, output_comment, "statically translated CP/M FCB with opaque metadata", no_operand, no_operand);
	emit(out, output_line_end, NULL, no_operand, no_operand);
	if (function == 22) {
		/* Never silently replace an existing file with DOS create. The
		 * audited source cannot inspect metadata modified by this probe. */
		file_int(out, 15);
		instruction(out, "cmp", operand(operand_register, "al"), value(operand_immediate, 255));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		file_branch(out, "je", "make", site);
		file_int(out, 16);
		instruction(out, "mov", operand(operand_register, "al"), value(operand_immediate, 255));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		file_branch(out, "jmp", "fileret", site);
		file_label(out, "make", site);
	}
	if (function == 35) {
		/* CP/M size is always in 128-byte records, including unopened FCBs.
		 * Clear R0..R2 first: CP/M leaves a zero count for a missing file,
		 * whereas DOS reports failure without defining those bytes. */
		instruction(out, "mov", operand(operand_register, "si"), operand(operand_register, "dx"));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		instruction(out, "mov", operand(operand_register, "ax"), value(operand_immediate, 128));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		instruction(out, "add", operand(operand_register, "si"), value(operand_immediate, 14));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		instruction(out, "mov", operand(operand_memory, "si"), operand(operand_register, "ax"));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		instruction(out, "xor", operand(operand_register, "ax"), operand(operand_register, "ax"));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		instruction(out, "add", operand(operand_register, "si"), value(operand_immediate, 19));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		instruction(out, "mov", operand(operand_memory, "si"), operand(operand_register, "ax"));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		instruction(out, "add", operand(operand_register, "si"), value(operand_immediate, 2));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		instruction(out, "mov", operand(operand_byte_memory, "si"), operand(operand_register, "al"));
		emit(out, output_line_end, NULL, no_operand, no_operand);
	}
	if (function == 40) file_branch(out, "call", "zwrite", 0);
	else file_int(out, function);
	if (function == 34 || function == 40) {
		/* DOS combines allocation failures into status 1. CP/M random
		 * write uses 2 for allocation failure (sequential write uses 1).
		 * DOS cannot distinguish the CP/M directory-full status 5. */
		instruction(out, "cmp", operand(operand_register, "al"), value(operand_immediate, 1));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		file_branch(out, "jne", "fileret", site);
		instruction(out, "mov", operand(operand_register, "al"), value(operand_immediate, 2));
		emit(out, output_line_end, NULL, no_operand, no_operand);
	}
	/* Both DOS read operations zero-pad a partial final record but return
	 * 3. CP/M counts that padded record as a successful 128-byte read.
	 * Random positioning stays in the audited native FCB: function 36
	 * derives it from the native sequential fields, never source offsets. */
	if (function == 20 || function == 33) {
		instruction(out, "cmp", operand(operand_register, "al"), value(operand_immediate, 3));
		emit(out, output_line_end, NULL, no_operand, no_operand);
		file_branch(out, "jne", "fileret", site);
		instruction(out, "mov", operand(operand_register, "al"), value(operand_immediate, 0));
		emit(out, output_line_end, NULL, no_operand, no_operand);
	}
	file_label(out, "fileret", site);
	/* Set random record has no byte-result contract. */
	if (function == 36) return 1;
	instruction(out, "mov", operand(operand_register, "bl"), operand(operand_register, "al"));
	return 1;
}

/* DOS 1 has no get-DTA service. Programs using search keep a private
 * DMA offset, status, native search FCB and DTA. The caller may change
 * DMA or reuse the original pattern between Search First and Search Next. */
enum { find_fcb = 3, find_dta = find_fcb + 36 };

static const char *
literal_name(void *context, const char *name, int *is_equ, size_t *id)
{
	(void)context;
	*is_equ = 0;
	*id = 0;
	return name;
}

static void
step(const emitter_t *out, const char *op, operand_t a, operand_t b)
{
	instruction(out, op, a, b);
	emit(out, output_line_end, NULL, no_operand, no_operand);
}

#define reg(name) operand(operand_register, name)
#define mem(name) operand(operand_memory, name)
#define imm(n) value(operand_immediate, n)

/* BDOS 46 writes a 24-bit count of free 128-byte records at the current
 * DMA. Check the DOS version and range before touching the caller's DTA.
 * The cluster product must fit one word before multiplying by free clusters. */
static void
free_space(const emitter_t *out, unsigned long site)
{
	step(out, "push", reg("es"), no_operand);
	step(out, "push", reg("dx"), no_operand);
	step(out, "xor", reg("al"), reg("al"));
	file_int(out, 0x30);
	step(out, "pop", reg("dx"), no_operand);
	step(out, "cmp", reg("al"), imm(2));
	file_branch(out, "jb", "nofree", site);
	step(out, "cmp", reg("dl"), imm(16));
	file_branch(out, "jae", "nofree", site);
	step(out, "inc", reg("dl"), no_operand);
	file_int(out, 0x36);
	step(out, "cmp", reg("ax"), imm(65535));
	file_branch(out, "je", "nofree", site);
	step(out, "test", reg("cx"), imm(127));
	file_branch(out, "jnz", "nofree", site);
	step(out, "mov", reg("si"), reg("cx"));
	step(out, "mov", reg("cl"), imm(7));
	step(out, "shr", reg("si"), reg("cl"));
	step(out, "mul", reg("si"), no_operand);
	file_branch(out, "jc", "nofree", site);
	step(out, "or", reg("ax"), reg("ax"));
	file_branch(out, "jz", "nofree", site);
	step(out, "mul", reg("bx"), no_operand);
	step(out, "or", reg("dh"), reg("dh"));
	file_branch(out, "jnz", "nofree", site);
	step(out, "push", reg("ax"), no_operand);
	step(out, "push", reg("dx"), no_operand);
	file_int(out, 0x2f);
	step(out, "pop", reg("dx"), no_operand);
	step(out, "pop", reg("ax"), no_operand);
	step(out, "push", reg("ds"), no_operand);
	step(out, "push", reg("es"), no_operand);
	step(out, "pop", reg("ds"), no_operand);
	step(out, "mov", mem("bx"), reg("ax"));
	step(out, "add", reg("bx"), imm(2));
	step(out, "mov", mem("bx"), reg("dl"));
	step(out, "pop", reg("ds"), no_operand);
	step(out, "xor", reg("bx"), reg("bx"));
	file_branch(out, "jmp", "freeret", site);
	file_label(out, "nofree", site);
	step(out, "mov", reg("bx"), imm(0x1ff));
	file_label(out, "freeret", site);
	step(out, "pop", reg("es"), no_operand);
	step(out, "mov", reg("ch"), reg("bh"));
	instruction(out, "mov", reg("al"), reg("bl"));
}

/* A DOS drive has one visible namespace. Never let a request to
 * switch to another user continue with the original user's files. */
static void
user_area(const emitter_t *out, unsigned long site)
{
	operand_t message = { .kind = operand_expression, .text = "'DOS supports only user 0$'", .resolve = literal_name };
	step(out, "cmp", reg("dl"), imm(255));
	file_branch(out, "je", "userzero", site);
	step(out, "or", reg("dl"), reg("dl"));
	file_branch(out, "jz", "userzero", site);
	file_branch(out, "call", "usererr", site);
	emit(out, output_data_bytes, NULL, message, no_operand);
	emit(out, output_line_end, NULL, no_operand, no_operand);
	file_label(out, "usererr", site);
	step(out, "pop", reg("dx"), no_operand);
	file_int(out, 9);
	exit_program(out);
	emit(out, output_line_end, NULL, no_operand, no_operand);
	file_label(out, "userzero", site);
	step(out, "xor", reg("al"), reg("al"));
	instruction(out, "mov", reg("bl"), reg("al"));
}

static void
copy_bytes(const emitter_t *out, const char *label, int length, int clear)
{
	step(out, "mov", reg("cx"), imm(length));
	if (clear) step(out, "xor", reg("al"), reg("al"));
	file_label(out, label, 0);
	if (!clear) {
		step(out, "mov", reg("al"), mem("si"));
		step(out, "and", reg("al"), imm(127));
		step(out, "inc", reg("si"), no_operand);
	}
	step(out, "mov", mem("di"), reg("al"));
	step(out, "inc", reg("di"), no_operand);
	step(out, "dec", reg("cx"), no_operand);
	file_branch(out, "jnz", label, 0);
}

/* Private DOS FCBs live before the translated image, never in the
 * application's FCBs or its free space after the last source object.
 * The CALL/POP idiom also works with relocatable assembler output. */
static void
prepare_sequential(const emitter_t *out, unsigned slots)
{
	char size[16];
	snprintf(size, sizeof(size), "%u", 36 * slots);
	operand_t space = { .kind = operand_expression, .text = size, .resolve = literal_name };
	file_branch(out, "jmp", "seqend", 0);
	file_label(out, "seqbase", 0);
	file_branch(out, "call", "seqdata", 0);
	emit(out, output_reserve_bytes, NULL, space, no_operand);
	emit(out, output_line_end, NULL, no_operand, no_operand);
	file_label(out, "seqdata", 0);
	step(out, "pop", reg("di"), no_operand);
	step(out, "ret", no_operand, no_operand);

	/* OPEN and MAKE reset S2 in the caller's FCB, where seqpos reads
	 * it. A size query enters at seqname to preserve the open position. */
	file_label(out, "seqopen", 0);
	step(out, "mov", reg("si"), reg("dx"));
	step(out, "add", reg("si"), imm(14));
	step(out, "mov", operand(operand_byte_memory, "si"), imm(0));

	/* DX addresses the CP/M object and DI the native one. A reused
	 * filename must never inherit an old DOS handle or record size. */
	file_label(out, "seqname", 0);
	step(out, "mov", reg("si"), reg("dx"));
	copy_bytes(out, "seqcopy", 12, 0);
	copy_bytes(out, "seqzero", 24, 1);
	step(out, "sub", reg("di"), imm(36));
	step(out, "ret", no_operand, no_operand);

	/* EX and S2 encode a 16 KiB extent, DOS uses a word block index.
	 * Import the caller's position on every read/write, including rewinds. */
	file_label(out, "seqpos", 0);
	step(out, "mov", reg("si"), reg("dx"));
	step(out, "add", reg("si"), imm(14));
	step(out, "mov", reg("al"), mem("si"));
	step(out, "and", reg("ax"), imm(63));
	step(out, "mov", reg("cl"), imm(5));
	step(out, "shl", reg("ax"), reg("cl"));
	step(out, "sub", reg("si"), imm(2));
	step(out, "mov", reg("cl"), mem("si"));
	step(out, "and", reg("cl"), imm(31));
	step(out, "or", reg("al"), reg("cl"));
	step(out, "add", reg("di"), imm(12));
	step(out, "mov", mem("di"), reg("ax"));
	step(out, "add", reg("si"), imm(20));
	step(out, "add", reg("di"), imm(20));
	step(out, "mov", reg("al"), mem("si"));
	step(out, "mov", mem("di"), reg("al"));
	step(out, "sub", reg("di"), imm(32));
	step(out, "ret", no_operand, no_operand);

	/* Advance only on a successful record (including a padded DOS read).
	 * Leave failed reads at their old CR. */
	file_label(out, "seqnext", 0);
	step(out, "or", reg("al"), reg("al"));
	file_branch(out, "jnz", "seqret", 0);
	step(out, "mov", reg("si"), reg("dx"));
	step(out, "add", reg("si"), imm(32));
	step(out, "mov", reg("ah"), mem("si"));
	step(out, "inc", reg("ah"), no_operand);
	step(out, "and", reg("ah"), imm(127));
	step(out, "mov", mem("si"), reg("ah"));
	file_branch(out, "jnz", "seqret", 0);
	step(out, "sub", reg("si"), imm(20));
	step(out, "mov", reg("ah"), mem("si"));
	step(out, "inc", reg("ah"), no_operand);
	step(out, "and", reg("ah"), imm(31));
	step(out, "mov", mem("si"), reg("ah"));
	file_branch(out, "jnz", "seqret", 0);
	step(out, "add", reg("si"), imm(2));
	step(out, "mov", reg("ah"), mem("si"));
	step(out, "mov", reg("cl"), reg("ah"));
	step(out, "and", reg("cl"), imm(192));
	step(out, "inc", reg("ah"), no_operand);
	step(out, "and", reg("ah"), imm(63));
	step(out, "or", reg("ah"), reg("cl"));
	step(out, "mov", mem("si"), reg("ah"));
	file_label(out, "seqret", 0);
	step(out, "ret", no_operand, no_operand);
	file_label(out, "seqend", 0);
}

static int
sequential_call(const emitter_t *out, long function, unsigned long site, unsigned slot)
{
	int transfer = function == 20 || function == 21;
	if (!slot || (!transfer && function != 15 && function != 16 && function != 22 && function != 35)) return 0;
	step(out, "push", reg("cx"), no_operand);
	step(out, "push", reg("dx"), no_operand);
	file_branch(out, "call", "seqbase", 0);
	if (slot > 1) step(out, "add", reg("di"), imm(36 * (slot - 1)));
	if (function == 15 || function == 22) file_branch(out, "call", "seqopen", 0);
	if (function == 35) file_branch(out, "call", "seqname", 0);
	if (transfer) file_branch(out, "call", "seqpos", 0);
	step(out, "mov", reg("dx"), reg("di"));
	file_call(out, function, site);
	emit(out, output_line_end, NULL, no_operand, no_operand);
	if (function == 35) step(out, "mov", reg("si"), reg("dx"));
	step(out, "pop", reg("dx"), no_operand);
	if (function == 35) {
		/* Return only R0..R2. Neither FCB's current position changes. */
		step(out, "mov", reg("di"), reg("dx"));
		step(out, "add", reg("si"), imm(33));
		step(out, "add", reg("di"), imm(33));
		step(out, "mov", reg("cx"), mem("si"));
		step(out, "mov", mem("di"), reg("cx"));
		step(out, "add", reg("si"), imm(2));
		step(out, "add", reg("di"), imm(2));
		step(out, "mov", reg("cl"), mem("si"));
		step(out, "mov", mem("di"), reg("cl"));
	}
	if (transfer) file_branch(out, "call", "seqnext", 0);
	instruction(out, "pop", reg("cx"), no_operand);
	return bdos_lowered;
}

static int
search_bdos(const emitter_t *out, long function, unsigned long site)
{
	if (function == 17 || function == 18) {
		file_branch(out, "call", "find", 0);
		return bdos_name_result;
	}
	if (function == 26 || function == 13) {
		file_branch(out, "call", "findbase", 0);
		if (function == 26) step(out, "mov", mem("si"), reg("dx"));
		else {
			step(out, "mov", reg("ax"), imm(128));
			step(out, "mov", mem("si"), reg("ax"));
			step(out, "add", reg("si"), imm(2));
			step(out, "mov", operand(operand_byte_memory, "si"), imm(255));
		}
	}
	return bdos(out, function, site);
}

/* DOS AH=28h is block write. Use AH=22h for each missing 128-byte
 * record, then write the requested record from the application's DTA.
 * DI holds the native FCB and BX the original random record. */
static void
prepare_zero_write(const emitter_t *out, int offset)
{
	operand_t record = mem("di"), low = mem("di"), high = mem("di");
	operand_t top = operand(operand_byte_memory, "di");
	record.value = 33;
	top.value = 35;
	low.value = 16;
	high.value = 18;
	file_label(out, "zwrite", 0);
	step(out, "push", reg("cx"), no_operand);
	step(out, "mov", reg("di"), reg("dx"));
	/* CP/M 2.2 random I/O addresses records 0..65535. */
	step(out, "mov", reg("al"), imm(6));
	step(out, "cmp", top, imm(0));
	file_branch(out, "jne", "zdone", 0);
	step(out, "mov", reg("bx"), record);
	step(out, "mov", reg("ax"), low);
	step(out, "mov", reg("dx"), high);
	step(out, "add", reg("ax"), imm(127));
	step(out, "adc", reg("dx"), imm(0));
	file_branch(out, "jc", "zactual", 0);
	step(out, "mov", reg("cl"), imm(7));
	file_label(out, "zsize", 0);
	step(out, "shr", reg("dx"), imm(1));
	step(out, "rcr", reg("ax"), imm(1));
	step(out, "dec", reg("cl"), no_operand);
	file_branch(out, "jnz", "zsize", 0);
	step(out, "or", reg("dx"), reg("dx"));
	file_branch(out, "jnz", "zactual", 0);
	step(out, "cmp", reg("ax"), reg("bx"));
	file_branch(out, "jae", "zactual", 0);
	step(out, "mov", record, reg("ax"));
	step(out, "push", reg("di"), no_operand);
	file_branch(out, "call", "findbase", 0);
	step(out, "add", reg("si"), imm(offset));
	step(out, "mov", reg("di"), reg("si"));
	copy_bytes(out, "zclear", 128, 1);
	step(out, "mov", reg("dx"), reg("si"));
	file_int(out, 26);
	step(out, "pop", reg("di"), no_operand);
	file_label(out, "zloop", 0);
	step(out, "mov", reg("dx"), reg("di"));
	file_int(out, 34);
	step(out, "or", reg("al"), reg("al"));
	file_branch(out, "jnz", "zrestore", 0);
	step(out, "mov", reg("cx"), record);
	step(out, "inc", reg("cx"), no_operand);
	step(out, "mov", record, reg("cx"));
	step(out, "cmp", reg("cx"), reg("bx"));
	file_branch(out, "jb", "zloop", 0);
	file_label(out, "zrestore", 0);
	step(out, "mov", record, reg("bx"));
	step(out, "push", reg("ax"), no_operand);
	file_branch(out, "call", "findbase", 0);
	step(out, "mov", reg("dx"), mem("si"));
	file_int(out, 26);
	step(out, "pop", reg("ax"), no_operand);
	step(out, "or", reg("al"), reg("al"));
	file_branch(out, "jnz", "zdone", 0);
	file_label(out, "zactual", 0);
	step(out, "mov", reg("dx"), reg("di"));
	file_int(out, 34);
	file_label(out, "zdone", 0);
	step(out, "mov", reg("dx"), reg("di"));
	step(out, "pop", reg("cx"), no_operand);
	step(out, "ret", no_operand, no_operand);
}

static bdos_emit_t
prepare(const emitter_t *out, const unsigned char used[256])
{
	int search = used[17] || used[18];
	if (!search && !used[40]) return bdos;
	char bytes[16];
	int extra = search ? find_dta + 128 - 3 : 0;
	snprintf(bytes, sizeof(bytes), "%d", extra + (used[40] ? 128 : 0));
	operand_t initial = { .kind = operand_expression, .text = "128,0,255", .resolve = literal_name };
	operand_t space = { .kind = operand_expression, .text = bytes, .resolve = literal_name };
	file_branch(out, "jmp", "findend", 0);
	/* CALL/POP obtains a relocatable DS offset in every output dialect. */
	file_label(out, "findbase", 0);
	file_branch(out, "call", "finddata", 0);
	emit(out, output_data_bytes, NULL, initial, no_operand);
	emit(out, output_line_end, NULL, no_operand, no_operand);
	emit(out, output_reserve_bytes, NULL, space, no_operand);
	emit(out, output_line_end, NULL, no_operand, no_operand);
	file_label(out, "finddata", 0);
	step(out, "pop", reg("si"), no_operand);
	step(out, "ret", no_operand, no_operand);

	if (used[40]) prepare_zero_write(out, extra+3);
	if (!search) {
		file_label(out, "findend", 0);
		return search_bdos;
	}
	file_label(out, "find", 0);
	step(out, "push", reg("dx"), no_operand);
	step(out, "push", reg("cx"), no_operand);
	file_branch(out, "call", "findbase", 0);
	step(out, "add", reg("si"), imm(2));
	step(out, "cmp", reg("cl"), imm(18));
	file_branch(out, "jne", "findnew", 0);
	step(out, "mov", reg("al"), mem("si"));
	step(out, "or", reg("al"), reg("al"));
	file_branch(out, "jz", "findrun", 0);
	step(out, "mov", reg("bl"), reg("al"));
	file_branch(out, "jmp", "findret", 0);

	file_label(out, "findnew", 0);
	step(out, "mov", reg("di"), reg("si"));
	step(out, "inc", reg("di"), no_operand);
	step(out, "mov", reg("si"), reg("dx"));
	/* Reject CP/M's special all-users drive and extended DOS FCBs. */
	step(out, "mov", reg("al"), mem("si"));
	step(out, "cmp", reg("al"), imm(26));
	file_branch(out, "jbe", "findcopy", 0);
	step(out, "mov", reg("al"), imm(255));
	step(out, "dec", reg("di"), no_operand);
	step(out, "mov", mem("di"), reg("al"));
	step(out, "mov", reg("bl"), reg("al"));
	file_branch(out, "jmp", "findret", 0);
	file_label(out, "findcopy", 0);
	copy_bytes(out, "findpat", 12, 0);
	copy_bytes(out, "findzero", 24, 1);
	step(out, "mov", reg("cl"), imm(17));

	file_label(out, "findrun", 0);
	file_branch(out, "call", "findbase", 0);
	step(out, "mov", reg("dx"), reg("si"));
	step(out, "add", reg("dx"), imm(find_dta));
	file_int(out, 26);
	step(out, "mov", reg("dx"), reg("si"));
	step(out, "add", reg("dx"), imm(find_fcb));
	step(out, "mov", reg("ah"), reg("cl"));
	step(out, "int", value(operand_interrupt, 0x21), no_operand);
	step(out, "push", reg("ax"), no_operand);
	step(out, "mov", reg("dx"), mem("si"));
	file_int(out, 26);
	step(out, "pop", reg("ax"), no_operand);
	step(out, "mov", reg("di"), mem("si"));
	step(out, "add", reg("si"), imm(2));
	step(out, "mov", mem("si"), reg("al"));
	step(out, "or", reg("al"), reg("al"));
	file_branch(out, "jnz", "findstatus", 0);
	/* A single synthetic CP/M slot for user zero and logical extent zero. */
	step(out, "mov", mem("di"), reg("al"));
	step(out, "inc", reg("di"), no_operand);
	step(out, "add", reg("si"), imm(find_dta + 1 - 2));
	copy_bytes(out, "findname", 11, 0);
	copy_bytes(out, "findpad", 20, 1);
	/* SI now points at DTA+12. A normal DOS result prefixes the
	 * directory entry with a drive byte, placing the size at DTA+29.
	 * RC counts 128-byte records in the first 16 KiB logical extent. */
	step(out, "add", reg("si"), imm(19));
	step(out, "mov", reg("ax"), mem("si"));
	step(out, "or", reg("ax"), reg("ax"));
	file_branch(out, "jnz", "findfull", 0);
	step(out, "sub", reg("si"), imm(2));
	step(out, "mov", reg("ax"), mem("si"));
	step(out, "cmp", reg("ax"), imm(16384));
	file_branch(out, "jb", "findpart", 0);
	file_label(out, "findfull", 0);
	step(out, "mov", reg("ax"), imm(16384));
	file_label(out, "findpart", 0);
	step(out, "add", reg("ax"), imm(127));
	step(out, "mov", reg("cl"), imm(7));
	step(out, "shr", reg("ax"), reg("cl"));
	step(out, "sub", reg("di"), imm(17));
	step(out, "mov", mem("di"), reg("al"));
	step(out, "xor", reg("al"), reg("al"));
	file_label(out, "findstatus", 0);
	step(out, "mov", reg("bl"), reg("al"));
	file_label(out, "findret", 0);
	step(out, "pop", reg("cx"), no_operand);
	step(out, "pop", reg("dx"), no_operand);
	step(out, "ret", no_operand, no_operand);
	file_label(out, "findend", 0);
	return search_bdos;
}

const backend_t msdos_backend = {
	.prepare = prepare,
	.name = "msdos",
	.bdos = bdos,
	.exit_program = exit_program,
	.stack_segment = NULL,
	.file_call = file_call
};

const backend_t msdos_sequential_backend = {
	.prepare = prepare,
	.name = "msdos",
	.bdos = bdos,
	.exit_program = exit_program,
	.prepare_sequential = prepare_sequential,
	.sequential_call = sequential_call
};

/* Only DOS 1.x AH=1Bh supplies a live FAT. DOS 2+ returns the media
 * descriptor alone. Take a fresh read-only snapshot on each invocation,
 * restoring DS before accessing the caller's data. */
static void
fat12_snapshot(const emitter_t *out, int bitmap)
{
	operand_t space = { .kind = operand_expression, .text = "15", .resolve = literal_name };
	operand_t message = { .kind = operand_expression, .text = "'DOS FAT12 unavailable$'", .resolve = literal_name };
	operand_t source = mem("bx"), field = mem("di");
	source.use_es = 1;
	file_branch(out,"jmp","fatend",0);
	file_label(out,"fatdpb",0);
	emit(out,output_reserve_bytes,NULL,space,no_operand);
	emit(out,output_line_end,NULL,no_operand,no_operand);
	if (bitmap) {
		file_label(out,"fatmap",0);
		space.text = "511";
		emit(out,output_reserve_bytes,NULL,space,no_operand);
		emit(out,output_line_end,NULL,no_operand,no_operand);
	}
	file_label(out,"fatmsg",0);
	emit(out,output_data_bytes,NULL,message,no_operand);
	emit(out,output_line_end,NULL,no_operand,no_operand);
	file_label(out,"faterr",0);
	step(out,"mov",reg("dx"),operand(operand_internal_label,"fatmsg"));
	file_int(out,9);
	exit_program(out);
	emit(out,output_line_end,NULL,no_operand,no_operand);

	file_label(out,"fatread",0);
	step(out,"push",reg("es"),no_operand);
	step(out,"xor",reg("al"),reg("al"));
	file_int(out,0x30);
	step(out,"cmp",reg("al"),imm(2));
	file_branch(out,"jae","faterr",0);
	step(out,"push",reg("ds"),no_operand);
	file_int(out,0x1b);
	step(out,"push",reg("ds"),no_operand);
	step(out,"pop",reg("es"),no_operand);
	step(out,"pop",reg("ds"),no_operand);
	step(out,"cmp",reg("cx"),imm(512));
	file_branch(out,"jne","faterr",0);
	step(out,"cmp",reg("dx"),imm(1));
	file_branch(out,"jb","faterr",0);
	step(out,"cmp",reg("dx"),imm(4084));
	file_branch(out,"ja","faterr",0);
	/* Reject a wrapped FAT span, including the three reserved bytes. */
	step(out,"mov",reg("si"),reg("dx"));
	step(out,"inc",reg("si"),no_operand);
	step(out,"shr",reg("si"),imm(1));
	step(out,"add",reg("si"),reg("dx"));
	step(out,"add",reg("si"),imm(3));
	step(out,"add",reg("si"),reg("bx"));
	file_branch(out,"jc","faterr",0);
	step(out,"mov",reg("si"),source);
	step(out,"cmp",reg("si"),imm(0xfff0));
	file_branch(out,"jb","faterr",0);
	source.value = 1;
	step(out,"mov",reg("si"),source);
	step(out,"cmp",reg("si"),imm(0xffff));
	file_branch(out,"jne","faterr",0);
	source.value = 0;
	/* CP/M allocation blocks are powers of two from 1 through 16 KiB.
	 * At 512 bytes per sector the record count is four times AL. */
	step(out,"cmp",reg("al"),imm(2));
	file_branch(out,"jb","faterr",0);
	step(out,"cmp",reg("al"),imm(32));
	file_branch(out,"ja","faterr",0);
	step(out,"mov",reg("ah"),reg("al"));
	step(out,"shl",reg("ah"),imm(1));
	step(out,"shl",reg("ah"),imm(1));
	step(out,"dec",reg("ah"),no_operand);
	step(out,"mov",reg("cl"),imm(2));
	file_label(out,"fatlog",0);
	step(out,"shr",reg("al"),imm(1));
	file_branch(out,"jc","faterr",0);
	step(out,"inc",reg("cl"),no_operand);
	step(out,"cmp",reg("al"),imm(1));
	file_branch(out,"jne","fatlog",0);
	step(out,"mov",reg("di"),operand(operand_internal_label,"fatdpb"));
	field.value = 2;
	step(out,"mov",field,reg("cl"));
	field.value = 3;
	step(out,"mov",field,reg("ah"));
	field.value = 5;
	step(out,"mov",reg("si"),reg("dx"));
	step(out,"dec",reg("si"),no_operand);
	step(out,"mov",field,reg("si"));

	if (bitmap) {
		/* FAT12 packs even and odd entries into the low and high
		 * twelve bits of each three-byte group. CP/M uses MSB first. */
		step(out,"mov",reg("di"),operand(operand_internal_label,"fatmap"));
		step(out,"add",reg("bx"),imm(3));
		step(out,"mov",reg("cx"),reg("dx"));
		step(out,"mov",reg("dx"),imm(128));
		file_label(out,"fatpair",0);
		for (int odd = 0; odd <= 1; ++odd) {
			source.value = odd;
			step(out,"mov",reg("ax"),source);
			step(out,"and",reg("ax"),imm(odd ? 0xfff0 : 0x0fff));
			file_branch(out,"jz","fatfree",odd);
			step(out,"or",reg("dh"),reg("dl"));
			file_label(out,"fatfree",odd);
			step(out,"dec",reg("cx"),no_operand);
			file_branch(out,"jz","fatlast",0);
			step(out,"shr",reg("dl"),imm(1));
		}
		step(out,"add",reg("bx"),imm(3));
		step(out,"or",reg("dl"),reg("dl"));
		file_branch(out,"jnz","fatpair",0);
		step(out,"mov",mem("di"),reg("dh"));
		step(out,"inc",reg("di"),no_operand);
		step(out,"mov",reg("dx"),imm(128));
		file_branch(out,"jmp","fatpair",0);
		file_label(out,"fatlast",0);
		step(out,"mov",mem("di"),reg("dh"));
	}
	step(out,"pop",reg("es"),no_operand);
	step(out,"ret",no_operand,no_operand);
	file_label(out,"fatend",0);
}

static int
fat12_bdos(const emitter_t *out, long function, unsigned long site)
{
	if (function != 27 && function != 31) return bdos(out,function,site);
	file_branch(out,"call","fatread",0);
	instruction(out,"mov",reg("bx"),operand(operand_internal_label,function == 27 ? "fatmap" : "fatdpb"));
	return bdos_lowered;
}

static int
fat12_search(const emitter_t *out, long function, unsigned long site)
{
	if (function == 27 || function == 31) return fat12_bdos(out,function,site);
	return search_bdos(out,function,site);
}

static bdos_emit_t
prepare_fat12(const emitter_t *out, const unsigned char used[256])
{
	bdos_emit_t service = prepare(out,used);
	if (!used[27] && !used[31]) return service;
	fat12_snapshot(out,used[27]);
	return service == search_bdos ? fat12_search : fat12_bdos;
}

void
msdos_enable_fat12(backend_t *target)
{
	target->prepare = prepare_fat12;
}
