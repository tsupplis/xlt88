/* Digital Research LINK-80 Operator's Guide, section 1.6.
 * Keep the original module-relative addresses until all section sizes
 * are known. Only the image, never an inferred code map, leaves this pass. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "rel.h"

enum { origin = 256, limit = 65536, max_modules = 256, max_items = 131072 };
enum { absolute, program, data, shared };
enum { entry, common, module_name, common_size = 5, external, define, offset = 9,
    data_size, location, chain, code_size, end_module, end_file, byte_item, word_item };

typedef struct reader {
	FILE *file;
	unsigned byte, left, position;
	int failed;
} reader_t;

typedef struct block {
	char name[8];
	unsigned size, base, module, local_size;
} block_t;

typedef struct item {
	unsigned op, kind, value;
	char name[8];
	unsigned segment, pc, module;
	const block_t *block;
} item_t;

typedef struct module {
	unsigned base[3], size[3], declared[3];
	int included;
} module_t;

typedef struct irl_symbol {
	unsigned offset;
	char name[8];
} irl_symbol_t;

typedef struct link_state {
	module_t modules[max_modules];
	item_t items[max_items];
	unsigned count, used, end;
	unsigned char bytes[limit], mark[limit];
	item_t *names[4096];
	unsigned definitions;
	block_t blocks[256];
	unsigned block_count;
	irl_symbol_t index[4096];
} link_state_t;

static unsigned
bits(reader_t *r, unsigned n)
{
	unsigned value = 0;
	while (n--) {
		if (!r->left) {
			int ch = fgetc(r->file);
			if (ch == EOF) { r->failed = 1; return 0; }
			r->byte = (unsigned)ch;
			r->left = 8;
			++r->position;
		}
		value = 2*value + ((r->byte >> --r->left) & 1);
	}
	return value;
}

/* High bit first within each byte, low byte first within a word. */
static int
read_item(reader_t *r, item_t *it)
{
	if (!bits(r, 1)) {
		it->op = byte_item;
		it->value = bits(r, 8);
	} else {
		it->kind = bits(r, 2);
		it->op = it->kind ? word_item : bits(r, 4);
		if (it->op >= 5 && it->op <= end_module) it->kind = bits(r, 2);
		if (it->op == word_item || (it->op >= 5 && it->op <= end_module)) {
			it->value = bits(r, 8);
			it->value |= bits(r, 8) << 8;
		}
		if (it->op <= define) {
			unsigned n = bits(r, 3);
			if (!n) return 0;
			for (unsigned j = 0; j < n; ++j) {
				int c = bits(r, 8);
				if (c < 33 || c > 126) return 0;
				it->name[j] = (char)toupper(c);
			}
		}
	}
	return !r->failed;
}

static item_t *
lookup(link_state_t *s, const char *name)
{
	for (unsigned i = 0; i < s->definitions; ++i)
		if (!strcmp(s->names[i]->name, name)) return s->names[i];
	return NULL;
}

/* LINK search is a single forward pass. Only previously loaded members
 * can request a public entry. An unused member contributes no references,
 * definitions, shared storage or bytes to the linked image. */
static int
needed(link_state_t *s, unsigned first)
{
	for (unsigned i = first; i < s->used; ++i) {
		const item_t *it = &s->items[i];
		if (it->op != entry || lookup(s,it->name)) continue;
		for (unsigned j = 0; j < first; ++j) {
			const item_t *ref = &s->items[j];
			if (ref->op == external && s->modules[ref->module].included &&
			    !strcmp(ref->name,it->name)) return 1;
		}
	}
	return 0;
}

static block_t *
find_block(link_state_t *s, const char *name)
{
	for (unsigned j = 0; j < s->block_count; ++j)
		if (!strcmp(s->blocks[j].name,name)) return &s->blocks[j];
	return NULL;
}

/* COMMON is uninitialized. The first declaration reserves the block,
 * and each module may address only its own declared prefix. */
static int
include_module(link_state_t *s, unsigned first)
{
	module_t *m = &s->modules[s->count-1];
	unsigned segment = program, pc = 0;
	const block_t *selected = NULL;
	m->included = 1;
	for (unsigned i = first; i < s->used; ++i) {
		item_t *it = &s->items[i];
		it->segment = segment;
		it->pc = pc;
		if (it->kind == shared) {
			if (!selected || it->value > selected->local_size ||
			    (it->op != word_item && it->op != location && it->op != define)) return 0;
			it->block = selected;
		}
		if (segment == shared && it->op != location && it->op != common &&
		    it->op != define && it->op != end_module) return 0;
		switch (it->op) {
		case common_size: {
			block_t *block = find_block(s,it->name);
			if (it->kind || !it->value) return 0;
			if (!block) {
				if (s->block_count == 256) return 0;
				block = &s->blocks[s->block_count++];
				strcpy(block->name,it->name);
				block->size = it->value;
			} else if (block->module == it->module || block->size < it->value) return 0;
			block->module = it->module;
			block->local_size = it->value;
			break;
		}
		case common:
			selected = find_block(s,it->name);
			if (!selected || selected->module != it->module) return 0;
			break;
		case byte_item: case word_item:
			pc += it->op == byte_item ? 1 : 2;
			if (pc > limit-origin) return 0;
			break;
		case location:
			if (!it->kind) return 0;
			segment = it->kind;
			pc = it->value;
			break;
		case code_size: case data_size: {
			unsigned k = it->op == code_size ? program : data;
			if ((it->kind && it->kind != k) || m->declared[k]) return 0;
			m->declared[k] = 1;
			m->size[k] = it->value;
			break;
		}
		case define:
			if (s->definitions == 4096 || lookup(s, it->name)) return 0;
			s->names[s->definitions++] = it;
			break;
		case entry: case external: case chain: case offset: case end_module:
			break;
		default:
			return 0;
		}
	}
	return 1;
}

