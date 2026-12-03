// SPDX-License-Identifier: GPL-2.0-only
/*
 * simulate.c - kdality simulate subcommand.
 *
 * Dry-run interpreter that traces .kdc driver execution without a kernel.
 * Simulates register reads/writes to a virtual register file and prints
 * a step-by-step execution trace.
 *
 *   kdality simulate <file.kdc> [--trace] [--event <name>]
 *
 * This lets newcomers see what their driver does before compiling and
 * loading a kernel module.
 */

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../compiler/include/codegen.h"

/* ── Virtual register file ───────────────────────────────────────── */

#define MAX_VREGS 64
#define NAME_LEN 64

struct vreg {
	char name[NAME_LEN];
	unsigned long value;
};

struct sim_state {
	struct vreg regs[MAX_VREGS];
	int nregs;
	int trace;
	int step;
};

static unsigned long sim_reg_read(struct sim_state *s, const char *name)
{
	for (int i = 0; i < s->nregs; i++) {
		if (strcmp(s->regs[i].name, name) == 0) {
			if (s->trace)
				printf("  [%d] reg_read(%s) → 0x%lx\n",
				       s->step++, name, s->regs[i].value);
			return s->regs[i].value;
		}
	}
	/* Unknown register - create with zero */
	if (s->nregs < MAX_VREGS) {
		strncpy(s->regs[s->nregs].name, name, NAME_LEN - 1);
		s->regs[s->nregs].value = 0;
		s->nregs++;
	}
	if (s->trace)
		printf("  [%d] reg_read(%s) → 0x0 (new)\n", s->step++, name);
	return 0;
}

static void sim_reg_write(struct sim_state *s, const char *name,
			  unsigned long val)
{
	for (int i = 0; i < s->nregs; i++) {
		if (strcmp(s->regs[i].name, name) == 0) {
			if (s->trace)
				printf("  [%d] reg_write(%s, 0x%lx) "
				       "[was 0x%lx]\n",
				       s->step++, name, val, s->regs[i].value);
			s->regs[i].value = val;
			return;
		}
	}
	if (s->nregs < MAX_VREGS) {
		strncpy(s->regs[s->nregs].name, name, NAME_LEN - 1);
		s->regs[s->nregs].value = val;
		s->nregs++;
		if (s->trace)
			printf("  [%d] reg_write(%s, 0x%lx) [new]\n", s->step++,
			       name, val);
	}
}

/* msg is the literal as written, quotes included (the lexer keeps them):
 * one pair of quotes in the trace, none in the plain LOG line. */
static void sim_log(struct sim_state *s, const char *msg)
{
	size_t n = strlen(msg);
	int quoted = n >= 2 && msg[0] == '"' && msg[n - 1] == '"';

	if (s->trace)
		(void)printf("  [%d] log(%s%s%s)\n", s->step++,
			     quoted ? "" : "\"", msg, quoted ? "" : "\"");
	else if (quoted)
		(void)printf("  LOG: %.*s\n", (int)(n - 2), msg + 1);
	else
		(void)printf("  LOG: %s\n", msg);
}

/* ── Expression evaluator ────────────────────────────────────────── */

static const char *expr_reg_name(const kdal_ast_t *expr)
{
	if (!expr)
		return "?";
	const kdal_expr_node_t *e = (const kdal_expr_node_t *)expr;
	if (expr->type == KDAL_NODE_EXPR_REG_PATH)
		return e->u.path.parts[e->u.path.nparts - 1];
	if (expr->type == KDAL_NODE_EXPR_IDENT)
		return e->u.sval;
	return "?";
}

static unsigned long sim_eval(struct sim_state *s, const kdal_ast_t *expr);

/* wait(sig, ms), arm(timer, ms), cancel(timer) with their arguments */
static void sim_trace_call(struct sim_state *s, const kdal_ast_t *st)
{
	const char *name = st->type == KDAL_NODE_WAIT_STMT ? "wait" :
			   st->type == KDAL_NODE_ARM_STMT  ? "arm" :
							     "cancel";
	const kdal_ast_t *what = st->child;
	const kdal_ast_t *ms = what ? what->next : NULL;

	if (ms)
		(void)printf("  [%d] %s(%s, %lu)\n", s->step++, name,
			     expr_reg_name(what), sim_eval(s, ms));
	else
		(void)printf("  [%d] %s(%s)\n", s->step++, name,
			     expr_reg_name(what));
}

