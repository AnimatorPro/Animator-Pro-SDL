/*****************************************************************************
 * ppeval.c - limited expression evaluator for preprocessor #if statements
 *
 * MAINTENANCE
 *	10/19/90	(Ian)
 *				Fixed order-of-evaluation glitches for && and || in
 *				pp_log_or(pcb) and pp_log_and(pcb) routines.
 ****************************************************************************/

#include "poco_internal.h"
#include <stdio.h>
#include <ctype.h>
#include <stdlib.h>
#include "token.h"
#include "pp.h"
#include "ppeval.h"

static long pp_exp(Poco_cb* pcb);

static bool pp_token(Poco_cb* pcb)
/*****************************************************************************
 *
 ****************************************************************************/
{
	if (pcb->pp_eval_reuse) {
		return false == (pcb->pp_eval_reuse = false); /* ie, return TRUE */
	} else {
		if (pcb->pp_eval_lbuf == NULL) {
			return (false);
		}
		return (NULL != (pcb->pp_eval_lbuf = tokenize_word(pcb->pp_eval_lbuf, pcb->pp_eval_tok,
														   NULL, NULL, &pcb->pp_eval_ttype, true)));
	}
}

static long pp_atom(Poco_cb* pcb)
/*****************************************************************************
 *
 ****************************************************************************/
{
	long ret;

	if (!pp_token(pcb)) {
		return 0;
	}
	if (pcb->pp_eval_ttype == TOK_LPAREN) {
		ret = pp_exp(pcb);
		if (!pp_token(pcb) || pcb->pp_eval_ttype != TOK_RPAREN) {
			pp_say_fatal(pcb, "missing )");
			PO_CHECK_ABORT(pcb, 0);
		}
		return ret;
	} else if (isdigit(pcb->pp_eval_tok[0])) {
		if (pcb->pp_eval_tok[0] == '0' && pcb->pp_eval_tok[1] == 'X') {
			return htol(pcb->pp_eval_tok);
		} else {
			return atol(pcb->pp_eval_tok);
		}
	} else {
		return 0;
	}
}

static long pp_not(Poco_cb* pcb)
/*****************************************************************************
 *
 ****************************************************************************/
{
	if (!pp_token(pcb)) {
		return 0;
	}
	if (pcb->pp_eval_ttype == '!') {
		return !pp_atom(pcb);
	} else if (pcb->pp_eval_ttype == '~') {
		return ~pp_atom(pcb);
	} else if (pcb->pp_eval_ttype == '-') {
		return -pp_atom(pcb);
	} else {
		pcb->pp_eval_reuse = 1;
		return pp_atom(pcb);
	}
}

/*****************************************************************************
 * the binary operators, by precedence: 1 is ||, 10 is * / %.  0 is not a
 * binary operator.
 ****************************************************************************/
static int pp_precedence(SHORT ttype)
{
	switch (ttype) {
		case TOK_LOR:
			return 1;
		case TOK_LAND:
			return 2;
		case '|':
			return 3;
		case '^':
			return 4;
		case '&':
			return 5;
		case TOK_NE:
		case TOK_EQ:
			return 6;
		case '<':
		case TOK_LE:
		case '>':
		case TOK_GE:
			return 7;
		case TOK_RSHIFT:
		case TOK_LSHIFT:
			return 8;
		case '+':
		case '-':
			return 9;
		case '/':
		case '%':
		case '*':
			return 10;
		default:
			return 0;
	}
}

static long pp_apply(Poco_cb* pcb, SHORT ttype, long ret, long rhs)
{
	if ((ttype == '/' || ttype == '%') && rhs == 0) {
		/* as in C: an error, unless C never evaluates the operand (a
		 * skipped && or || operand, the unselected arm of ?:) */
		if (pcb->pp_eval_skipped == 0) {
			pp_say_fatal(pcb, "division by zero in #if");
		}
		return 0;
	}
	switch (ttype) {
		case TOK_LOR:
			return rhs || ret;
		case TOK_LAND:
			return rhs && ret;
		case '|':
			return ret | rhs;
		case '^':
			return ret ^ rhs;
		case '&':
			return ret & rhs;
		case TOK_NE:
			return ret != rhs;
		case TOK_EQ:
			return ret == rhs;
		case '<':
			return ret < rhs;
		case TOK_LE:
			return ret <= rhs;
		case '>':
			return ret > rhs;
		case TOK_GE:
			return ret >= rhs;
		case TOK_RSHIFT:
			return ret >> rhs;
		case TOK_LSHIFT:
			return ret << rhs;
		case '+':
			return ret + rhs;
		case '-':
			return ret - rhs;
		case '/':
			/* LONG_MIN / -1 traps on x86: negate, wrapping */
			return rhs == -1 ? (long)(0ul - (unsigned long)ret) : ret / rhs;
		case '%':
			return rhs == -1 ? 0 : ret % rhs;
		default: /* '*' */
			return ret * rhs;
	}
}