/* Digital Research IRL offsets are three base-128 digits, high first.
 * The header addresses the REL image. Symbol offsets are relative to it. */
static int
irl_offset(FILE *file, unsigned *n)
{
	*n = 0;
	for (unsigned j = 0; j < 3; ++j) {
		int c = fgetc(file);
		if (c < 0 || c >= 128) return 0;
		*n = 128 * *n + (unsigned)c;
	}
	return 1;
}

static int
by_offset(const void *left, const void *right)
{
	const irl_symbol_t *a = left, *b = right;
	return (int)a->offset - (int)b->offset;
}

static int
read_index(FILE *file, irl_symbol_t *table, unsigned *count, unsigned *length)
{
	unsigned image, pos = 128;
	if (!irl_offset(file,&image) || image < 256 || image%128) return 0;
	for (unsigned i = 3; i < 128; ++i)
		if (fgetc(file) != 0) return 0;
	while (pos+4 <= image) {
		irl_symbol_t symbol = {0};
		if (!irl_offset(file,&symbol.offset)) return 0;
		pos += 3;
		unsigned n = 0;
		for (;;) {
			if (pos++ >= image) return 0;
			int c = fgetc(file);
			if (c == 0xfe) break;
			if (c < 33 || c > 126 || n >= sizeof(symbol.name)-1) return 0;
			symbol.name[n++] = (char)toupper(c);
		}
		if (!n) {
			if (!symbol.offset || symbol.offset%128 || image-pos >= 128) return 0;
			*length = symbol.offset;
			while (pos++ < image) {
				int c = fgetc(file);
				if (c != 26 && c != 0) return 0;
			}
			qsort(table,*count,sizeof(*table),by_offset);
			return 1;
		}
		if (*count == 4096) return 0;
		table[(*count)++] = symbol;
	}
	return 0;
}

/* Walk the sorted index alongside the stream. Require an exact one-to-one
 * match with each member's advertised names, including skipped members.
 * Retain the same forward search order as an unindexed REL library. */
static int
check_index(link_state_t *s, unsigned first, unsigned at, unsigned *cursor, unsigned count)
{
	unsigned end = *cursor;
	while (end < count && s->index[end].offset == at) ++end;
	for (unsigned i = first; i < s->used; ++i) {
		if (s->items[i].op != entry) continue;
		unsigned j = *cursor;
		while (j < end && strcmp(s->index[j].name,s->items[i].name)) ++j;
		if (j == end) return 0;
		s->index[j] = s->index[(*cursor)++];
	}
	return *cursor == end;
}

static int
read_file(link_state_t *s, FILE *file, int library)
{
	reader_t r = { .file = file };
	unsigned begin = s->count, first = 0, at = 0;
	unsigned entries = 0, cursor = 0, length = 0;
	if (library) {
		int c = fgetc(file);
		if (c == EOF || ungetc(c,file) == EOF) return 0;
		if (c < 128 && !read_index(file,s->index,&entries,&length)) return 0;
	}
	while (s->used < max_items) {
		item_t *it = &s->items[s->used++];
		if (!read_item(&r, it)) return 0;
		if (length && r.position > length) return 0;
		if (it->op == end_file) {
			if (first || s->count == begin) return 0;
			int c;
			while ((c = fgetc(file)) != EOF) {
				if (c && c != 26 && c != 255) return 0;
				if (length && ++r.position > length) return 0;
			}
			return !ferror(file) && cursor == entries && (!length || r.position == length);
		}
		if (!first) {
			if (it->op != module_name || s->count == max_modules) return 0;
			first = s->used;
			++s->count;
		} else if (it->op == module_name) return 0;
		it->module = s->count-1;
		if (it->op == end_module) {
			if (length && !check_index(s,first,at,&cursor,entries)) return 0;
			at = r.position;
			if ((!library || needed(s,first)) && !include_module(s,first)) return 0;
			r.left = 0;
			first = 0;
		}
	}
	return 0;
}

static unsigned
address(const link_state_t *s, const item_t *it)
{
	if (it->kind == shared) return it->block->base + it->value;
	return s->modules[it->module].base[it->kind] + it->value;
}

static void
put_word(link_state_t *s, unsigned at, unsigned value)
{
	s->bytes[at] = (unsigned char)value;
	s->bytes[at+1] = (unsigned char)(value >> 8);
}

