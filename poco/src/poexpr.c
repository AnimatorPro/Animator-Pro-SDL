/*******************************************************************************
 * poexpr.c - Expression parser.
 * The recursive descent expression evaluator: primaries, unary and binary
 * operators, casts, sizeof, assignment forms and the numeric/boolean type
 * coercions they need.  Split out of poco.c.
 ******************************************************************************/

#include "poco_internal.h"
#include "bop.h"
#include "code.h"
#include "declare.h"
#include "fold.h"
#include "funccall.h"
#include "pocmemry.h"
#include "pocotype.h"
#include "postring.h"
#include "potokface.h"
#include "povar.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* internal predeclarations */

static void get_prec1(Poco_cb* pcb, Exp_frame* e);
static void assign_after_value(Poco_cb* pcb, Exp_frame* e, Symbol* var);
static bool get_conditional_expression(Poco_cb* pcb, Exp_frame* e);
static void get_unary_operand(Poco_cb* pcb, Exp_frame* e);

/* table to convert from expression type to variable type */
static const SHORT inv_ido[] = {
	TYPE_INT,
	TYPE_LONG,
	TYPE_DOUBLE,
	TYPE_POINTER,
};

/******* MODULE EXPRESSION ************/
/* Here we've got the really recursive part of the recursive descent
   parser - the expression evaluatior */

/*****************************************************************************
 * init a pre-allocated expression frame.
 ****************************************************************************/
void po_init_expframe(Poco_cb* pcb, Exp_frame* e)
{
	poco_zero_bytes(e, sizeof(*e));
	e->pure_const = true;
	po_init_code_buf(pcb, &e->ecd);  /* The right value of expression */
	po_init_code_buf(pcb, &e->left); /* The left value of expression */
	e->ctc.comp = e->ctc_comp;       /* e->ctc - the expression type */
	e->ctc.sdims = e->ctc_dims;
	e->ctc.comp_alloc = MAX_TYPE_COMPS;
}

/*****************************************************************************
 * allocate and init a new expression frame.
 ****************************************************************************/
Exp_frame* po_new_expframe(Poco_cb* pcb)
{
	Exp_frame* new;

	new = po_cache_malloc(pcb, &pcb->expf_cache);
	po_init_expframe(pcb, new);
	return new;
}

/*****************************************************************************
 * free the code buffers from an expression frame.
 ****************************************************************************/
void po_trash_expframe(Poco_cb* pcb, Exp_frame* e)
{
	po_trash_code_buf(pcb, &e->ecd);
	po_trash_code_buf(pcb, &e->left);
}

/*****************************************************************************
 * free an expression frame allocated earlier.
 ****************************************************************************/
void po_dispose_expframe(Poco_cb* pcb, Exp_frame* e)
{
	po_trash_expframe(pcb, e);
	po_freemem(e);
}

/*****************************************************************************
 * ensure an expression is floating point or int, if not, complain and die.
 ****************************************************************************/
SHORT po_force_num_exp(Poco_cb* pcb, Type_info* ti)
{
	SHORT nt;

	nt = ti->ido_type;
	if (!po_ido_table[nt].is_num) {
		po_expecting_got(pcb, "numeric expression");
		return (-1);
	}
	return (nt);
}

/*****************************************************************************
 * ensure an expression is int, if not, complain and die.
 ****************************************************************************/
SHORT po_force_int_exp(Poco_cb* pcb, Type_info* ti)
{
	SHORT nt;

	nt = ti->ido_type;
	if (!po_is_int_ido(nt)) {
		po_expecting_got(pcb, "integer expression");
		return (-1);
	}
	return (nt);
}

/*****************************************************************************
 * ensure an expression is either numeric or pointer, if not, complain and die.
 ****************************************************************************/
SHORT po_force_ptr_or_num_exp(Poco_cb* pcb, Type_info* ti)
{
	SHORT nt;

	nt = ti->ido_type;
	if (!po_ido_table[nt].can_add) {
		po_expecting_got(pcb, "numeric expression or data pointer");
	}
	return (nt);
}

/*****************************************************************************
 * make a cast to upgrade an expression to a given type.
 ****************************************************************************/
static void upgrade_numerical_expression(Poco_cb* pcb, Exp_frame* e, SHORT ido_type)
{
	SHORT eido_type;

	eido_type = e->ctc.ido_type;
	if (ido_type != eido_type) {
		switch (ido_type) {
			case IDO_CPT:
			case IDO_VPT:
			case IDO_POINTER: {
				switch (eido_type) {
					case IDO_POINTER:
						break;
					default:
						po_say_fatal(pcb, "cannot do pointer<->number conversion");
						PO_CHECK_ABORT_VOID(pcb);
						break;
				}
			} break;
			case IDO_INT:
				switch (eido_type) {
					case IDO_LONG:
						po_code_op(pcb, &e->ecd, OP_LONG_TO_INT);
						goto upgrade_type;
					case IDO_DOUBLE:
						po_code_op(pcb, &e->ecd, OP_DOUBLE_TO_INT);
						goto upgrade_type;
				}
				break;
			case IDO_LONG:
				switch (eido_type) {
					case IDO_INT:
						po_code_op(pcb, &e->ecd, OP_INT_TO_LONG);
						goto upgrade_type;
					case IDO_DOUBLE:
						po_code_op(pcb, &e->ecd, OP_DOUBLE_TO_LONG);
						goto upgrade_type;
				}
				break;
			case IDO_DOUBLE:
				switch (eido_type) {
					case IDO_INT:
						po_code_op(pcb, &e->ecd, OP_INT_TO_DOUBLE);
						goto upgrade_type;
					case IDO_LONG:
						po_code_op(pcb, &e->ecd, OP_LONG_TO_DOUBLE);
						goto upgrade_type;
				}
				break;
		}
	}
	return;
upgrade_type:
	e->ctc.comp[0] = inv_ido[ido_type];
	e->ctc.ido_type = ido_type;
	po_fold_const(pcb, e);
}

/*****************************************************************************
 * reduce an expression to its C truth value: an int that is zero exactly when
 * the expression compares equal to zero.  an int is left as it is; other
 * types are compared with a zero of their own type, so 0.5, 1L<<40 and a
 * pointer whose low bits are zero are all true.  this is what if, while, do,
 * for, &&, || and ! test.
 ****************************************************************************/
