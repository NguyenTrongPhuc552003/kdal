/* SPDX-License-Identifier: GPL-2.0-only */
/* A3-K7 (docs/a3-minors-2-20261225.md): a stand-in for <kunit/test.h>, enough
 * for scripts/e2e/test_compiler.sh to check test-gen output with gcc
 * -fsyntax-only; not a KUnit implementation. */
/* the KUnit names test-gen's output uses, enough for a syntax check */
#include <stddef.h>
struct kunit { void *priv; };
struct kunit_case { void (*run_case)(struct kunit *); const char *name; };
struct kunit_suite { const char *name; int (*init)(struct kunit *);
	struct kunit_case *test_cases; };
#define KUNIT_CASE(f) { .run_case = f, .name = #f }
#define KUNIT_EXPECT_EQ(t, a, b) ((void)(t), (void)((a) == (b)))
#define KUNIT_ASSERT_NOT_ERR_OR_NULL(t, p) ((void)(t), (void)(p))
#define GFP_KERNEL 0
void *kunit_kzalloc(struct kunit *t, size_t n, int gfp);
#define kunit_test_suites(...) static struct kunit_suite *const kunit_suites_[] = { __VA_ARGS__ }
