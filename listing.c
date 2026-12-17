#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "listing.h"

static int
parameters(const char *p, control_t *options)
{
	int any = 0;
	for (++p; ; ) {
		while (isspace((unsigned char)*p)) ++p;
		if (*p == ']') break;
		if (!strncasecmp(p, "CSEG", 4) || !strncasecmp(p, "DSEG", 4) ||
		    !strncasecmp(p, "AUTO", 4)) {
			if (!options->allow_sections) return 0;
			int c = toupper((unsigned char)*p);
			options->section = c == 'C' ? section_code : c == 'D' ? section_data : section_auto;
			p += 4;
			any = 1;
			continue;
		}
		int enable = 1;
		if (toupper((unsigned char)*p) == 'N' && toupper((unsigned char)p[1]) == 'O') {
			enable = 0;
			p += 2;
		}
		switch (toupper((unsigned char)*p++)) {
		case 'S':
			if (!options->allow_size || strncasecmp(p, "IZE", 3)) return 0;
			options->no_size = !enable;
			p += 3;
			break;
		case 'B': options->blocks = enable; break;
		case 'J': options->no_short = !enable; break;
		case 'R': options->returns = enable ? return_unused : return_auto; break;
		case '8':
			if (*p == '0') options->list80 = enable;
			else if (*p == '6') options->list86 = enable;
			else return 0;
			++p;
			break;
		default: return 0;
		}
		any = 1;
	}
	do ++p; while (isspace((unsigned char)*p));
	return any && (!*p || *p == ';');
}

int
listing_controls(source_program_t *source, control_t *plan, int directives, int raw,
    int *blocks, int *assembly, int *listing, FILE *diagnostics)
{
	control_t settings = plan[0];
	int unused = settings.returns == return_unused;
	*blocks = settings.blocks;
	*assembly = settings.list86;
	*listing = *blocks || *assembly || settings.list80;
	/* RMAC may have grouped code before data. Apply directives in
	 * expansion order, then index the result by final source ordinal. */
	size_t *order = calloc(source->count ? source->count : 1, sizeof(*order));
	if (!order) return 0;
	for (size_t i = 0; i < source->count; ++i) {
		unsigned int expanded = source->records[i].expanded;
		order[expanded ? expanded - 1 : i] = i;
	}
	for (size_t j = 0; j < source->count; ++j) {
		size_t i = order[j];
		source_record_t *r = &source->records[i];
		statement_t *s = &r->statement;
		plan[i+1] = settings;
		if (!directives || r->problem) continue;
		const char *p = NULL;
		if (raw && *r->text == '[') p = r->text;
		else if (!*s->label && !*s->opcode && !strncmp(s->comment, ";[", 2))
			p = s->comment + 1;
		if (!p) {
			if (settings.section) r->section = settings.section;
			continue;
		}
		if (!parameters(p, &settings)) {
			source_report(diagnostics, r, "invalid translation directive (B/J/R/80/86, SIZE with --opt-size, CSEG/DSEG/AUTO with compact non-RMAC text)");
			free(order);
			return 0;
		}
		if (p == r->text) {
			memset(s, 0, sizeof(*s));
			s->comment[0] = ';';
			strcpy(s->comment + 1, p);
		}
		unused |= settings.returns == return_unused;
		*blocks |= settings.blocks;
		*assembly |= settings.list86;
		*listing |= *blocks || *assembly || settings.list80;
	}
	free(order);
	if (unused)
		fputs("xlt88: warning: assuming callers ignore returned flags where R is enabled\n", diagnostics);
	return 1;
}

static void
mask(FILE *out, unsigned bits)
{
	static const char *const names[] = {"CY", "AC", "Z", "S", "P", "A", "B", "C", "D", "E", "H", "L"};
	if (!bits) fputc('-', out);
	for (unsigned i = 0, comma = 0; i < sizeof(names)/sizeof(*names); ++i)
		if (bits & (1u << i)) {
			if (comma++) fputc(',', out);
			fputs(names[i], out);
		}
}

/* Each source record contributes at most one explicit target. The
 * sequential predecessor, if any, is the preceding record. */
typedef struct links {
	int leader;
	size_t head, previous;
} links_t;