void po_coerce_to_boolean(Poco_cb* pcb, Exp_frame* e)
{
	switch (e->ctc.ido_type) {
		case IDO_INT:
			/* a char or short is already an int on the stack: only its
			 * type changes, so !c, c && d and c || d are ints */
			if (e->ctc.comp_count == 1 && e->ctc.comp[0] != TYPE_INT) {
				po_set_base_type(pcb, &e->ctc, TYPE_INT, 0, NULL);
			}
			return;
		case IDO_LONG:
			po_code_long(pcb, &e->ecd, OP_LCON, 0L);
			po_code_op(pcb, &e->ecd, OP_LNE);
			break;
		case IDO_DOUBLE:
			po_code_double(pcb, &e->ecd, OP_DCON, 0.0);
			po_code_op(pcb, &e->ecd, OP_DNE);
			break;
		case IDO_POINTER:
			/* the same null pointer constant NULL compiles to */
			po_code_popot(pcb, &e->ecd, OP_PCON, (void*)1, NULL, NULL);
			po_code_op(pcb, &e->ecd, OP_PNE);
			break;
		case IDO_CPT:
		case IDO_VPT:
			/* raw C pointers only exist as arguments to C functions; no
			 * comparison op takes one, so keep the old conversion. */
			po_code_op(pcb, &e->ecd, OP_LONG_TO_INT);
			break;
		default:
			po_say_fatal(pcb, "expecting boolean expression");
			PO_CHECK_ABORT_VOID(pcb);
			return;
	}
	po_set_base_type(pcb, &e->ctc, TYPE_INT, 0, NULL);
	po_fold_const(pcb, e);
}

/*****************************************************************************
 * make cast of expression to given type, if bad starting type, complain & die.
 ****************************************************************************/
void po_coerce_numeric_exp(Poco_cb* pcb, Exp_frame* e, SHORT ido_type)
{
	if (!po_ido_table[e->ctc.ido_type].is_num) {
		po_expecting_got(pcb, "numeric expression");
		return;
	}
	upgrade_numerical_expression(pcb, e, ido_type);
}

/*****************************************************************************
 * make a cast of an expression to a given type.
 ****************************************************************************/
void po_coerce_expression(Poco_cb* pcb, Exp_frame* e, Type_info* ti, bool recast)
{
	TypeComp *pstart_type, start_type;
	TypeComp end_type, *pend_type;
	int start_count, end_count;

	end_count = ti->comp_count;
	pend_type = ti->comp + end_count - 1;
	end_type = *pend_type;
	start_count = e->ctc.comp_count;
	pstart_type = e->ctc.comp + start_count - 1;
	start_type = *pstart_type;
	if (end_type == TYPE_STRUCT) {
		if (recast || start_count != 1 || start_type != TYPE_STRUCT || ti->sdims == NULL ||
			e->ctc.sdims == NULL || ti->sdims[0].pt != e->ctc.sdims[0].pt ||
			!po_types_same(ti, &e->ctc, 0)) {
			po_say_fatal(pcb, "structure type mismatch in assignment");
			PO_CHECK_ABORT_VOID(pcb);
		}
		return;
	}

	if (end_count == 1) {
#ifdef STRING_EXPERIMENT
		if (end_type == TYPE_STRING) {
			po_coerce_to_string_type(pcb, e, start_type, start_count);
		} else
#endif /* STRING_EXPERIMENT */
		/* Then (hopefully) it's a numerical type of some sort */
		{
			if (recast && start_count != 1) {
				po_say_fatal(pcb, "cannot recast pointer expression to numeric type");
			}
			PO_CHECK_ABORT_VOID(pcb);
			po_coerce_numeric_exp(pcb, e, ti->ido_type);
		}
	} else {
		switch (end_type) {
			case TYPE_ARRAY:
			case TYPE_POINTER:
				switch (start_type) {
					case TYPE_POINTER:
						break;
					case TYPE_CPT:
						po_code_op(pcb, &e->ecd, OP_CPT_TO_PPT);
						start_type = TYPE_POINTER;
						e->ctc.ido_type = IDO_POINTER;
						break;
					case TYPE_ARRAY:
						start_type = TYPE_POINTER;
						e->ctc.ido_type = IDO_POINTER;
						break;
					case TYPE_FUNCTION:
						start_type = TYPE_POINTER;
						pstart_type += 1;
						e->ctc.comp_count += 1;
						e->ctc.ido_type = IDO_POINTER;
						break;
#ifdef STRING_EXPERIMENT
					case TYPE_STRING:
						po_code_op(pcb, &e->ecd, OP_STRING_TO_PPT);
						*pstart_type++ = TYPE_CHAR; /* Convert type to (char *) */
						e->ctc.comp_count += 1;
						start_type = TYPE_POINTER;
						e->ctc.ido_type = IDO_POINTER;
						break;
#endif /* STRING_EXPERIMENT */
					default:
						goto WANT_POINTER;
				}
				break;
			case TYPE_CPT:
				switch (start_type) {
					case TYPE_CPT:
						break;
					case TYPE_POINTER:
					case TYPE_ARRAY:
						po_code_op(pcb, &e->ecd, OP_PPT_TO_CPT);
						start_type = TYPE_CPT; /* update expression type */
						e->ctc.ido_type = IDO_CPT;
						break;
					case TYPE_FUNCTION:
						po_code_op(pcb, &e->ecd, OP_PPT_TO_CPT);
						start_type = TYPE_CPT;
						pstart_type += 1;
						e->ctc.comp_count += 1;
						e->ctc.ido_type = IDO_CPT;
						break;
#ifdef STRING_EXPERIMENT
					case TYPE_STRING:
						/* Here were're almost certainly a parameter to a
						 * C function. */
						po_code_op(pcb, &e->ecd, OP_STRING_TO_CPT);
						*pstart_type++ = TYPE_CHAR; /* Convert type to (char *) */
						e->ctc.comp_count += 1;
						start_type = TYPE_CPT;
						e->ctc.ido_type = IDO_CPT;
						break;
#endif /* STRING_EXPERIMENT */
					default:
						goto WANT_POINTER;
				}
				break;
			default:
				goto WANT_POINTER;
		}
		*pstart_type = start_type;
		if (recast) {
			po_copy_type(pcb, ti, &e->ctc);
		} else if (!(ti->comp[0] == TYPE_VOID || e->ctc.comp[0] == TYPE_VOID)) {
			if (!po_types_same(ti, &e->ctc, 0)) {
#ifdef POCO_DEBUG_DUMP
				fprintf(pcb->t.err_file, "s is ");
				po_print_type(pcb, pcb->t.err_file, &e->ctc);
				fprintf(pcb->t.err_file, "\nd is ");
				po_print_type(pcb, pcb->t.err_file, ti);
				fprintf(pcb->t.err_file, "\n");
#endif
				po_say_fatal(pcb, "type mismatch in pointer evaluation");
				PO_CHECK_ABORT_VOID(pcb);
			}
		}
	}
	return;
WANT_POINTER: {
	if (recast) {
		po_say_fatal(pcb, "cannot recast numeric expression to pointer type");
		PO_CHECK_ABORT_VOID(pcb);
	} else {
		po_expecting_got(pcb, "pointer expression");
	}
}
}

