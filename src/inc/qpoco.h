//
// Created by kiki on 2024-04-06.
//

#ifndef ANIMATOR_PRO_QPOCO_H
#define ANIMATOR_PRO_QPOCO_H

#include "stdtypes.h"

/* from qpoco.c */
void report_err_in_file(char* filename);
Errcode run_poco_stripped_environment(char* source_name);
Errcode qrun_poco(char* sourcename, bool edit_err);
Errcode compile_cl_poco(char* name);
Errcode do_cl_poco(char* name);
Errcode qrun_pocofile(char* poco_path, bool editable);
/* Call after a library function that may be a history barrier (load, reset,
 * resize): if it was, start a fresh undo entry for the rest of the run. */
void poco_undo_after_barrier(void);
void go_pgmn(void);
Errcode quse_poco();

/* from pocouser.c: a hook the requesters ask first, for tests.  kind is
 * PO_REQ_*; text is the formatted header (the prompt for a file, NULL for
 * Qcolor); buttons and count are Qchoice's buttons, Qmenu's choices or
 * Qlist's items (Qfile's: its button); path (path_size bytes) is Qfile's
 * starting path, and the answer goes there (Qstring's string likewise,
 * PO_REQ_STRING); number is Qnumber's value
 * (min .. max), and the answer goes there.  The hook returns -1 to show
 * the requester as usual, else the answer: Qchoice's button (1 up, 0
 * cancelled), Qquestion's 1 yes / 0 no, Qfile's, Qstring's and Qnumber's 1 chosen /
 * 0 cancelled, Qmenu's choice (1 up, 0 cancelled), Qlist's item plus 1
 * and Qcolor's colour plus 1 (0 cancelled); for Qtext any answer closes
 * it.  A Qnumber answer outside min .. max is clamped.  PO_REQ_SIZE is
 * Qsize: number is the width and number2 the height (min .. max each), the
 * answers go there and are clamped; 1 chosen, 0 cancelled. */
enum {
	PO_REQ_TEXT,
	PO_REQ_CHOICE,
	PO_REQ_QUESTION,
	PO_REQ_FILE,
	PO_REQ_MENU,
	PO_REQ_LIST,
	PO_REQ_COLOR,
	PO_REQ_NUMBER,
	PO_REQ_STRING,
	PO_REQ_SIZE
};

typedef struct po_request {
	int kind;
	const char* text;
	char** buttons;
	int count;
	char* path;
	int path_size;
	int* number;
	int min, max;
	int* number2;
} Po_request;

typedef int (*Po_requester_hook)(const Po_request* req, void* data);
void po_set_requester_hook(Po_requester_hook hook, void* data);
/* The hook's answer to req, or -1 when there is no hook or it asks for the
 * requester as usual. */
int po_requester_hook_answer(Po_request* req);

/* from qpocoed.c */
bool qedit_poco(long line, int cpos);

#endif  // ANIMATOR_PRO_QPOCO_H
