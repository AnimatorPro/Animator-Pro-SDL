/*******************************************************************************
 * podiag.c - Compiler diagnostics.
 * Formats and reports the compiler's warnings, fatal errors and internal
 * errors, plus the small family of 'expected X, got Y' helpers the parser
 * uses.  Split out of poco.c; the declarations stay in poco_internal.h.
 ******************************************************************************/

#include "poco_internal.h"
#include "pp.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/****** MODULE ERROR error handling messages ********/

/*****************************************************************************
 * po_say_err - Format error message text, including input filename and line #.
 ****************************************************************************/
static void po_say_err(Poco_cb* pcb, char* s)
{
	PreprocessorState* t = &pcb->t;
	File_stack* fs = t->file_stack;
	char errtxtbuf[128];
	long line_num = 0;
	long char_num = 0;
	const char* name;

	if (0 == (line_num = pcb->error_line_number)) {
		if (pcb->curtoken != NULL) {
			line_num = pcb->curtoken->line_num;
			pcb->error_presumed_name = pcb->curtoken->presumed_name;
			char_num = pcb->curtoken->char_num;
		} else if (fs != NULL) {
			line_num = fs->line_count;
			pcb->error_presumed_name = fs->presumed_name;
			char_num = 0;
		}
		pcb->error_line_number = line_num;
		pcb->error_char_number = char_num;
	}

	if (pcb->global_err == Err_syntax) {
		strcpy(errtxtbuf, "Error");
	} else {
		po_errtext(pcb->global_err, errtxtbuf);
	}

	name = pcb->error_presumed_name;
	if (name == NULL && fs != NULL) {
		name = fs->name;
	}
	if (name == NULL) {
		fprintf(t->err_file, "%s\n%s\n", errtxtbuf, s);
	} else {
		fprintf(t->err_file, "%s in %s near line %ld:\n%s\n", errtxtbuf, name, line_num, s);
	}
}

/*****************************************************************************
 * format & output an error message but don't stop & don't save errline #.
 ****************************************************************************/
void po_say_warning(Poco_cb* pcb, const char* fmt, ...)
{
	char sbuf[512];
	va_list args;

	if (pcb->compile_aborted) {
		return; /* only the error that ended the compile is reported */
	}

	va_start(args, fmt);
	vsprintf(sbuf, fmt, args);
	va_end(args);

	if (pcb->global_err >= 0) {
		pcb->global_err = Err_syntax;
	}

	po_say_err(pcb, sbuf);
	pcb->error_line_number = 0;  // forget error line #, just a warning
}

/*****************************************************************************
 * format & output an error message, then longjump to error handler.
 ****************************************************************************/
void po_say_fatal(Poco_cb* pcb, const char* fmt, ...)
{
	char sbuf[512];
	va_list args;

	if (pcb->compile_aborted) {
		/* the first error ends the compile; what the parser trips over on
		 * its way out is not worth reporting. */
		return;
	}

	va_start(args, fmt);
	vsprintf(sbuf, fmt, args);
	va_end(args);

	if (pcb->global_err >= 0) {
		pcb->global_err = Err_syntax;
	}

	po_say_err(pcb, sbuf);

	pcb->compile_aborted = true;
	if (pcb->global_err >= 0) {
		pcb->compile_err = Err_syntax;
	} else {
		pcb->compile_err = pcb->global_err;
	}
}

/*****************************************************************************
 * format & output an error message, then longjump to error handler.
 ****************************************************************************/
void po_say_internal(Poco_cb* pcb, const char* fmt, ...)
{
	char sbuf[512];
	va_list args;

	va_start(args, fmt);
	vsprintf(sbuf, fmt, args);
	va_end(args);

	pcb->global_err = Err_poco_internal;
	po_say_fatal(pcb, "poco internal error: %s", sbuf);
	PO_CHECK_ABORT_VOID(pcb);
}

/*****************************************************************************
 * nesting limits.
 *
 * every recursive cycle in the parser passes through one of these pairs, so
 * the depth of the machine-stack recursion is bounded by counts that do not
 * depend on how the compiler was built.  callers bracket the recursive work:
 *
 *	if (po_enter_nesting(pcb, PO_NEST_X)) {
 *		...recurse...
 *		po_leave_nesting(pcb, PO_NEST_X);
 *	}
 *
 * so the counts balance on every path, an abort included (poco has no
 * longjmp; an abort unwinds through ordinary returns).  the compile driver
 * zeroes them when a compile starts all the same.
 ****************************************************************************/

typedef struct nesting_limit {
	int limit;
	const char* message;
	long cost; /* what one level adds to pcb->nesting_cost (poco_limits.h) */
} Nesting_limit;