/*****************************************************************************
 * get a primitive that is not parenthesised: a number, string, NULL or
 * variable.  kept out of po_get_prim() so that its frame is not on the
 * machine stack at every level of nested parentheses.
 ****************************************************************************/
static PO_NOINLINE void get_simple_prim(Poco_cb* pcb, Exp_frame* e)
{
	switch (pcb->t.toktype) {
		case TOK_INT: {
			po_code_int(pcb, &e->ecd, OP_ICON, pcb->curtoken->val.num);
			po_set_base_type(pcb, &e->ctc, TYPE_INT, 0, NULL);
			clear_code_buf(pcb, &e->left);
			break;
		}
		case TOK_LONG: {
			po_code_long(pcb, &e->ecd, OP_LCON, pcb->curtoken->val.num);
			po_set_base_type(pcb, &e->ctc, TYPE_LONG, 0, NULL);
			clear_code_buf(pcb, &e->left);
			break;
		}
		case TOK_DOUBLE: {
			po_code_double(pcb, &e->ecd, OP_DCON, pcb->curtoken->val.dnum);
			po_set_base_type(pcb, &e->ctc, TYPE_DOUBLE, 0, NULL);
			clear_code_buf(pcb, &e->left);
			break;
		}
		case PTOK_QUO: {
			/* ctoke_size, not strlen(), so a literal holding "\0" keeps its
			 * full extent. */
			po_code_popot(pcb, &e->ecd, OP_PCON, pcb->curtoken->val.string,
						  pcb->curtoken->val.string + pcb->curtoken->ctoke_size,
						  pcb->curtoken->val.string);
			po_set_base_type(pcb, &e->ctc, TYPE_CHAR, 0, NULL);
			po_append_type(pcb, &e->ctc, TYPE_POINTER, 0, NULL);
			clear_code_buf(pcb, &e->left);
			break;
		}
		case PTOK_NULL: {
			po_code_popot(pcb, &e->ecd, OP_PCON, (void*)1, NULL, NULL);
			po_set_base_type(pcb, &e->ctc, TYPE_VOID, 0, NULL);
			po_append_type(pcb, &e->ctc, TYPE_POINTER, 0, NULL);
			clear_code_buf(pcb, &e->left);
			break;
		}
		case PTOK_VAR: {
			po_use_var(pcb, e, e->var = pcb->curtoken->val.symbol);
			e->pure_const = false;
			break;
		}
		case PTOK_UNDEF: {
			po_undefined(pcb, pcb->curtoken->val.symbol->name);
			break;
		}
		default: {
			po_expecting_got(pcb, "a number, variable, or string");
			break;
		}
	}
}

/*****************************************************************************
 * get primitive - a number, variable, or expression in parenthesis
 ****************************************************************************/
void po_get_prim(Poco_cb* pcb, Exp_frame* e)
{
	PO_CHECK_ABORT_VOID(pcb);
	if (pcb->t.toktype != TOK_LPAREN) {
		get_simple_prim(pcb, e);
		return;
	}
	po_get_comma_expression(pcb, e);
	lookup_token(pcb);
	if (pcb->t.toktype != TOK_RPAREN) {
		po_say_fatal(pcb, "missing right parenthesis");
		PO_CHECK_ABORT_VOID(pcb);
	}
}

/*****************************************************************************
 * do precedence-1 right end operators. ('->'  '['  ']'  '.')
 ****************************************************************************/
static void get_prec1(Poco_cb* pcb, Exp_frame* e)
{
	SHORT ttype;

	PO_CHECK_ABORT_VOID(pcb);
	po_get_prim(pcb, e);
	for (;;) {
		PO_CHECK_ABORT_VOID(pcb);
		lookup_token(pcb);
		ttype = pcb->t.toktype;
		switch (ttype) {
			case '[':
				po_get_array(pcb, e);
				break;
			case '(':
				po_get_function(pcb, e);
				break;
			case '.':
				po_get_member(pcb, e);
				break;
			case TOK_ARROW:
				po_get_pmember(pcb, e);
				break;
			default:
				pushback_token(&pcb->t);
				return;
		}
		po_fold_const(pcb, e);
	}
}

/*****************************************************************************
 * code a sizeof(something) value.
 ****************************************************************************/
static PO_NOINLINE void use_sizeof(Poco_cb* pcb, Exp_frame* e)
{
	Exp_frame* vexp;
	long size = 0;

	vexp = po_new_expframe(pcb); /* not on the machine stack: sizeof nests */

	if (!po_is_next_token(pcb, TOK_LPAREN)) {
		get_unary_operand(pcb, vexp); /* no parens, we have sizeof unary_expression */
	} else {
		switch (po_lookahead_type(pcb)) /* lookahead to token after paren */
		{
			case PTOK_TYPE:
			case PTOK_USER_TYPE:

				po_get_typename(pcb, &vexp->ctc);
				break;

			default:

				get_unary_operand(pcb, vexp);
				break;
		}
	}

	size = po_get_type_size(&vexp->ctc);

	po_code_long(pcb, &e->ecd, OP_LCON, size);
	po_set_base_type(pcb, &e->ctc, TYPE_LONG, 0, NULL);

	clear_code_buf(pcb, &e->left);
	po_dispose_expframe(pcb, vexp);
}

/*****************************************************************************
 * decide whether a sizeof() is being handled.
 ****************************************************************************/
