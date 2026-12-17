#include <ctype.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include "symbols.h"

/* A bounded JSON reader for state files. Each token points past its complete
 * subtree, allowing object fields in arbitrary order. Unknown/duplicate fields
 * are rejected by the schema reader rather than silently changing bindings. */
typedef struct json_token {
	char kind;
	char text[256];
	size_t next;
} json_token_t;
typedef struct json_reader {
	FILE *input;
	int ch;
	json_token_t *tokens;
	size_t count, capacity;
	int failed;
} json_reader_t;

static void
advance(json_reader_t *reader)
{
	reader->ch = fgetc(reader->input);
}

static void
space(json_reader_t *reader)
{
	while (reader->ch == ' ' || reader->ch == '\n' || reader->ch == '\r' || reader->ch == '\t')
		advance(reader);
}

static int
hex_digit(int ch)
{
	if (ch >= '0' && ch <= '9') return ch - '0';
	if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
	return -1;
}

static void
parse_value(json_reader_t *reader, unsigned depth)
{
	size_t index = reader->count++, used = 0;
	int ch;
	if (depth > 16 || reader->count > 1000000) {
		reader->failed = 1;
		return;
	}
	if (reader->count > reader->capacity) {
		size_t capacity = reader->capacity ? reader->capacity * 2 : 64;
		void *tokens = realloc(reader->tokens, capacity * sizeof(*reader->tokens));
		if (!tokens) {
			reader->failed = 1;
			return;
		}
		reader->tokens = tokens;
		reader->capacity = capacity;
	}
	memset(&reader->tokens[index], 0, sizeof(reader->tokens[index]));
	space(reader);
	ch = reader->ch;
	reader->tokens[index].kind = (char)ch;
	advance(reader);
	if (ch == '{' || ch == '[') {
		int close = ch == '{' ? '}' : ']';
		space(reader);
		if (reader->ch != close) {
			for (;;) {
				if (ch == '{' && reader->ch != '"') goto invalid;
				parse_value(reader, depth + 1);
				if (reader->failed) return;
				space(reader);
				if (ch == '{') {
					if (reader->ch != ':') goto invalid;
					advance(reader);
					parse_value(reader, depth + 1);
					if (reader->failed) return;
					space(reader);
				}
				if (reader->ch == close) break;
				if (reader->ch != ',') goto invalid;
				advance(reader);
				space(reader);
			}
		}
		advance(reader);
	} else if (ch == '"') {
		while (reader->ch != '"') {
			ch = reader->ch;
			if (ch < 32 || ch == EOF) goto invalid;
			advance(reader);
			if (ch == '\\') {
				ch = reader->ch;
				advance(reader);
				switch (ch) {
				case '"': case '\\': case '/': break;
				case 'b': ch = '\b'; break;
				case 'f': ch = '\f'; break;
				case 'n': ch = '\n'; break;
				case 'r': ch = '\r'; break;
				case 't': ch = '\t'; break;
				case 'u': {
					int j, value = 0;
					for (j = 0; j < 4; ++j) {
						int digit = hex_digit(reader->ch);
						if (digit < 0) goto invalid;
						value = value * 16 + digit;
						advance(reader);
					}
					/* State identifiers and expressions retain source bytes. */
					if (!value || value > 255) goto invalid;
					ch = value;
					break;
				}
				default: goto invalid;
				}
			}
			if (used >= sizeof(reader->tokens[index].text) - 1) goto invalid;
			reader->tokens[index].text[used++] = (char)ch;
		}
		advance(reader);
	} else if (ch == 'n') {
		const char *tail = "ull";
		while (*tail) {
			if (reader->ch != *tail++) goto invalid;
			advance(reader);
		}
	} else if (ch == '-' || (ch >= '0' && ch <= '9')) {
		reader->tokens[index].kind = '0';
		reader->tokens[index].text[used++] = (char)ch;
		if (ch == '-') {
			ch = reader->ch;
			if (ch < '0' || ch > '9') goto invalid;
			reader->tokens[index].text[used++] = (char)ch;
			advance(reader);
		}
		while (reader->ch >= '0' && reader->ch <= '9') {
			if (ch == '0' || used >= 20) goto invalid;
			reader->tokens[index].text[used++] = (char)reader->ch;
			advance(reader);
		}
	} else goto invalid;
	reader->tokens[index].next = reader->count;
	return;
invalid:
	reader->failed = 1;
}