static unsigned long sim_eval(struct sim_state *s, const kdal_ast_t *expr)
{
	if (!expr)
		return 0;
	const kdal_expr_node_t *e = (const kdal_expr_node_t *)expr;
	unsigned long l, r, v;

	if (expr->type == KDAL_NODE_EXPR_LITERAL_INT)
		return (unsigned long)e->u.ival;
	if (expr->type == KDAL_NODE_EXPR_LITERAL_BOOL)
		return e->u.bval ? 1 : 0;
	if (expr->type == KDAL_NODE_EXPR_LITERAL_STR)
		return 0;
	if (expr->type == KDAL_NODE_EXPR_REG_PATH)
		return sim_reg_read(s, e->u.path.parts[e->u.path.nparts - 1]);
	if (expr->type == KDAL_NODE_EXPR_IDENT)
		return sim_reg_read(s, e->u.sval);
	if (expr->type == KDAL_NODE_EXPR_READ)
		return sim_reg_read(s, expr_reg_name(e->u.read_path));
	if (expr->type == KDAL_NODE_EXPR_BINOP) {
		l = sim_eval(s, e->u.binop.lhs);
		r = sim_eval(s, e->u.binop.rhs);
		if (e->u.binop.op == KDAL_BINOP_ADD)
			return l + r;
		if (e->u.binop.op == KDAL_BINOP_SUB)
			return l - r;
		if (e->u.binop.op == KDAL_BINOP_MUL)
			return l * r;
		if (e->u.binop.op == KDAL_BINOP_DIV)
			return r ? l / r : 0;
		if (e->u.binop.op == KDAL_BINOP_MOD)
			return r ? l % r : 0;
		if (e->u.binop.op == KDAL_BINOP_SHL)
			return l << r;
		if (e->u.binop.op == KDAL_BINOP_SHR)
			return l >> r;
		if (e->u.binop.op == KDAL_BINOP_AND)
			return l & r;
		if (e->u.binop.op == KDAL_BINOP_OR)
			return l | r;
		if (e->u.binop.op == KDAL_BINOP_XOR)
			return l ^ r;
		if (e->u.binop.op == KDAL_BINOP_EQ)
			return l == r;
		if (e->u.binop.op == KDAL_BINOP_NEQ)
			return l != r;
		if (e->u.binop.op == KDAL_BINOP_LT)
			return l < r;
		if (e->u.binop.op == KDAL_BINOP_LE)
			return l <= r;
		if (e->u.binop.op == KDAL_BINOP_GT)
			return l > r;
		if (e->u.binop.op == KDAL_BINOP_GE)
			return l >= r;
		if (e->u.binop.op == KDAL_BINOP_LAND)
			return l && r;
		if (e->u.binop.op == KDAL_BINOP_LOR)
			return l || r;
		return 0;
	}

	if (expr->type == KDAL_NODE_EXPR_UNOP) {
		v = sim_eval(s, e->u.unop.operand);
		if (e->u.unop.op == KDAL_UNOP_NEG)
			return (unsigned long)(-(long)v);
		if (e->u.unop.op == KDAL_UNOP_NOT)
			return !v;
		if (e->u.unop.op == KDAL_UNOP_INV)
			return ~v;
		return 0;
	}

	return 0;
}

/* ── AST statement interpreter ───────────────────────────────────── */