static void get_sizeof(Poco_cb* pcb, Exp_frame* e)
{
	if (pcb->t.toktype == PTOK_SIZEOF) {
		use_sizeof(pcb, e);
	} else {
		get_prec1(pcb, e);
	}
}

/*****************************************************************************
 * handle a recast.
 ****************************************************************************/
static PO_NOINLINE void get_cast(Poco_cb* pcb, Exp_frame* e)
{
	Itypi tip;
	Type_info* ti;

	pushback_token(&pcb->t);
	ti = po_typi_type(&tip);
	po_get_typename(pcb, ti);
	get_unary_operand(pcb, e);
	po_coerce_expression(pcb, e, ti, true);
	return;
}

/*****************************************************************************
 * code a constant value of 1 in a given type.
 ****************************************************************************/
static void code_one(Poco_cb* pcb, Code_buf* cb, Type_info* ti)
{
	switch (ti->ido_type) {
		case IDO_INT:
			po_code_int(pcb, cb, OP_ICON, 1);
			break;
		case IDO_LONG:
			po_code_long(pcb, cb, OP_LCON, 1L);
			break;
		case IDO_DOUBLE:
			po_code_double(pcb, cb, OP_DCON, (double)1.0);
			break;
		case IDO_POINTER:
			po_code_int(pcb, cb, OP_ICON, (int)po_get_subtype_size(pcb, ti));
			break;
	}
}

/*****************************************************************************
 * code a post-increment or post-decrement, depending of value of op_group.
 ****************************************************************************/
static void get_post_increment(Poco_cb* pcb, Exp_frame* e, const Op_type op_group[NUM_IDOS])
{
	Symbol* v;
	SHORT ido_type;

	if (any_code(pcb, &e->left)) {
		v = e->var;
		if ((ido_type = po_force_ptr_or_num_exp(pcb, &e->ctc)) >= 0) {
			po_code_op(pcb, &e->ecd, po_dupe_ops[ido_type]);
			code_one(pcb, &e->ecd, &e->ctc);
			po_code_op(pcb, &e->ecd, op_group[ido_type]);
			assign_after_value(pcb, e, v);
			po_code_op(pcb, &e->ecd, po_find_clean_op(pcb, &e->ctc));
			/* clear_code_buf(pcb, &e->left); */
		}
	} else {
		po_say_fatal(pcb, "trying to increment a non-variable");
		PO_CHECK_ABORT_VOID(pcb);
	}
}

/*****************************************************************************
 * code a pre-increment or pre-decrement, depending on value of op_group.
 ****************************************************************************/
static void get_pre_increment(Poco_cb* pcb, Exp_frame* e, const Op_type op_group[NUM_IDOS])
{
	Symbol* v;
	SHORT ido_type;

	get_unary_operand(pcb, e);
	if (any_code(pcb, &e->left)) {
		v = e->var;
		if ((ido_type = po_force_ptr_or_num_exp(pcb, &e->ctc)) >= 0) {
			code_one(pcb, &e->ecd, &e->ctc);
			po_code_op(pcb, &e->ecd, op_group[ido_type]);
			assign_after_value(pcb, e, v);
		}
	} else {
		po_say_fatal(pcb, "trying to increment a non-variable");
		PO_CHECK_ABORT_VOID(pcb);
	}
}

/*****************************************************************************
 * check for a dereference, call the coder routine if so.
 ****************************************************************************/
static void get_dereference(Poco_cb* pcb, Exp_frame* e)
{
	/* the operand's value is the address, so it need not be an lvalue:
	 * *&x, *"abc" and *(0, p) are all fine. */
	if (po_is_pointer(&e->ctc) || po_is_array(&e->ctc)) {
		e->ctc.comp_count -= 1;
		po_set_ido_type(&e->ctc);
		po_make_deref(pcb, e);
		return;
	}

	po_say_fatal(pcb, " '*' on non-pointer expression");
	PO_CHECK_ABORT_VOID(pcb);
}

/*****************************************************************************
 * code an address-of op.
 ****************************************************************************/
static PO_NOINLINE void get_address(Poco_cb* pcb, Exp_frame* e)
{
	Exp_frame* ex;

	ex = po_new_expframe(pcb); /* not on the machine stack: & nests */
	get_unary_operand(pcb, ex);
	if (!any_code(pcb, &ex->left)) {
		po_say_fatal(pcb, "trying to take address of non-variable");
		PO_CHECK_ABORT_VOID(pcb);
		goto OUT;
	}
	po_copy_type(pcb, &ex->ctc, &e->ctc);
	po_append_type(pcb, &e->ctc, TYPE_POINTER, 0, NULL);
	po_concatenate_code(pcb, &e->ecd, &ex->left);
	e->pure_const &= ex->pure_const;
	e->fold_failed |= ex->fold_failed;
	clear_code_buf(pcb, &e->left);
OUT:
	po_dispose_expframe(pcb, ex);
}

/*****************************************************************************
 * get the operand of a prefix operator, cast or sizeof: a unary expression
 * one level deeper in the unary nesting count.
 ****************************************************************************/
static void get_unary_operand(Poco_cb* pcb, Exp_frame* e)
{
	if (po_enter_nesting(pcb, PO_NEST_UNARY)) {
		po_get_unop_expression(pcb, e);
		po_leave_nesting(pcb, PO_NEST_UNARY);
	}
}

/*****************************************************************************
 * code a prefix operator (- ! ~ + * & ++ --) and its operand.  ttype is the
 * operator, the current token.
 ****************************************************************************/