static int
fields(const json_token_t *tokens, size_t object, const char *const *names,
    size_t count, size_t *values)
{
	size_t i, j;
	if (tokens[object].kind != '{') return 0;
	memset(values, 0, count * sizeof(*values));
	for (i = object + 1; i < tokens[object].next;) {
		for (j = 0; j < count; ++j)
			if (!strcmp(tokens[i].text, names[j])) break;
		if (j == count || values[j]) return 0;
		values[j] = i + 1;
		i = tokens[i + 1].next;
	}
	for (j = 0; j < count; ++j)
		if (!values[j]) return 0;
	return 1;
}

static int
matches(const json_token_t *token, char kind, const char *text)
{
	return token->kind == kind && !strcmp(token->text, text);
}

static void
quote(FILE *out, const char *text)
{
	fputc('"', out);
	for (; *text; ++text) {
		unsigned char ch = (unsigned char)*text;
		if (ch == '"' || ch == '\\') fprintf(out, "\\%c", ch);
		else if (ch < 32 || ch >= 127) fprintf(out, "\\u%04x", ch);
		else fputc(ch, out);
	}
	fputc('"', out);
}

int
symbols_write(const symbol_table_t *table, FILE *out)
{
	size_t i;
	fprintf(out, "{\n  \"schema_version\": 2,\n  \"source_fingerprint\": \"%016" PRIx64 "\",\n  \"symbols\": [\n", table->fingerprint);
	for (i = 0; i < table->count; ++i) {
		const symbol_t *item = &table->items[i];
		long value = 0;
		int known = item->is_equ && symbols_eval(table, item->name, -1, &value);
		fprintf(out, "    {\"id\": %zu, \"original_name\": ", item->id);
		quote(out, item->name);
		fputs(", \"preferred_name\": ", out); quote(out, item->preferred);
		fprintf(out, ", \"kind\": \"%s\", \"definition\": %lu, \"equ_expression\": ", item->is_equ ? "equ" : "label", item->line);
		if (item->is_equ) quote(out, item->value); else fputs("null", out);
		fputs(", \"equ_value\": ", out);
		if (known) fprintf(out, "%ld", value); else fputs("null", out);
		fputs(", \"source_address\": ", out);
		if (item->source_address >= 0) fprintf(out, "%ld", item->source_address);
		else fputs("null", out);
		fprintf(out, ", \"generated_address\": null}%s\n", i + 1 < table->count ? "," : "");
	}
	fputs("  ]\n}\n", out);
	return !ferror(out);
}

static int
read_names(symbol_table_t *table, FILE *input, FILE *diagnostics, int rebind)
{
	static const char *const root_names[] = {"schema_version", "source_fingerprint", "symbols"};
	static const char *const entry_names[] = {"id", "original_name", "preferred_name", "kind", "definition", "equ_expression", "equ_value", "source_address", "generated_address"};
	json_reader_t reader = { .input = input };
	json_token_t *tokens;
	size_t root[3], entry[9], i, seen = 0;
	char fingerprint[32];
	symbol_table_t candidate = *table;
	int result = 0, legacy;
	unsigned char *used = NULL;
	candidate.items = calloc(table->count ? table->count : 1, sizeof(*table->items));
	if (!candidate.items) return 0;
	if (rebind && !(used = calloc(table->count ? table->count : 1, 1))) goto done;
	memcpy(candidate.items, table->items, table->count * sizeof(*table->items));
	advance(&reader);
	parse_value(&reader, 0);
	space(&reader);
	tokens = reader.tokens;
	if (reader.failed || reader.ch != EOF || ferror(input) ||
	    !fields(tokens, 0, root_names, 3, root)) goto invalid;
	snprintf(fingerprint, sizeof(fingerprint), "%016" PRIx64, table->fingerprint);
	legacy = matches(&tokens[root[0]], '0', "1");
	const json_token_t *hash = &tokens[root[1]];
	if ((!legacy && !matches(&tokens[root[0]], '0', "2")) || tokens[root[2]].kind != '[') goto invalid;
	if (rebind) {
		if (legacy || hash->kind != '"' || strlen(hash->text) != 16 ||
		    strspn(hash->text, "0123456789abcdef") != 16) goto invalid;
	} else if (!matches(hash, '"', fingerprint)) goto invalid;
	for (i = root[2] + 1; i < tokens[root[2]].next; i = tokens[i].next) {
		symbol_t *item;
		char number[32];
		long value;
		int known;
		if (seen >= table->count || !fields(tokens, i, entry_names, 9, entry)) goto invalid;
		size_t index = seen++;
		if (rebind) {
			const symbol_t *match = symbol_find(table, tokens[entry[1]].text);
			if (!match || used[match->id-1]) goto invalid;
			index = match->id-1;
			used[index] = 1;
		}
		item = &candidate.items[index];
		/* Expansion serial numbers may now identify different locals. */
		if (rebind && (!strncmp(item->name, "__m80_", 6) ||
		    !strncmp(item->name, "__mac_set_", 10)) &&
		    strcmp(item->name, tokens[entry[2]].text)) goto invalid;
		snprintf(number, sizeof(number), "%zu", seen);
		if (!matches(&tokens[entry[0]], '0', number) ||
		    !matches(&tokens[entry[1]], '"', item->name) || tokens[entry[2]].kind != '"' ||
		    !matches(&tokens[entry[3]], '"', item->is_equ ? "equ" : "label")) goto invalid;
		snprintf(number, sizeof(number), "%lu", item->line);
		if (rebind ? tokens[entry[4]].kind != '0' || symbol_number(tokens[entry[4]].text) <= 0 :
		    !matches(&tokens[entry[4]], '0', number)) goto invalid;
		if (!matches(&tokens[entry[5]], item->is_equ ? '"' : 'n', item->is_equ ? item->value : "")) goto invalid;
		value = 0;
		if (legacy) {
			value = item->is_equ ? symbol_value(table, item->name) : -1;
			known = value >= 0;
		} else known = item->is_equ && symbols_eval(table, item->name, -1, &value);
		snprintf(number, sizeof(number), "%ld", value);
		if (!matches(&tokens[entry[6]], known ? '0' : 'n', known ? number : "") ||
		    tokens[entry[8]].kind != 'n') goto invalid;
		snprintf(number, sizeof(number), "%ld", item->source_address);
		known = !legacy && item->source_address >= 0;
		if (rebind && known) {
			long address = symbol_number(tokens[entry[7]].text);
			if (tokens[entry[7]].kind != '0' || address < 0 || address > 65535) goto invalid;
		} else if (!matches(&tokens[entry[7]], known ? '0' : 'n', known ? number : "")) goto invalid;
		strcpy(item->preferred, tokens[entry[2]].text);
	}
	if ((rebind ? !seen : seen != table->count) || !symbols_validate(&candidate, diagnostics)) goto invalid;
	memcpy(table->items, candidate.items, table->count * sizeof(*table->items));
	result = 1;
	goto done;
invalid:
	fputs("xlt88: invalid or stale symbol state; only preferred_name may be edited\n", diagnostics);
done:
	free(used);
	free(reader.tokens);
	free(candidate.items);
	return result;
}

