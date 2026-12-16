/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _KUNIT_TEST_H
#define _KUNIT_TEST_H

#include <linux/kunit_host_base.h>

struct kunit {
	const char *name;
	int assertions;
	int failures;
};

struct kunit_case {
	void (*run_case)(struct kunit *test);
	const char *name;
};

#define KUNIT_CASE(test_name) \
	{ .run_case = (test_name), .name = #test_name }

struct kunit_suite {
	const char *name;
	struct kunit_case *test_cases;
};

void kunit_host_register_suite(struct kunit_suite *suite);

#define kunit_test_suite(suite) \
	__attribute__((constructor)) \
	static void __kunit_host_register_##suite(void) \
	{ \
		kunit_host_register_suite(&(suite)); \
	}

static inline void kunit_host_record_bool(struct kunit *test, const char *file,
					  int line, const char *expr,
					  bool actual, bool expected)
{
	test->assertions++;
	if (actual != expected) {
		test->failures++;
		fprintf(stderr,
			"    # %s:%d: EXPECTATION FAILED: %s (expected %s, got %s)\n",
			file, line, expr,
			expected ? "true" : "false",
			actual ? "true" : "false");
	}
}

static inline void kunit_host_record_eq(struct kunit *test, const char *file,
					int line, const char *lhs_s,
					const char *rhs_s, long long lhs,
					long long rhs, bool want_eq)
{
	test->assertions++;
	if ((lhs == rhs) != want_eq) {
		test->failures++;
		fprintf(stderr,
			"    # %s:%d: EXPECTATION FAILED: %s %s %s (%lld vs %lld)\n",
			file, line, lhs_s, want_eq ? "==" : "!=", rhs_s,
			lhs, rhs);
	}
}

#define KUNIT_EXPECT_TRUE(test, condition) \
	kunit_host_record_bool((test), __FILE__, __LINE__, #condition, \
			       !!(condition), true)

#define KUNIT_EXPECT_FALSE(test, condition) \
	kunit_host_record_bool((test), __FILE__, __LINE__, #condition, \
			       !!(condition), false)

#define KUNIT_EXPECT_EQ(test, left, right) \
	kunit_host_record_eq((test), __FILE__, __LINE__, #left, #right, \
			     (long long)(left), (long long)(right), true)

#define KUNIT_EXPECT_NE(test, left, right) \
	kunit_host_record_eq((test), __FILE__, __LINE__, #left, #right, \
			     (long long)(left), (long long)(right), false)

#endif /* _KUNIT_TEST_H */