static PO_NOINLINE void get_prefix_expression(Poco_cb* pcb, Exp_frame* e, SHORT ttype)
{
	TypeComp t1;
	const Op_type* op_group;
	int fok = false; /* float ok? */
	int temp;

	if (ttype == '-') {
		get_unary_operand(pcb, e);
		op_group = po_neg_ops;
		fok = true;
	} else if (ttype == '!') {
		/* as in C: !e is (e == 0) for any scalar e, and an int */
		get_unary_operand(pcb, e);
		PO_CHECK_ABORT_VOID(pcb);
		po_coerce_to_boolean(pcb, e);
		PO_CHECK_ABORT_VOID(pcb);
		po_code_op(pcb, &e->ecd, OP_INOT);
		po_fold_const(pcb, e);
		clear_code_buf(pcb, &e->left);
		return;
	} else if (ttype == '~') {
		get_unary_operand(pcb, e);
		op_group = po_comp_ops;
	} else if (ttype == '+') {
		get_unary_operand(pcb, e);
		op_group = NULL;
	} else if (ttype == '*') {
		get_unary_operand(pcb, e);
		get_dereference(pcb, e);
		return;
	} else if (ttype == '&') {
		get_address(pcb, e);
		return;
	} else if (ttype == TOK_PLUS_PLUS) {
		get_pre_increment(pcb, e, po_add_ops);
		return;
	} else {
		get_pre_increment(pcb, e, po_sub_ops);
		return;
	}

	t1 = temp = po_force_num_exp(pcb, &e->ctc);
	if (temp < 0) {
		return;
	}
	if (op_group != NULL) {
		if ((t1 == IDO_DOUBLE) && !fok) {
			po_say_fatal(pcb, "~ operator can't be used with floats or doubles");
			PO_CHECK_ABORT_VOID(pcb);
			return;
		}
		po_code_op(pcb, &e->ecd, op_group[t1]);
		po_fold_const(pcb, e);
	}
	/* -c, ~c and +c are ints, as in C */
	po_promote_integer(pcb, &e->ctc);
	clear_code_buf(pcb, &e->left);
}

/*****************************************************************************
 * get signed primitive - a primitive with optional preceeding unary op.
 ****************************************************************************/
void po_get_unop_expression(Poco_cb* pcb, Exp_frame* e)
{
	PO_CHECK_ABORT_VOID(pcb);
	SHORT ttype;
	SHORT ntype;

	if (!po_need_token(pcb)) {
		return;
	}

	ttype = pcb->t.toktype;
	ntype = po_lookahead_type(pcb);

	switch (ttype) {
		case '-':
		case '!':
		case '~':
		case '+':
		case '*':
		case '&':
		case TOK_PLUS_PLUS:
		case TOK_MINUS_MINUS:
			get_prefix_expression(pcb, e, ttype);
			return;
	}
	if (ttype == TOK_LPAREN && (ntype == PTOK_TYPE || ntype == PTOK_USER_TYPE)) {
		get_cast(pcb, e);
		return;
	}
	get_sizeof(pcb, e);
	if (po_need_token(pcb)) {
		if (pcb->t.toktype == TOK_PLUS_PLUS) {
			get_post_increment(pcb, e, po_add_ops);
		} else if (pcb->t.toktype == TOK_MINUS_MINUS) {
			get_post_increment(pcb, e, po_sub_ops);
		} else {
			pushback_token(&pcb->t);
		}
	}
}

/*****************************************************************************
 * code an assignment of an expression value.
 ****************************************************************************/
static void assign_after_value(Poco_cb* pcb, Exp_frame* e, Symbol* var)
{
	if (e->left_complex) {
		po_concatenate_code(pcb, &e->ecd, &e->left);
		po_code_op(pcb, &e->ecd, po_ind_op(pcb, &e->ctc));
	} else {
		po_code_int(pcb, &e->ecd, po_find_assign_op(pcb, var, &e->ctc), e->doff);
	}
	e->includes_assignment++;
}

/*****************************************************************************
 * drive process of coding an assignment.
 *****************************************************************************/
static void make_assign(Poco_cb* pcb, Exp_frame* e, Exp_frame* val_exp, Symbol* var)
{
	TypeComp obase = e->ctc.comp[0];
	long struct_size;

	po_coerce_expression(pcb, val_exp, &e->ctc, false);
	if (e->ctc.ido_type == IDO_STRUCT) {
		struct_size = po_get_type_size(&e->ctc);
		if (struct_size <= 0 || !any_code(pcb, &e->left)) {
			po_say_fatal(pcb, "invalid structure assignment target");
			PO_CHECK_ABORT_VOID(pcb);
			return;
		}
		/* Ordinary struct lvalues and native struct-return temps both travel as
		 * bounded addresses.  Retain one source address so the assignment still
		 * has the usual expression value after OP_COPY consumes its operands. */
		if (any_code(pcb, &val_exp->left)) {
			clear_code_buf(pcb, &val_exp->ecd);
			po_copy_code(pcb, &val_exp->left, &val_exp->ecd);
		}
		po_concatenate_code(pcb, &e->ecd, &val_exp->ecd);
		po_code_op(pcb, &e->ecd, OP_PDUPE);
		po_concatenate_code(pcb, &e->ecd, &e->left);
		po_code_long(pcb, &e->ecd, OP_COPY, struct_size);
		clear_code_buf(pcb, &e->left);
		e->includes_assignment++;
		e->includes_assignment += val_exp->includes_assignment;
		e->includes_function += val_exp->includes_function;
		e->pure_const &= val_exp->pure_const;
		e->fold_failed |= val_exp->fold_failed;
		return;
	}
	po_concatenate_code(pcb, &e->ecd, &val_exp->ecd);
	e->ctc.comp[0] = obase;
	assign_after_value(pcb, e, var);
	clear_code_buf(pcb, &e->left);
	e->includes_assignment += val_exp->includes_assignment;
	e->includes_function += val_exp->includes_function;
	e->pure_const &= val_exp->pure_const;
	e->fold_failed |= val_exp->fold_failed;
}

/*****************************************************************************
 * drive process of getting an expression after '=' and coding the assign.
 *
 *	if this is called from the variable init parser, and the variable's
 *	storage class is static, then the expression must be a constant.  we
 *	have to check for const-ness before doing the make_assign(), since it
 *	adds code to the buffer which makes the expression look non-constant.
 *	if the pure_const flag in the expression is true, we're in fine shape,
 *	but if it's false, it could be because of taking the address of a static
 *	data item.	taking such an address is constant in terms of init
 *	expressions, but not in terms of constant-folding, so we have a special
 *	routine (in fold.c) for checking a !pure_const expression to see if it
 *	qualifies as constant for an init expression.
 ****************************************************************************/