static void sim_exec(struct sim_state *s, const kdal_ast_t *stmt)
{
	for (const kdal_ast_t *st = stmt; st; st = st->next) {
		switch (st->type) {
		case KDAL_NODE_REG_WRITE_STMT: {
			const kdal_ast_t *target = st->child;
			const kdal_ast_t *value = target ? target->next : NULL;
			sim_reg_write(s, expr_reg_name(target),
				      sim_eval(s, value));
			break;
		}
		case KDAL_NODE_ASSIGN_STMT: {
			const kdal_ast_t *lhs = st->child;
			const kdal_ast_t *rhs = lhs ? lhs->next : NULL;
			sim_reg_write(s, expr_reg_name(lhs), sim_eval(s, rhs));
			break;
		}
		case KDAL_NODE_LET_STMT: {
			const kdal_ast_t *var = st->child;
			const kdal_ast_t *init = var ? var->next : NULL;
			unsigned long val = sim_eval(s, init);
			if (s->trace && var)
				printf("  [%d] let %s = 0x%lx\n", s->step++,
				       expr_reg_name(var), val);
			break;
		}
		case KDAL_NODE_LOG_STMT:
			if (st->child &&
			    st->child->type == KDAL_NODE_EXPR_LITERAL_STR) {
				const kdal_expr_node_t *e =
					(const kdal_expr_node_t *)st->child;
				sim_log(s, e->u.sval);
			} else {
				sim_log(s, "(dynamic)");
			}
			break;
		case KDAL_NODE_EMIT_STMT:
			if (s->trace)
				printf("  [%d] emit %s\n", s->step++,
				       expr_reg_name(st->child));
			break;
		case KDAL_NODE_WAIT_STMT:
		case KDAL_NODE_ARM_STMT:
		case KDAL_NODE_CANCEL_STMT:
			if (s->trace)
				sim_trace_call(s, st);
			break;
		case KDAL_NODE_RETURN_STMT:
			if (s->trace)
				printf("  [%d] return\n", s->step++);
			return;
		case KDAL_NODE_IF_STMT: {
			const kdal_ast_t *c = st->child;
			while (c) {
				unsigned long cond = sim_eval(s, c);
				const kdal_ast_t *body = c->next;
				if (cond && body) {
					sim_exec(s, body);
					break;
				}
				c = body ? body->next : NULL;
			}
			break;
		}
		case KDAL_NODE_FOR_STMT: {
			const kdal_ast_t *var = st->child;
			const kdal_ast_t *lo = var ? var->next : NULL;
			const kdal_ast_t *hi = lo ? lo->next : NULL;
			const kdal_ast_t *body = hi ? hi->next : NULL;
			unsigned long lo_val = sim_eval(s, lo);
			unsigned long hi_val = sim_eval(s, hi);
			for (unsigned long i = lo_val;
			     i <= hi_val && i <= lo_val + 10000; i++) {
				if (s->trace)
					printf("  [%d] for iteration %lu\n",
					       s->step++, i);
				sim_exec(s, body);
			}
			break;
		}
		default:
			if (st->child)
				sim_exec(s, st->child);
			break;
		}
	}
}

/* ── Handler name ────────────────────────────────────────────────── */

static const char *handler_label(const kdal_handler_node_t *h)
{
	switch (h->evt_type) {
	case KDAL_EVT_READ:
		return "read";
	case KDAL_EVT_WRITE:
		return "write";
	case KDAL_EVT_SIGNAL:
		return "signal";
	case KDAL_EVT_POWER:
		return "power";
	case KDAL_EVT_TIMEOUT:
		return "timeout";
	}
	return "unknown";
}

/* ── Simulate a parsed .kdc file ─────────────────────────────────── */

