/*****************************************************************************
 *
 * funccall.c - Code generation routines for making a function call.
 *
 *	10/04/90	(Ian)
 *				Converted sprintf/po_say_fatal pairs to po_say_fatal w/formatting.
 *				Fixed reporting of not enough/too many params in function
 *				mk_function_call().  It used to report po_expecting_got type
 *				messages, now it reports not enough or too many parms.
 *	10/26/90	(Ian)
 *				Fixed a glitch in paramter counting/checking...we were
 *				ensuring that there were pcount-1 parms, now we ensure that
 *				there are pcount parms unless the last parm is an ellipsis,
 *				in which case pcount-1 parms are allowed.  (This bug was
 *				introduced in the 10/04/90 changes.)
 *	10/27/90	(Ian)
 *				Added handling of ANSI-type indirect function calls, such
 *				that "ptr()" is equivelent to "(*ptr)()".
 *	02/11/91	(Ian)
 *				Added variadic C-call support.
 *	06/27/26	(Codex)
 *				Replaced the retired stack count/byte-size transport with
 *				typed dynamic libffi variadic metadata.
 *	09/06/91	(Jim)
 *				Changed TYPE_NCPT to TYPE_CPT for parameters to library
 *				functions following the ellipsis.
 *				Made string-parameters get converted to TYPE_CPT's in
 *				that situation too.
 *				Changed OP_IPUSH+idot to a call to po_find_push_op().
 *	06/12/92	(Ian)
 *				Changed po_get_function() to clear the left code buffer
 *				after the call is generated.  Also, if the return value type
 *				of the function is TYPE_POINTER, we then code an OP_NOP into
 *				the left buffer.  The presence or abscence of code in the
 *				left buffer is the key used by other parts of the parser
 *				to determine whether we have an lvalue at any given point.
 *				The presence of the OP_NOP is enough to say that an lvalue
 *				is present, allowing a get_dereference() to work.  During
 *				the processing of get_dereference(), the call code we've
 *				built into the right buffer gets copied to the left buffer,
 *				replacing the OP_NOP with the code that actually generates
 *				the lvalue (the call).
 ****************************************************************************/

#include "poco_internal.h"
#include "code.h"
#include "pocmemry.h"
#include "pocotype.h"
#include "postring.h"

typedef struct ffi_vararg_type {
	struct ffi_vararg_type* next;
	IdoType ido_type;
} Ffi_vararg_type;

static int po_ffi_variadic_push_op(IdoType ido_type)
{
	switch (ido_type) {
		case IDO_INT:
			if (sizeof(int) == sizeof(int16_t)) {
				return OP_FFI_PUSH_SINT16;
			}
			if (sizeof(int) == sizeof(int32_t)) {
				return OP_FFI_PUSH_SINT32;
			}
			if (sizeof(int) == sizeof(int64_t)) {
				return OP_FFI_PUSH_SINT64;
			}
			break;
		case IDO_LONG:
			if (sizeof(long) == sizeof(int16_t)) {
				return OP_FFI_PUSH_SINT16;
			}
			if (sizeof(long) == sizeof(int32_t)) {
				return OP_FFI_PUSH_SINT32;
			}
			if (sizeof(long) == sizeof(int64_t)) {
				return OP_FFI_PUSH_SINT64;
			}
			break;
		case IDO_DOUBLE:
			return OP_FFI_PUSH_DOUBLE;
		case IDO_CPT:
			return OP_FFI_PUSH_POINTER;
		default:
			break;
	}
	return OP_BAD;
}

/*****************************************************************************
 * return the size in bytes of a parameter to a function.
 ****************************************************************************/
int po_get_param_size(Poco_cb* pcb, SHORT ido_type, bool allow_struct)
{
	int psize = 0; /* what an error returns; the compile is aborted */

	switch (ido_type) {
		case IDO_INT:
			psize = sizeof(int);
			break;
		case IDO_LONG:
			psize = sizeof(long);
			break;
		case IDO_DOUBLE:
			psize = sizeof(double);
			break;
		case IDO_POINTER:
			psize = sizeof(Popot);
			break;
		case IDO_CPT:
			psize = sizeof(void*);
			break;
		case IDO_STRUCT:
			if (!allow_struct) {
				po_say_fatal(pcb, "cannot pass structure by value to a Poco function");
				PO_CHECK_ABORT(pcb, 0);
				return 0;
			}
			/* The VM transports the bounded address; libffi receives a per-call copy. */
			psize = sizeof(Popot);
			break;
#ifdef STRING_EXPERIMENT
		case IDO_STRING:
			psize = sizeof(PoString);
			break;
#endif /* STRING_EXPERIMENT */
		case IDO_VPT:
			po_say_fatal(pcb, "missing '*' in parameter to function??");
			PO_CHECK_ABORT(pcb, 0);
			break;
		default:
			po_say_fatal(pcb, "cannot pass structure by value (perhaps missing '*'?)");
			PO_CHECK_ABORT(pcb, 0);
			break;
	}
	return (psize);
}