PO_NOINLINE bool po_assign_after_equals(Poco_cb* pcb, Exp_frame* e, Symbol* var,
										bool must_be_init_constant)
{
	Exp_frame val_eee;

	po_init_expframe(pcb, &val_eee);
	po_get_expression(pcb, &val_eee);

	if (must_be_init_constant) {
		if (!val_eee.pure_const && po_need_foldable(pcb, &val_eee)) {
			if (!po_is_static_init_const(pcb, &val_eee.ecd)) {
				po_say_fatal(pcb, "constant expression required for static initializer");
				PO_CHECK_ABORT(pcb, false);
			}
		}
	}

	make_assign(pcb, e, &val_eee, var);
	po_trash_expframe(pcb, &val_eee);
	return true;
}

/*****************************************************************************
 * code a '+=' type op (eg, *= <<=, etc).
 ****************************************************************************/
static PO_NOINLINE void plus_equals(Poco_cb* pcb, Exp_frame* e, Symbol* var,
									const Op_type op_group[NUM_IDOS],
									SHORT (*enforcer)(Poco_cb* pcb, Type_info* ti))
{
	Exp_frame val_eee;
	int is_pt = po_is_pointer(&e->ctc);

	po_init_expframe(pcb, &val_eee);
	po_get_expression(pcb, &val_eee);
	if ((*enforcer)(pcb, &e->ctc) < 0) {
		goto TRASH;
	}
	if (is_pt) {
		po_coerce_numeric_exp(pcb, &val_eee, IDO_INT);
		po_code_elsize(pcb, &val_eee, po_get_subtype_size(pcb, &e->ctc));
		if (val_eee.ctc.ido_type != IDO_INT) {
			po_coerce_numeric_exp(pcb, &val_eee, IDO_INT);
			po_fold_const(pcb, e);
		}
		po_code_op(pcb, &val_eee.ecd, op_group[e->ctc.ido_type]);
		po_concatenate_code(pcb, &e->ecd, &val_eee.ecd);
		e->fold_failed |= val_eee.fold_failed;
		assign_after_value(pcb, e, var);
	} else {
		po_coerce_numeric_exp(pcb, &val_eee, e->ctc.ido_type);
		po_code_op(pcb, &val_eee.ecd, op_group[e->ctc.ido_type]);
		make_assign(pcb, e, &val_eee, var);
	}
TRASH:
	po_trash_expframe(pcb, &val_eee);
}

/*****************************************************************************
 * true for '=' and the compound assignment tokens.
 ****************************************************************************/
static bool is_assignment_token(SHORT toktype)
{
	switch (toktype) {
		case '=':
		case TOK_PLUS_EQUALS:
		case TOK_MINUS_EQUALS:
		case TOK_DIV_EQUALS:
		case TOK_MUL_EQUALS:
		case TOK_MOD_EQUALS:
		case TOK_LSHIFT_EQUALS:
		case TOK_RSHIFT_EQUALS:
		case TOK_AND_EQUALS:
		case TOK_OR_EQUALS:
		case TOK_XOR_EQUALS:
			return true;
	}
	return false;
}

/*****************************************************************************
 * spell a type the way C would for a diagnostic: "int", "char *",
 * "int () *".  truncated to fit size.
 ****************************************************************************/
static void describe_type(const Type_info* ti, char* buf, size_t size)
{
	size_t used = 0;
	int i;

	buf[0] = 0;
	for (i = 0; i < ti->comp_count; i++) {
		const char* part;
		int n;

		switch (ti->comp[i]) {
			case TYPE_CHAR:
				part = "char";
				break;
			case TYPE_UCHAR:
				part = "unsigned char";
				break;
			case TYPE_SHORT:
				part = "short";
				break;
			case TYPE_USHORT:
				part = "unsigned short";
				break;
			case TYPE_INT:
				part = "int";
				break;
			case TYPE_UINT:
				part = "unsigned int";
				break;
			case TYPE_LONG:
				part = "long";
				break;
			case TYPE_ULONG:
				part = "unsigned long";
				break;
			case TYPE_FLOAT:
				part = "float";
				break;
			case TYPE_DOUBLE:
				part = "double";
				break;
			case TYPE_VOID:
				part = "void";
				break;
			case TYPE_STRUCT:
				part = "struct";
				break;
#ifdef STRING_EXPERIMENT
			case TYPE_STRING:
				part = "String";
				break;
#endif /* STRING_EXPERIMENT */
			case TYPE_POINTER:
			case TYPE_CPT:
				part = "*";
				break;
			case TYPE_ARRAY:
				part = "[]";
				break;
			case TYPE_FUNCTION:
				part = "()";
				break;
			default:
				part = "?";
				break;
		}
		n = snprintf(buf + used, size - used, "%s%s", i == 0 ? "" : " ", part);
		if (n < 0 || (size_t)n >= size - used) {
			return;
		}
		used += (size_t)n;
	}
}

/*****************************************************************************
 * set dest to the type an operand of ?: has after the array-to-pointer and
 * function-to-pointer conversions.  dest must have its own comp/sdims space.
 ****************************************************************************/
static void decayed_type(Poco_cb* pcb, Type_info* src, Type_info* dest)
{
	TypeComp last;

	po_copy_type(pcb, src, dest);
	if (dest->comp_count < 2) {
		return;
	}
	last = dest->comp[dest->comp_count - 1];
	if (last == TYPE_ARRAY) {
		dest->comp[dest->comp_count - 1] = TYPE_POINTER;
		dest->sdims[dest->comp_count - 1].l = 0;
		po_set_ido_type(dest);
	} else if (last == TYPE_FUNCTION) {
		po_append_type(pcb, dest, TYPE_POINTER, 0, NULL);
	}
}

/*****************************************************************************
 * true when e is the null pointer constant NULL: a void pointer constant
 * coded as a single OP_PCON of a null pointer.
 ****************************************************************************/
static bool is_null_pointer_constant(Exp_frame* e)
{
	int op;
	Popot ppt;

	if (!e->pure_const || !po_is_void_ptr(&e->ctc) ||
		po_cbuf_code_size(&e->ecd) != (long)(OPY_SIZE + sizeof(Popot))) {
		return false;
	}
	memcpy(&op, e->ecd.code_buf, sizeof(op));
	memcpy(&ppt, OPTR(e->ecd.code_buf, OPY_SIZE), sizeof(ppt));
	return op == OP_PCON && ppt.pt == NULL;
}