static void
block(FILE *out, const target_program_t *target, const links_t *links, size_t first, size_t last)
{
	const live_record_t *trace = target->trace;
	const flow_node_t *node = &trace[last].node;
	static const char *const kinds[] = {"next", "branch", "call", "return", "indirect", "barrier"};
	fprintf(out, "block\t%zu\t%zu\tin=", first+1, last+1);
	mask(out, trace[first].before);
	fputs("\tout=", out);
	mask(out, trace[last].after);
	fprintf(out, "\t%s", kinds[node->kind]);
	if (node->next >= 0) fprintf(out, "\tnext=%ld", node->next+1);
	if (node->target >= 0) fprintf(out, "\ttarget=%ld", node->target+1);
	else if (node->kind == flow_branch || node->kind == flow_call || node->kind == flow_indirect)
		fputs("\ttarget=?", out);
	fputs("\tpred=", out);
	int found = first && trace[first-1].node.next == (long)first;
	if (found) fprintf(out, "%zu", first);
	for (size_t n = links[first].head; n; n = links[n-1].previous) {
		if (n == first && trace[n-1].node.next == (long)first) continue;
		fprintf(out, "%s%zu", found ? "," : "", n);
		found = 1;
	}
	if (!found) fputc('-', out);
	fputc('\n', out);
}

/* Read the staged assembly, including emitter-specific expansions and
 * the legacy footer. Offsets refer to LF text, before CRLF conversion. */
static int
native_lines(const target_program_t *target, FILE *assembly, FILE *out)
{
	size_t event = 0, number = 0;
	int ch, start = 1, show = 0;
	long offset = 0;
	if (fflush(assembly) || fseek(assembly, 0, SEEK_SET)) return 0;
	while ((ch = fgetc(assembly)) != EOF) {
		if (ch == '\r' || ch == 0x1a) continue;
		if (start) {
			while (event < target->count && target->offsets[event+1] <= offset) ++event;
			unsigned long line = event == target->count ? 0 : target->events[event].source_line;
			show = target->controls[line].list86;
			++number;
			if (show) fprintf(out, "86\t%lu\t%zu\t", line, number);
		}
		if (show) fputc(ch, out);
		start = ch == '\n';
		++offset;
	}
	if (show && !start) fputc('\n', out);
	return !ferror(assembly);
}

int
listing_write(const source_program_t *source, const symbol_table_t *symbols,
    const target_program_t *target, FILE *assembly, FILE *out)
{
	const live_record_t *trace = target->trace;
	size_t count = source->count;
	links_t *links = NULL;
	if (trace) {
		links = calloc(count+1, sizeof(*links));
		if (!links) return 0;
		links[0].leader = links[count].leader = 1;
		for (size_t i = 0; i < count; ++i) {
			const flow_node_t *n = &trace[i].node;
			if (n->target >= 0) {
				links[n->target].leader = 1;
				links[i].previous = links[n->target].head;
				links[n->target].head = i+1;
			}
			if (n->kind != flow_next) links[i+1].leader = 1;
			if (n->kind == flow_barrier || *source->records[i].statement.label ||
			    target->controls[i].blocks != target->controls[i+1].blocks) links[i].leader = 1;
		}
	}
	for (size_t i = 0; i < count; ++i) {
		const control_t *c = &target->controls[i+1];
		const source_record_t *r = &source->records[i];
		const statement_t *s = &r->statement;
		if (c->blocks && links[i].leader) {
			size_t end = i+1;
			while (!links[end].leader) ++end;
			block(out, target, links, i, end-1);
		}
		if (c->list80) {
			fprintf(out, "80\t%zu\t", i+1);
			if (symbols->addresses[i] < 0) fputs("????", out);
			else fprintf(out, "%04lX", (unsigned long)symbols->addresses[i]);
			fprintf(out, "\t%s:%lu\t%s%s%s%s%s%s%s%s%s\n",
			    r->origin_file ? r->origin_file : "-", r->origin_line ? r->origin_line : r->line,
			    s->label, *s->label ? ": " : "", s->opcode, *s->first ? " " : "", s->first,
			    *s->second ? "," : "", s->second, *s->comment ? " " : "", s->comment);
		}
		if (c->blocks) {
			fprintf(out, "live\t%zu\t%s\tuse=", i+1, *s->opcode ? s->opcode : "-");
			mask(out, trace[i].use);
			fputs("\tkill=", out);
			mask(out, trace[i].kill);
			fputs("\tin=", out);
			mask(out, trace[i].before);
			fputs("\tout=", out);
			mask(out, trace[i].after);
			if (trace[i].node.kind == flow_return)
				fprintf(out, "\treturns=%s", c->returns == return_auto ? "auto" :
				    c->returns == return_unused ? "unused" : "all");
			fputc('\n', out);
		}
	}
	free(links);
	return (!target->offsets || native_lines(target, assembly, out)) && !ferror(out);
}