static long pp_binary(Poco_cb* pcb, int min_precedence)
/*****************************************************************************
 * the binary operators of at least min_precedence, all left-associative, by
 * precedence climbing: one call per operand of a tighter operator, rather
 * than one per precedence level, keeps the recursion per parenthesis short.
 ****************************************************************************/
{
	long ret;
	SHORT op;
	int prec;

	ret = pp_not(pcb);
	for (;;) {
		if (!pp_token(pcb)) {
			return ret;
		}
		op = pcb->pp_eval_ttype;
		prec = pp_precedence(op);
		if (prec == 0 || prec < min_precedence) {
			pcb->pp_eval_reuse = 1;
			return ret;
		}
		{
			/* the right operand of && after a false left, or of || after
			 * a true one, is never evaluated */
			bool skip = (op == TOK_LAND && ret == 0) || (op == TOK_LOR && ret != 0);
			long rhs;

			pcb->pp_eval_skipped += skip;
			rhs = pp_binary(pcb, prec + 1);
			pcb->pp_eval_skipped -= skip;
			PO_CHECK_ABORT(pcb, 0);
			ret = pp_apply(pcb, op, ret, rhs);
		}
	}
}

static long pp_log_or(Poco_cb* pcb)
/*****************************************************************************
 * a logical-OR-expression: every binary operator.
 ****************************************************************************/
{
	return pp_binary(pcb, 1);
}

static long pp_conditional(Poco_cb* pcb);

static long parse_pp_conditional(Poco_cb* pcb)
/*****************************************************************************
 * cond ? a : b, right-associative as in C.  both arms are parsed; the
 * evaluator has no side effects, so only the selected value matters.
 ****************************************************************************/
{
	long cond;
	long a;
	long b;

	cond = pp_log_or(pcb);
	if (!pp_token(pcb)) {
		return cond;
	}
	if (pcb->pp_eval_ttype != '?') {
		pcb->pp_eval_reuse = 1;
		return cond;
	}
	/* only the selected arm is evaluated: a division by zero in the other
	 * is no error */
	pcb->pp_eval_skipped += cond == 0;
	a = pp_conditional(pcb);
	pcb->pp_eval_skipped -= cond == 0;
	PO_CHECK_ABORT(pcb, 0);
	if (!pp_token(pcb) || pcb->pp_eval_ttype != ':') {
		pp_say_fatal(pcb, "missing : in ?: expression");
		PO_CHECK_ABORT(pcb, 0);
	}
	pcb->pp_eval_skipped += cond != 0;
	b = pp_conditional(pcb);
	pcb->pp_eval_skipped -= cond != 0;
	return cond ? a : b;
}

static long pp_conditional(Poco_cb* pcb)
/*****************************************************************************
 * a conditional expression, one level deeper in the #if expression nesting
 * count: the evaluator recurses here for each parenthesised sub-expression
 * and each ?: operand.
 ****************************************************************************/
{
	long value;

	if (!po_enter_nesting(pcb, PO_NEST_PP_EXPRESSION)) {
		return 0;
	}
	value = parse_pp_conditional(pcb);
	po_leave_nesting(pcb, PO_NEST_PP_EXPRESSION);
	return value;
}

static long pp_exp(Poco_cb* pcb)
/*****************************************************************************
 *
 ****************************************************************************/
{
	return (pp_conditional(pcb));
}

long po_pp_eval(Poco_cb* pcb, char* line, char* buf)
/*****************************************************************************
 *
 ****************************************************************************/
{
	/* null expression evaluates to zero  */
	if (NULL == tokenize_word(line, buf, NULL, NULL, &pcb->pp_eval_ttype, true)) {
		return 0;
	}

	pcb->pp_eval_reuse = 0;
	pcb->pp_eval_skipped = 0;
	pcb->pp_eval_lbuf = line;
	pcb->pp_eval_tok = buf;
	return (pp_exp(pcb));
}