static int simulate_file(const char *path, const char *target_event, int trace)
{
	kdal_arena_t *arena = NULL;
	kdal_file_node_t *file = kdal_parse_file("simulate", path, &arena);

	if (!file)
		return 1;
	if (!file->driver) {
		fprintf(stderr, "simulate: no driver found in '%s'\n", path);
		kdal_arena_free(arena);
		return 1;
	}

	const kdal_driver_node_t *drv =
		(const kdal_driver_node_t *)file->driver;
	struct sim_state state;
	int found = 0;

	memset(&state, 0, sizeof(state));
	state.trace = trace;

	printf("=== KDAL Simulation: %s ===\n", path);
	printf("Driver: %s (device: %s)\n", drv->name,
	       drv->device_class ? drv->device_class : "?");

	/* Simulate probe handler */
	if (drv->probe && drv->probe->child) {
		if (!target_event || strcmp(target_event, "probe") == 0) {
			printf("\n── Simulating: probe ──\n");
			state.step = 0;
			sim_exec(&state, drv->probe->child);
			found = 1;
		}
	}

	/* Simulate remove handler */
	if (drv->remove && drv->remove->child) {
		if (!target_event || strcmp(target_event, "remove") == 0) {
			printf("\n── Simulating: remove ──\n");
			state.step = 0;
			sim_exec(&state, drv->remove->child);
			found = 1;
		}
	}

	/* Simulate event handlers */
	for (const kdal_ast_t *h = drv->handlers; h; h = h->next) {
		const kdal_handler_node_t *ev = (const kdal_handler_node_t *)h;
		const char *label = handler_label(ev);
		if (target_event && strcmp(target_event, label) != 0)
			continue;
		printf("\n── Simulating: on %s ──\n", label);
		state.step = 0;
		sim_exec(&state, ev->body);
		found = 1;
	}

	if (!found && target_event) {
		fprintf(stderr, "simulate: handler 'on %s' not found in '%s'\n",
			target_event, path);
		kdal_arena_free(arena);
		return 1;
	}

	/* Print final register state */
	if (state.nregs > 0) {
		printf("\n── Final register state ──\n");
		for (int i = 0; i < state.nregs; i++) {
			printf("  %-16s = 0x%lx\n", state.regs[i].name,
			       state.regs[i].value);
		}
	}

	printf("\n=== Simulation complete ===\n");
	kdal_arena_free(arena);
	return 0;
}

static int is_expected_kdc_path(const char *path)
{
	size_t len;
	const unsigned char *p = (const unsigned char *)path;

	if (!path || path[0] == '\0')
		return 0;

	for (; *p; ++p) {
		if (*p < 32 || *p == '\\')
			return 0;
	}

	/* Keep expected file type for this command. */
	len = strlen(path);
	if (len < 4 || strcmp(path + len - 4, ".kdc") != 0)
		return 0;

	return 1;
}

/* ── help ────────────────────────────────────────────────────────── */

static void simulate_help(void)
{
	fprintf(stderr,
		"Usage: kdality simulate <file.kdc> [options]\n\n"
		"Dry-run a .kdc driver without a kernel. Shows register\n"
		"read/write traces and final register state.\n\n"
		"Options:\n"
		"  --trace            show step-by-step execution trace\n"
		"  --event <name>     simulate only this handler (e.g. probe, read)\n"
		"  -h, --help         show this help\n\n"
		"Example:\n"
		"  kdality simulate examples/kdc_hello/uart_hello.kdc --trace\n"
		"  kdality simulate examples/kdc_hello/uart_hello.kdc --event probe\n");
}

int kdality_simulate(int argc, char *const argv[])
{
	const char *input = NULL;
	const char *target_event = NULL;
	char resolved_input[PATH_MAX];
	int trace = 0;
	int argi = 1; /* argv[0] is the subcommand's name */

	while (argi < argc) {
		const char *arg = argv[argi++];

		if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
			simulate_help();
			return 0;
		} else if (strcmp(arg, "--trace") == 0) {
			trace = 1;
		} else if (strcmp(arg, "--event") == 0) {
			if (argi >= argc) {
				fprintf(stderr,
					"simulate: missing value for '--event'\n");
				return 1;
			}
			target_event = argv[argi++];
		} else if (arg[0] == '-') {
			(void)fprintf(stderr,
				      "simulate: unknown option '%s'\n\n", arg);
			simulate_help();
			return 1;
		} else if (input) {
			(void)fprintf(
				stderr,
				"simulate: more than one input ('%s', '%s')\n\n",
				input, arg);
			simulate_help();
			return 1;
		} else {
			input = arg;
		}
	}

	if (!input) {
		fprintf(stderr, "simulate: no input .kdc file\n\n");
		simulate_help();
		return 1;
	}

	if (!is_expected_kdc_path(input)) {
		fprintf(stderr,
			"simulate: invalid input path '%s' (expected a .kdc file path)\n",
			input);
		return 1;
	}

	if (!realpath(input, resolved_input)) {
		fprintf(stderr, "simulate: cannot resolve '%s': %s\n", input,
			strerror(errno));
		return 1;
	}

	return simulate_file(resolved_input, target_event, trace);
}