static const Nesting_limit nesting_limits[PO_NEST_COUNT] = {
	[PO_NEST_STATEMENT] = {PO_MAX_STATEMENT_NESTING,
						   "stack overflow (statements too deeply nested): the limit is %d",
						   PO_NEST_COST_STATEMENT},
	[PO_NEST_EXPRESSION] = {PO_MAX_EXPRESSION_NESTING,
							"expression too deeply nested: the limit is %d levels of parentheses, "
							"calls, subscripts and assignments",
							PO_NEST_COST_EXPRESSION},
	[PO_NEST_UNARY] = {PO_MAX_UNARY_NESTING, "unary operators too deeply nested: the limit is %d",
					   PO_NEST_COST_UNARY},
	[PO_NEST_CONDITIONAL] = {PO_MAX_CONDITIONAL_NESTING,
							 "?: operators too deeply nested: the limit is %d", PO_NEST_COST_CONDITIONAL},
	[PO_NEST_DECLARATOR] = {PO_MAX_DECLARATOR_NESTING,
							"declarator too deeply nested: the limit is %d", PO_NEST_COST_DECLARATOR},
	[PO_NEST_STRUCT] = {PO_MAX_STRUCT_NESTING,
						"struct/union definitions too deeply nested: the limit is %d",
						PO_NEST_COST_STRUCT},
	[PO_NEST_INITIALIZER] = {PO_MAX_INITIALIZER_NESTING,
							 "initializer too deeply nested: the limit is %d", PO_NEST_COST_INITIALIZER},
	[PO_NEST_PP_EXPRESSION] = {PO_MAX_PP_EXPRESSION_NESTING,
							   "#if expression too deeply nested: the limit is %d",
							   PO_NEST_COST_PP_EXPRESSION},
};

static const char combined_message[] =
	"nesting too deep: statements, expressions, declarations and #if nested inside one "
	"another pass the compiler's combined limit";

/*****************************************************************************
 * go one level deeper into a counted construct.  returns false, having
 * reported the error and aborted the compile, when that would pass the
 * construct's limit or the combined cost of everything nested so far
 * (PO_MAX_NESTING_COST), or when the compile has already aborted; the caller
 * must then not recurse, and must not call po_leave_nesting().
 ****************************************************************************/
bool po_enter_nesting(Poco_cb* pcb, Po_nesting kind)
{
	const Nesting_limit* nl = &nesting_limits[kind];

	if (pcb->compile_aborted) {
		return false;
	}
	if (pcb->nesting[kind] >= nl->limit) {
		if (kind == PO_NEST_PP_EXPRESSION) {
			pp_say_fatal(pcb, nl->message, nl->limit);
		} else {
			po_say_fatal(pcb, nl->message, nl->limit);
		}
		return false;
	}
	if (pcb->nesting_cost + nl->cost > PO_MAX_NESTING_COST) {
		if (kind == PO_NEST_PP_EXPRESSION) {
			pp_say_fatal(pcb, "%s", combined_message);
		} else {
			po_say_fatal(pcb, "%s", combined_message);
		}
		return false;
	}
	pcb->nesting[kind] += 1;
	pcb->nesting_cost += nl->cost;
	return true;
}

/*****************************************************************************
 * come back out of a level entered with a successful po_enter_nesting().
 ****************************************************************************/
void po_leave_nesting(Poco_cb* pcb, Po_nesting kind)
{
	pcb->nesting[kind] -= 1;
	pcb->nesting_cost -= nesting_limits[kind].cost;
}

/*****************************************************************************
 * output a message saying we were expecting one token and got another.
 ****************************************************************************/
void po_expecting_got(Poco_cb* pcb, const char* expecting)
{
	po_expecting_got_str(pcb, expecting, pcb->curtoken->ctoke);
}

/*****************************************************************************
 * output a message saying we expecting something and got something else.
 ****************************************************************************/
void po_expecting_got_str(Poco_cb* pcb, const char* expecting, const char* got)
{
	po_say_fatal(pcb, "expecting %s got '%s'", expecting, got);
	PO_CHECK_ABORT_VOID(pcb);
}

/*****************************************************************************
 * get a token, and if it is TOK_EOF, complain and die.
 ****************************************************************************/
bool po_need_token(Poco_cb* pcb)
{
	lookup_token(pcb);
	if (pcb->t.toktype == TOK_EOF) {
		po_say_fatal(pcb, "unexpected end of file");
		PO_CHECK_ABORT(pcb, false);
	}
	return (true);
}

/*****************************************************************************
 * redefined symbol error - complain and die.
 ****************************************************************************/
void po_redefined(Poco_cb* pcb, char* s)
{
	po_say_fatal(pcb, "%s redefined", s);
	PO_CHECK_ABORT_VOID(pcb);
}

/*****************************************************************************
 * undefined symbol error - complain and die.
 ****************************************************************************/
void po_undefined(Poco_cb* pcb, char* s)
{
	po_say_fatal(pcb, "%s undefined", s);
	PO_CHECK_ABORT_VOID(pcb);
}

/*****************************************************************************
 * unmatched parens error - complain and die.
 ****************************************************************************/
void po_unmatched_paren(Poco_cb* pcb)
{
	po_say_fatal(pcb, "unmatched parenthesis");
	PO_CHECK_ABORT_VOID(pcb);
}

/*****************************************************************************
 * we wanted to see an open brace - complain and die.
 ****************************************************************************/
void po_expecting_lbrace(Poco_cb* pcb)
{
	po_expecting_got(pcb, "{");
}

/*****************************************************************************
 * we wanted to see a closing brace - complain and die.
 ****************************************************************************/
void po_expecting_rbrace(Poco_cb* pcb)
{
	po_expecting_got(pcb, "}");
}