/*----------------------------------------------------------------------------
 * the arguments of a call, as mk_function_call() gathers them.
 *--------------------------------------------------------------------------*/
typedef struct call_args {
	Symbol* param; /* the parameter the next argument is for */
	SHORT expected_count;
	SHORT param_count;
	int param_size;
	int this_param_size;   /* the size of the last argument */
	Exp_frame* param_exps; /* the arguments, last first */
	Ffi_vararg_type* variadic_types;
	Ffi_vararg_type* variadic_tail;
} Call_args;

enum { ARG_NEXT, ARG_FAILED, ARG_TOO_FEW };

/*****************************************************************************
 * check and convert one parsed argument, exp, for parameter ca->param, and
 * read past the ',' after it.  returns ARG_NEXT to go on, ARG_FAILED when
 * the compile aborted, or ARG_TOO_FEW when ')' came while non-variadic
 * parameters remain.  kept out of mk_function_call() so that its frame is
 * not on the machine stack at every level of nested calls.
 ****************************************************************************/
static PO_NOINLINE int take_argument(Poco_cb* pcb, Func_frame* fff, Call_args* ca, Exp_frame* exp)
{
	Symbol* param = ca->param;

	if (param->flags & SFL_ELLIP) {
		// this is a variadic parameter
		if (fff->type == CFF_C) { /* ptr parms passed to c functions get un-poco-pointerized */
			if (po_is_pointer(&exp->ctc) || po_is_array(&exp->ctc)) {
				po_code_op(pcb, &exp->ecd, OP_PPT_TO_CPT);
				exp->ctc.comp[exp->ctc.comp_count - 1] = TYPE_CPT;
				exp->ctc.ido_type = IDO_CPT;
			}
#ifdef STRING_EXPERIMENT
			else if (po_is_string(&exp->ctc)) {
				po_code_op(pcb, &exp->ecd, OP_STRING_TO_CPT);
				exp->ctc.comp[0] = TYPE_CHAR;
				exp->ctc.comp[1] = TYPE_CPT;
				exp->ctc.ido_type = IDO_CPT;
			}
#endif /* STRING_EXPERIMENT */

			ca->this_param_size = po_get_param_size(pcb, exp->ctc.ido_type, false);
			Ffi_vararg_type* variadic_type = po_memalloc(pcb, sizeof(*variadic_type));
			if (variadic_type == NULL) {
				return ARG_FAILED;
			}
			variadic_type->next = NULL;
			variadic_type->ido_type = exp->ctc.ido_type;
			if (ca->variadic_tail == NULL) {
				ca->variadic_types = variadic_type;
			} else {
				ca->variadic_tail->next = variadic_type;
			}
			ca->variadic_tail = variadic_type;
		} else {
			/* A Poco function's variadic argument is pushed as its own
			 * type, so the call pops its own size. */
			ca->this_param_size = po_get_param_size(pcb, exp->ctc.ido_type, false);
		}
	} else {
		/* A C aggregate is represented on the VM stack by its bounded lvalue
		 * address.  po_ffi_call() copies the bytes into call-owned storage
		 * before handing the argument to libffi. */
		if (param->ti->ido_type == IDO_STRUCT) {
			if (fff->type != CFF_C || exp->ctc.ido_type != IDO_STRUCT ||
				!po_types_same(param->ti, &exp->ctc, 0) || param->ti->sdims == NULL ||
				exp->ctc.sdims == NULL || param->ti->sdims[0].pt != exp->ctc.sdims[0].pt ||
				!any_code(pcb, &exp->left)) {
				po_say_fatal(pcb, "structure argument type mismatch in call to '%s'", fff->name);
				return ARG_FAILED;
			}
			clear_code_buf(pcb, &exp->ecd);
			po_copy_code(pcb, &exp->left, &exp->ecd);
		} else {
			po_coerce_expression(pcb, exp, param->ti, false);
		}
		ca->this_param_size = po_get_param_size(pcb, exp->ctc.ido_type, fff->type == CFF_C);
	}

	++ca->param_count;
	ca->param_size += ca->this_param_size;

	if (!(param->flags & SFL_ELLIP)) {
		param = ca->param = param->link;
	}

	po_need_token(pcb);

	if (param != NULL) {
		if (param->flags & SFL_ELLIP) {
			if (pcb->t.toktype != ',') {
				if (pcb->t.toktype != ')') {
					po_expecting_got(pcb, ", or )");
				} else {
					pushback_token(&pcb->t);
				}
			}
		} else {
			if (pcb->t.toktype != ',') {
				if (pcb->t.toktype == ')') {
					return ARG_TOO_FEW;
				} else {
					po_expecting_got(pcb, ",");
				}
			}
		}
	} else {
		pushback_token(&pcb->t);
	}
	return ARG_NEXT;
}