int
symbols_read(symbol_table_t *table, FILE *input, FILE *diagnostics)
{
	return read_names(table, input, diagnostics, 0);
}

int
symbols_rebind(symbol_table_t *table, FILE *input, FILE *diagnostics)
{
	return read_names(table, input, diagnostics, 1);
}

/* CP/M symbol listings can contain several address/name pairs per row.
 * Bind only unique, existing source labels. A name cannot create code. */
int
symbols_map(symbol_table_t *table, FILE *input, FILE *diagnostics)
{
	int ch, ok = 0, any = 0;
	symbol_table_t candidate = *table;
	candidate.items = calloc(table->count ? table->count : 1, sizeof(*table->items));
	unsigned char *used = calloc(table->count ? table->count : 1, 1);
	if (!used || !candidate.items) goto done;
	memcpy(candidate.items, table->items, table->count * sizeof(*table->items));
	for (;;) {
		do ch = fgetc(input); while (isspace(ch));
		if (ch == EOF || ch == 26) break;
		int address = 0;
		for (int i = 0; i < 4; ++i) {
			int digit = hex_digit(ch);
			if (digit < 0) goto done;
			address = address*16 + digit;
			ch = fgetc(input);
		}
		if (!isspace(ch)) goto done;
		while (isspace(ch)) ch = fgetc(input);
		symbol_t *item = NULL;
		for (size_t i = 0; i < table->count; ++i) {
			const symbol_t *s = &table->items[i];
			if (s->is_equ || s->source_address != address) continue;
			if (item || used[i]) goto done;
			item = &candidate.items[i];
			used[i] = 1;
		}
		if (!item) goto done;
		size_t n = 0;
		while (ch != EOF && ch != 26 && !isspace(ch)) {
			if (!ch || n+1 >= sizeof(item->preferred)) goto done;
			item->preferred[n++] = (char)ch;
			ch = fgetc(input);
		}
		if (!n) goto done;
		item->preferred[n] = 0;
		any = 1;
		if (ch == EOF || ch == 26) break;
	}
	if (!any || ferror(input) || !symbols_validate(&candidate, diagnostics)) goto done;
	memcpy(table->items, candidate.items, table->count * sizeof(*table->items));
	ok = 1;
done:
	if (!ok) fputs("xlt88: expected hexadecimal address and name for each unique source label\n", diagnostics);
	free(used);
	free(candidate.items);
	return ok;
}