enum { raw_byte = 1, low_code, low_data, low_shared, high_word, fixed_low, fixed_high, adjusted };

static int
place(link_state_t *s)
{
	int start = 0;
	s->end = origin;
	for (unsigned k = program; k <= data; ++k) {
		if (k == data) {
			for (unsigned i = 0; i < s->block_count; ++i) {
				s->blocks[i].base = s->end;
				s->end += s->blocks[i].size;
				if (s->end > limit) return 0;
			}
		}
		for (unsigned i = 0; i < s->count; ++i) {
			module_t *m = &s->modules[i];
			if (!m->included) continue;
			m->base[k] = s->end;
			s->end += m->size[k];
			if (s->end > limit) return 0;
		}
	}
	for (unsigned i = 0; i < s->used; ++i) {
		const item_t *it = &s->items[i];
		const module_t *m = &s->modules[it->module];
		if (!m->included || it->op == code_size || it->op == data_size) continue;
		if (it->segment != shared && it->pc > m->size[it->segment]) return 0;
		if (it->kind && ((it->kind != shared && it->value > m->size[it->kind]) ||
		    address(s,it) >= limit)) return 0;
		if (it->op == end_module && (it->kind || it->value)) {
			if (start || address(s,it) != origin) return 0;
			start = 1;
		}
		if (it->op == entry) {
			const item_t *def = lookup(s,it->name);
			if (!def || def->module != it->module) return 0;
		}
		if (it->op != byte_item && it->op != word_item) continue;
		unsigned at = m->base[it->segment]+it->pc;
		unsigned width = it->op == byte_item ? 1 : 2;
		if (it->pc+width > m->size[it->segment] || s->mark[at]) return 0;
		if (width == 1) {
			s->mark[at] = raw_byte;
			s->bytes[at] = (unsigned char)it->value;
		} else {
			if (s->mark[at+1]) return 0;
			s->mark[at] = it->kind == program ? low_code : it->kind == data ? low_data : low_shared;
			s->mark[at+1] = high_word;
			put_word(s, at, address(s,it));
		}
	}
	return s->modules[0].size[program] && s->mark[origin] == raw_byte;
}

/* A chain is confined to its defining module. Marking both bytes
 * prevents cycles, overlapping operands and a second resolution. */
static int
resolve(link_state_t *s, const item_t *it, FILE *diagnostics)
{
	const module_t *m = &s->modules[it->module];
	unsigned value = m->base[it->segment]+it->pc;
	if (it->op == external) {
		const item_t *def = lookup(s,it->name);
		if (!def) {
			fprintf(diagnostics, "xlt88: undefined REL external %s\n", it->name);
			return 0;
		}
		value = address(s,def);
	}
	if (value >= limit) return 0;
	unsigned kind = it->kind;
	for (unsigned at = address(s,it); at;) {
		if (!kind || at < m->base[kind] || at+2 > m->base[kind]+m->size[kind]) return 0;
		unsigned next = s->bytes[at] | s->bytes[at+1]<<8;
		if (s->mark[at] == low_code || s->mark[at] == low_data) {
			if (s->mark[at+1] != high_word) return 0;
			kind = s->mark[at] == low_code ? program : data;
		} else if (s->mark[at] != raw_byte || s->mark[at+1] != raw_byte || next) return 0;
		s->mark[at] = fixed_low;
		s->mark[at+1] = fixed_high;
		put_word(s,at,value);
		at = next;
	}
	return 1;
}

int
rel_link(FILE *const *inputs, size_t count, FILE *out, FILE *diagnostics)
{
	return rel_link_search(inputs,NULL,count,out,diagnostics);
}

int
rel_link_search(FILE *const *inputs, const unsigned char *libraries, size_t count,
    FILE *out, FILE *diagnostics)
{
	link_state_t *s = calloc(1,sizeof(*s));
	if (!s) return 0;
	int ok = 0;
	for (size_t i = 0; i < count; ++i)
		if (!read_file(s,inputs[i],libraries && libraries[i])) goto done;
	if (!place(s)) goto done;
	for (unsigned i = 0; i < s->used; ++i) {
		const item_t *it = &s->items[i];
		if (!s->modules[it->module].included) continue;
		if ((it->op == external || it->op == chain) && !resolve(s,it,diagnostics)) goto done;
	}
	for (unsigned i = 0; i < s->used; ++i) {
		const item_t *it = &s->items[i];
		if (it->op != offset || !s->modules[it->module].included) continue;
		const module_t *m = &s->modules[it->module];
		unsigned at = m->base[it->segment]+it->pc;
		if (it->pc+2 > m->size[it->segment] || s->mark[at] != fixed_low ||
		    s->mark[at+1] != fixed_high) goto done;
		s->mark[at] = adjusted;
		put_word(s,at,(s->bytes[at] | s->bytes[at+1]<<8)+address(s,it));
	}
	ok = fwrite(s->bytes+origin,1,s->end-origin,out) == s->end-origin;
done:
	if (!ok) fprintf(diagnostics, "xlt88: unsupported or invalid REL input, layout or fixup (%u modules, %u items)\n",s->count,s->used);
	free(s);
	return ok;
}