/*****************************************************************************
 * with the arguments gathered, code the call into e.  returns false if the
 * compile aborted.
 ****************************************************************************/
static PO_NOINLINE bool finish_call(Poco_cb* pcb, Exp_frame* e, Func_frame* fff, Call_args* ca,
									bool too_few)
{
	Symbol* param = ca->param;
	SHORT expected_count = ca->expected_count;
	SHORT idot;
	bool is_cvarg_call = false;
	Exp_frame* exp;
	Ffi_vararg_type* variadic_types = ca->variadic_types;
	Code_buf callcode;

	if (!too_few) {
		if (param != NULL && (param->flags & SFL_ELLIP)) {
			--expected_count;
			if (fff->type == CFF_C) {
				is_cvarg_call = true;
			}
		}
		too_few = ca->param_count < expected_count;
	}
	if (too_few) {
		po_say_fatal(pcb, "not enough parameters in call to function '%s'", fff->name);
		PO_CHECK_ABORT(pcb, false);
	}

	if (pcb->t.toktype == ',') {
		po_say_fatal(pcb, "too many parameters in call to function '%s'", fff->name);
		PO_CHECK_ABORT(pcb, false);
	}

	po_eat_rparen(pcb);

	/* Ok, currently the parameters are (backwards) in the param_exps list and
		the function calling code is in e.	Must reorder things so parameters
		go first in e and then the calling code. */

	po_init_code_buf(pcb, &callcode);
	if (e->left_complex) {
		po_copy_code(pcb, &e->ecd, &callcode);
	}

	clear_code_buf(pcb, &e->ecd);

	exp = ca->param_exps;
	while (exp != NULL) {
		po_concatenate_code(pcb, &e->ecd, &exp->ecd);
		e->fold_failed |= exp->fold_failed;
		exp = exp->next;
	}

	if (is_cvarg_call) {
		/* The descriptor contains precisely the actual variadic arguments.
		 * It has no sentinel and no hidden stack metadata. */
		po_code_op(pcb, &e->ecd, OP_FFI_POP_ALL);
		for (; variadic_types != NULL; variadic_types = variadic_types->next) {
			const int op = po_ffi_variadic_push_op(variadic_types->ido_type);

			if (op == OP_BAD) {
				po_say_fatal(pcb, "unsupported C variadic argument promotion in call to '%s'",
							 fff->name);
				return false;
			}
			po_code_op(pcb, &e->ecd, op);
		}
	}

	po_concatenate_code(pcb, &e->ecd, &callcode);

	idot = e->ctc.ido_type;
	if (e->left_complex) {
		po_code_op(pcb, &e->ecd, OP_CALLI);
	} else {
		if (fff->type == CFF_C) {
			/* A host-provided native has no address until the loader resolves
			 * it, so its call sites carry the frame as their key; decoding an
			 * image rewrites that operand to the resolved function. */
			void* key = fff->host_provided && ((C_frame*)fff)->code_pt == NULL
							? (void*)fff
							: (void*)((C_frame*)fff)->code_pt;

			po_code_void_pt(pcb, &e->ecd, po_ccall_ops[idot], key);
		} else {
			po_code_void_pt(pcb, &e->ecd, OP_PCALL, fff);
		}
	}

	if (ca->param_size > 0) {
		po_code_int(pcb, &e->ecd, OP_ADD_STACK, ca->param_size);
	}

	if (idot != IDO_VOID) /* non-void type */
	{
		po_code_op(pcb, &e->ecd, po_find_push_op(pcb, &e->ctc));
	}

	e->includes_function = true;
	po_trash_code_buf(pcb, &callcode);
	return true;
}