/*****************************************************************************
 * bring the two arms of ?: to their common type (C11 6.5.15) and put that
 * type in result.  arithmetic arms take the usual arithmetic conversions;
 * pointer arms must be compatible, except that NULL takes the other arm's
 * type and a void pointer makes the result a void pointer; two void arms
 * give void.  anything else is a compile error naming both types.
 ****************************************************************************/
static PO_NOINLINE void unify_conditional_arms(Poco_cb* pcb, Exp_frame* a, Exp_frame* b,
											   Type_info* result)
{
	TypeComp da_comp[MAX_TYPE_COMPS], db_comp[MAX_TYPE_COMPS];
	Pt_long da_dims[MAX_TYPE_COMPS], db_dims[MAX_TYPE_COMPS];
	Type_info da = {0}, db = {0};
	Type_info* target;
	SHORT ida, idb;
	char aname[64], bname[64];

	da.comp = da_comp;
	da.sdims = da_dims;
	da.comp_alloc = MAX_TYPE_COMPS;
	db.comp = db_comp;
	db.sdims = db_dims;
	db.comp_alloc = MAX_TYPE_COMPS;
	decayed_type(pcb, &a->ctc, &da);
	decayed_type(pcb, &b->ctc, &db);
	PO_CHECK_ABORT_VOID(pcb);
	ida = da.ido_type;
	idb = db.ido_type;

	if (ida >= 0 && idb >= 0 && po_ido_table[ida].is_num && po_ido_table[idb].is_num) {
		SHORT common = ida > idb ? ida : idb;

		po_coerce_numeric_exp(pcb, a, common);
		po_coerce_numeric_exp(pcb, b, common);
		PO_CHECK_ABORT_VOID(pcb);
		po_set_base_type(pcb, result, inv_ido[common], 0, NULL);
		return;
	}
	if (ida == IDO_VOID && idb == IDO_VOID) {
		po_set_base_type(pcb, result, TYPE_VOID, 0, NULL);
		return;
	}
#ifdef STRING_EXPERIMENT
	if (ida == IDO_STRING && idb == IDO_STRING) {
		po_copy_type(pcb, &da, result);
		return;
	}
#endif /* STRING_EXPERIMENT */
	if (ida == IDO_STRUCT && idb == IDO_STRUCT) {
		po_say_fatal(pcb, "?: cannot select between structure values; select between pointers to them");
		PO_CHECK_ABORT_VOID(pcb);
	}
	if (ida == IDO_POINTER && idb == IDO_POINTER) {
		target = NULL;
		if (is_null_pointer_constant(a)) {
			target = &db;
		} else if (is_null_pointer_constant(b)) {
			target = &da;
		} else if (po_is_void_ptr(&da)) {
			target = &da;
		} else if (po_is_void_ptr(&db)) {
			target = &db;
		} else if (po_types_same(&da, &db, 0)) {
			target = &da;
		}
		if (target != NULL) {
			po_coerce_expression(pcb, a, target, false);
			PO_CHECK_ABORT_VOID(pcb);
			po_coerce_expression(pcb, b, target, false);
			PO_CHECK_ABORT_VOID(pcb);
			po_copy_type(pcb, target, result);
			return;
		}
	}
	describe_type(&da, aname, sizeof(aname));
	describe_type(&db, bname, sizeof(bname));
	po_say_fatal(pcb, "incompatible operand types for ?: '%s' and '%s'", aname, bname);
	PO_CHECK_ABORT_VOID(pcb);
}

/*****************************************************************************
 * code e ? a : b into e, where e holds the parsed condition.
 *
 *	e; BEQ else; a; BRA end; else: b; end:
 *
 * a constant condition selects its arm here: the other arm has been parsed
 * and type-checked but none of its code is kept, so the result is constant
 * whenever the selected arm is.  the result is never an lvalue.
 ****************************************************************************/
/* (not inlined, nor is unify_conditional_arms(): their locals would join
 * get_conditional_operands()' frame at every level of a ?: chain) */
static PO_NOINLINE void code_conditional(Poco_cb* pcb, Exp_frame* e, Exp_frame* a, Exp_frame* b)
{
	Exp_frame* chosen = NULL;
	long skip, to_end;

	/* the condition is read before e takes the result type */
	if (e->pure_const) {
		chosen = po_eval_const_expression(pcb, e) ? a : b;
		PO_CHECK_ABORT_VOID(pcb);
	}
	unify_conditional_arms(pcb, a, b, &e->ctc);
	PO_CHECK_ABORT_VOID(pcb);
	clear_code_buf(pcb, &e->left);
	e->var = NULL;
	e->doff = 0;
	e->left_complex = false;

	if (chosen != NULL) {
		clear_code_buf(pcb, &e->ecd);
		po_concatenate_code(pcb, &e->ecd, &chosen->ecd);
		e->pure_const = chosen->pure_const;
		e->fold_failed = chosen->fold_failed; /* the other arm is never evaluated */
		e->includes_function = chosen->includes_function;
		e->includes_assignment = chosen->includes_assignment;
		return;
	}

	skip = po_code_int(pcb, &e->ecd, OP_BEQ, 0);
	po_concatenate_code(pcb, &e->ecd, &a->ecd);
	to_end = po_code_int(pcb, &e->ecd, OP_BRA, 0);
	po_int_fixup(&e->ecd, skip, po_cbuf_code_size(&e->ecd) - skip);
	po_concatenate_code(pcb, &e->ecd, &b->ecd);
	po_int_fixup(&e->ecd, to_end, po_cbuf_code_size(&e->ecd) - to_end);
	e->pure_const = false;
	e->fold_failed |= a->fold_failed | b->fold_failed;
	e->includes_function += a->includes_function + b->includes_function;
	e->includes_assignment += a->includes_assignment + b->includes_assignment;
}

/*****************************************************************************
 * parse the rest of a conditional-expression whose condition, already in e,
 * is followed by '?':
 *
 *	expression : conditional-expression
 *
 * the middle operand is a full comma expression (one level deeper in the
 * expression nesting count); the third recurses into
 * get_conditional_expression(), one level deeper in the ?: count, which makes
 * ?: right-associative.
 ****************************************************************************/
