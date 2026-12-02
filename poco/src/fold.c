/*****************************************************************************
 *
 * fold.c - Evaluate constant expressions into simple constant values.
 *
 * Expressions containing only constants and operators are evaluated by
 * executing the expression on the po_run_ops() interpreter.
 *
 * (Note to self:  Hey, what happens if we get a RUNOPS error during the
 *	compile phase???  Does this have implications for the error handling
 *	logic?	Can it happen?)
 *
 * MAINTENANCE
 *	10/02/90	(Ian)
 *				Added po_eval_const_expression() routine as part of the
 *				support for handling enums.  This routine is very much like
 *				the po_fold_const() routine, except that it returns the value
 *				of the constant to the caller instead of generating code to
 *				put the constant on the stack at runtime.
 *				Right now, the routine is coded to handle only integer
 *				expresssions; it could be made to do any numeric type with
 *				a little work, if the need should arise.
 *	10/06/90	(Ian)
 *				Increased fold_stack from 2 to 16 times sizeof(double).
 *	05/12/92	(Ian)
 *				Added new routine po_is_static_init_const().
 ****************************************************************************/

#include "poco_internal.h"
#include "activation.h"
#include "bytecode_iter.h"
#include "code.h"
#include "pocotype.h"
#include "runops.h"
#include <string.h>

void po_fold_const(Poco_cb* pcb, Exp_frame* exp)
/*****************************************************************************
 * a little shell to run the interpreter on an expression's code_buf.
 ****************************************************************************/
{
	SHORT csize;
	Code_buf* cb;
	char fold_stack[16 * sizeof(double)] = {0};
	const Poco_program_code fold_code = {.stack_size = sizeof(fold_stack)};
	PocoActivation foldenv = {
		.code = &fold_code,
		.stack = fold_stack,
		.stack_size = sizeof(fold_stack),
	};

	//	printf("\nWant to fold_const this code (%d):\n", exp->pure_const);
	//	po_dump_codebuf(pcb, &exp->ecd);

	if (!exp->pure_const) {
		return;
	}

	cb = &exp->ecd;
	po_code_op(pcb, cb, OP_END);
	PO_CHECK_ABORT_VOID(pcb);
	if (Success > po_run_ops(&foldenv, cb->code_buf, NULL)) {
		/* As in C, a constant operand that cannot be evaluated (1 / 0) is
		 * an error only where it is evaluated: it may yet be an operand C
		 * never evaluates, a skipped && or || operand or the unselected arm
		 * of a constant ?:, which drops it.  Keep its code, no longer
		 * constant, and let a context that needs a constant report it
		 * (po_need_foldable()); anywhere else it runs as written. */
		po_backup_code(pcb, cb, sizeof(int));
		exp->pure_const = false;
		exp->fold_failed = true;
		return;
	}
	csize = po_get_type_size(&exp->ctc);
	clear_code_buf(pcb, cb);
	po_add_op(pcb, cb, po_con_ops[exp->ctc.ido_type],
			  fold_stack + sizeof(fold_stack) - csize - sizeof(void*), csize);

	//	printf("Did it, now it looks like:\n");
	//	po_dump_codebuf(pcb, &exp->ecd);
}

bool po_need_foldable(Poco_cb* pcb, Exp_frame* exp)
/*****************************************************************************
 * where a constant is required, report a constant operand that could not be
 * evaluated (po_fold_const()).  returns false when it reported one.
 ****************************************************************************/
{
	if (exp->fold_failed) {
		po_say_fatal(pcb, "cannot evaluate constant expression");
		return false;
	}
	return true;
}

int po_eval_const_expression(Poco_cb* pcb, Exp_frame* exp)
/*****************************************************************************
 * return the value of an integer constant expression.
 ****************************************************************************/
{
	Code_buf* cb;
	Errcode err;
	int value;
	char fold_stack[16 * sizeof(double)] = {0};
	const Poco_program_code fold_code = {.stack_size = sizeof(fold_stack)};
	PocoActivation foldenv = {
		.code = &fold_code,
		.stack = fold_stack,
		.stack_size = sizeof(fold_stack),
	};

	if (!exp->pure_const && po_need_foldable(pcb, exp)) {
		po_say_fatal(pcb, "integer constant expression required");
	}
	PO_CHECK_ABORT(pcb, 0);

	po_coerce_numeric_exp(pcb, exp, IDO_INT);

	cb = &exp->ecd;
	po_code_op(pcb, cb, OP_END);
	if (Success > (err = po_run_ops(&foldenv, cb->code_buf, NULL))) {
		pcb->global_err = err;
		po_say_fatal(pcb, "cannot evaluate constant expression");
		PO_CHECK_ABORT(pcb, 0);
	}

	/* the result is a whole int: reading it through the char buffer would
	 * keep only its first byte, making 256 false and an enum of 300 be 44. */
	memcpy(&value, fold_stack + sizeof(fold_stack) - sizeof(int) - sizeof(void*), sizeof(value));
	return value;
}

bool po_is_static_init_const(Poco_cb* pcb, Code_buf* cb)
/*****************************************************************************
 * return TRUE if code in buffer qualifies as purely constant by the rules
 * of static initializer expressions.
 ****************************************************************************/
{
	PoCodeIter iter;
	PoCodeIns ins;
	PoCodeIterStatus status;
	bool rv = true;

	(void)pcb;

	//	printf("\nTesting is_static_init_const on this code:\n");
	//	po_dump_codebuf(pcb, cb);

	po_code_iter_init(&iter, cb->code_buf, (long)(cb->code_pt - cb->code_buf));
	while ((status = po_code_iter_next(&iter, &ins)) != PO_CODE_ITER_END) {
		if (status != PO_CODE_ITER_OK || (ins.entry->op_flags & OFL_NOTCON)) {
			rv = false;
			break;
		}
	}

	//	printf("Result: %d\n\n", rv);

	return rv;
}