/*****************************************************************************
 * generate code to push parms to stack and make call to function.
 ****************************************************************************/
static void mk_function_call(Poco_cb* pcb, Exp_frame* e, Func_frame* fff, SHORT ftype)
{
	Call_args ca = {0};
	Exp_frame* exp;
	int taken = ARG_NEXT;

	(void)ftype;
	ca.param = fff->parameters;
	ca.expected_count = fff->pcount;

	for (;;) {
		if (ca.param == NULL) {
			break;
		}
		if (po_is_next_token(pcb, TOK_RPAREN)) {
			break;
		}

		exp = po_new_expframe(pcb);
		exp->next = ca.param_exps;
		ca.param_exps = exp;
		po_get_expression(pcb, exp);
		if (pcb->compile_aborted) {
			/* a variadic parameter never advances, so only this ends the loop */
			goto OUT;
		}
		taken = take_argument(pcb, fff, &ca, exp);
		if (taken != ARG_NEXT) {
			break;
		}
	}
	if (taken == ARG_FAILED || !finish_call(pcb, e, fff, &ca, taken == ARG_TOO_FEW)) {
		return;
	}
OUT:
	while (ca.param_exps != NULL) {
		exp = ca.param_exps->next;
		po_dispose_expframe(pcb, ca.param_exps);
		ca.param_exps = exp;
	}
}

/*****************************************************************************
 * entry point from statement parsing.	find function, then code the call.
 *	upon entry, we've seen the opening paren of the function call, and
 *	the expression frame (e) already holds the code to access the symbol
 *	which is the name of the function.
 *
 * if we have a pointer to a function that wasn't explicitly dereferenced,
 * we code the dereference part first and adjust the expression type.
 * (allows function calls as either "(*ptr)()" or "ptr()".  in the former
 * case, the deref has already been coded, we handle the latter case here.)
 *
 ****************************************************************************/
static PO_NOINLINE Func_frame* called_function(Poco_cb* pcb, Exp_frame* e)
{
	Type_info* ti = &e->ctc;
	int end_type = ti->comp[ti->comp_count - 1];
	Func_frame* fuf;

	if (end_type == TYPE_POINTER && ti->comp_count > 2 &&
		ti->comp[ti->comp_count - 2] == TYPE_FUNCTION) {
		e->ctc.comp_count -= 1;
		end_type = ti->comp[ti->comp_count - 1];
		po_set_ido_type(&e->ctc);
		po_make_deref(pcb, e);
	}

	if (end_type != TYPE_FUNCTION) {
		po_say_fatal(pcb, "trying to call something that's not a function");
		return NULL;
	}

	fuf = ti->sdims[ti->comp_count - 1].pt;

	e->ctc.comp_count -= 1;
	po_set_ido_type(&e->ctc);
	return fuf;
}

static PO_NOINLINE void after_call(Poco_cb* pcb, Exp_frame* e)
{
	int end_type = e->ctc.comp[e->ctc.comp_count - 1];

	clear_code_buf(pcb, &e->left); /* if we had code in the left side, nuke  */
	e->left_complex = false;       /* it, we've now processed it into a call.*/

	if (end_type == TYPE_POINTER)          /* if function returns a pointer  */
	{                                      /* put a NOP into the left buffer,*/
		po_code_op(pcb, &e->left, OP_NOP); /* to signal we do have an lval.  */
	} /* if it gets deref'd the NOP gets*/
} /* replaced by the call code later*/

/*****************************************************************************
 * the call itself.  the work before and after the arguments is kept in
 * called_function() and after_call(), so that their frames are not on the
 * machine stack at every level of nested calls.
 ****************************************************************************/
void po_get_function(Poco_cb* pcb, Exp_frame* e)
{
	Func_frame* fuf = called_function(pcb, e);

	if (fuf != NULL) {
		mk_function_call(pcb, e, fuf, e->ctc.comp[e->ctc.comp_count - 1]);
		after_call(pcb, e);
	}
}