static PO_NOINLINE void get_conditional_operands(Poco_cb* pcb, Exp_frame* e)
{
	Exp_frame* a;
	Exp_frame* b;

	po_coerce_to_boolean(pcb, e);
	PO_CHECK_ABORT_VOID(pcb);

	a = po_new_expframe(pcb);
	b = po_new_expframe(pcb);
	po_get_comma_expression(pcb, a);
	if (!pcb->compile_aborted) {
		lookup_token(pcb);
		if (pcb->t.toktype != ':') {
			po_expecting_got(pcb, "':' in conditional expression");
		}
	}
	if (po_enter_nesting(pcb, PO_NEST_CONDITIONAL)) {
		get_conditional_expression(pcb, b);
		po_leave_nesting(pcb, PO_NEST_CONDITIONAL);
	}
	if (!pcb->compile_aborted) {
		code_conditional(pcb, e, a, b);
	}
	po_dispose_expframe(pcb, a);
	po_dispose_expframe(pcb, b);
}

/*****************************************************************************
 * parse a conditional-expression into e:
 *
 *	logical-OR-expression [ ? expression : conditional-expression ]
 *
 * returns true when a ?: was parsed, so the result is not an lvalue.
 ****************************************************************************/
static bool get_conditional_expression(Poco_cb* pcb, Exp_frame* e)
{
	po_get_binop_expression(pcb, e);
	PO_CHECK_ABORT(pcb, false);
	lookup_token(pcb);
	if (pcb->t.toktype != '?') {
		pushback_token(&pcb->t);
		return false;
	}
	get_conditional_operands(pcb, e);
	return true;
}

/*****************************************************************************
 * parse an assignment operator and its right-hand side, if one follows the
 * expression in e.
 ****************************************************************************/
static PO_NOINLINE void get_assignment(Poco_cb* pcb, Exp_frame* e)
{
	Symbol* var;

	if (any_code(pcb, &e->left)) {
		var = e->var;
		lookup_token(pcb);
		switch (pcb->t.toktype) {
			case TOK_PLUS_EQUALS:
				plus_equals(pcb, e, var, po_add_ops, po_force_ptr_or_num_exp);
				break;
			case TOK_MINUS_EQUALS:
				plus_equals(pcb, e, var, po_sub_ops, po_force_ptr_or_num_exp);
				break;
			case TOK_DIV_EQUALS:
				plus_equals(pcb, e, var, po_div_ops, po_force_num_exp);
				break;
			case TOK_MUL_EQUALS:
				plus_equals(pcb, e, var, po_mul_ops, po_force_num_exp);
				break;
			case TOK_MOD_EQUALS:
				plus_equals(pcb, e, var, po_mod_ops, po_force_int_exp);
				break;
			case TOK_LSHIFT_EQUALS:
				plus_equals(pcb, e, var, po_lshift_ops, po_force_int_exp);
				break;
			case TOK_RSHIFT_EQUALS:
				plus_equals(pcb, e, var, po_rshift_ops, po_force_int_exp);
				break;
			case TOK_AND_EQUALS:
				plus_equals(pcb, e, var, po_band_ops, po_force_int_exp);
				break;
			case TOK_OR_EQUALS:
				plus_equals(pcb, e, var, po_bor_ops, po_force_int_exp);
				break;
			case TOK_XOR_EQUALS:
				plus_equals(pcb, e, var, po_xor_ops, po_force_int_exp);
				break;
			case '=':
				/* oops, didn't mean to code that... */
				clear_code_buf(pcb, &e->ecd);
				po_assign_after_equals(pcb, e, var, false);
				break;
			default:
				pushback_token(&pcb->t);
				break;
		}
	}
}

/*****************************************************************************
 * parse an assignment-expression: a conditional-expression, or an lvalue,
 * an assignment operator and an assignment-expression.
 ****************************************************************************/
static void get_assignment_expression(Poco_cb* pcb, Exp_frame* e)
{
	if (get_conditional_expression(pcb, e)) {
		/* as in C, a ? b : c = d is not (a ? b : c) = d, and the third
		 * operand cannot take the assignment either. */
		lookup_token(pcb);
		if (is_assignment_token(pcb->t.toktype)) {
			po_say_fatal(pcb, "the result of ?: is not an lvalue");
			PO_CHECK_ABORT_VOID(pcb);
		}
		pushback_token(&pcb->t);
		return;
	}
	get_assignment(pcb, e);
}

/*****************************************************************************
 * drive the process of expression parsing and code generation.
 *
 * every sub-expression that nests - parentheses, call arguments, subscripts,
 * right-hand sides of assignments, ?: middle operands - comes through here,
 * one level deeper in the expression nesting count.
 ****************************************************************************/
void po_get_expression(Poco_cb* pcb, Exp_frame* e)
{
	if (po_enter_nesting(pcb, PO_NEST_EXPRESSION)) {
		get_assignment_expression(pcb, e);
		po_leave_nesting(pcb, PO_NEST_EXPRESSION);
	}
}

/*****************************************************************************
 * parse one more operand of a comma expression and make it e's value.  the
 * operand's frame comes from the frame cache rather than the machine stack,
 * since a comma operand can itself nest.
 ****************************************************************************/
static PO_NOINLINE void get_comma_operand(Poco_cb* pcb, Exp_frame* e)
{
	Exp_frame* ef;

	po_pop_off_result(pcb, e);
	ef = po_new_expframe(pcb);
	po_get_expression(pcb, ef);
	po_concatenate_code(pcb, &e->ecd, &ef->ecd);
	po_copy_type(pcb, &ef->ctc, &e->ctc);
	clear_code_buf(pcb, &e->left);
	e->var = NULL;
	e->left_complex = false;
	e->pure_const = false;
	/* both operands are evaluated: either may hold a constant that cannot be */
	e->fold_failed |= ef->fold_failed;
	e->includes_assignment += ef->includes_assignment;
	e->includes_function += ef->includes_function;
	po_dispose_expframe(pcb, ef);
}

/*****************************************************************************
 * parse the comma operator: evaluate each operand left to right, discarding
 * all but the last, whose type the whole expression takes.  the result is
 * neither an lvalue nor a constant expression.
 ****************************************************************************/
void po_get_comma_expression(Poco_cb* pcb, Exp_frame* e)
{
	po_get_expression(pcb, e);
	for (;;) {
		PO_CHECK_ABORT_VOID(pcb);
		lookup_token(pcb);
		if (pcb->t.toktype != ',') {
			pushback_token(&pcb->t);
			break;
		}
		get_comma_operand(pcb, e);
	}
}
