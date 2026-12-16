// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host-side userspace test runner for the MT6375 KUnit capacity state-machine
 * suite (drivers/power/supply/mt6375-battery.c + mt6375-battery-test.c).
 *
 * Compiles and executes the actual in-tree driver capacity state machine and
 * all 9 KUnit test cases under minimal userspace shims (CONFIG_HZ=250).
 * This verifies extracted/shimmed state-machine logic on the host only and
 * is NOT physical hardware proof on MT6375 silicon.
 */

#include <kunit/test.h>

#define MAX_KUNIT_SUITES 8

unsigned long jiffies = 1000UL * 250UL;

static struct kunit_suite *registered_suites[MAX_KUNIT_SUITES];
static int num_suites;

void kunit_host_register_suite(struct kunit_suite *suite)
{
	if (num_suites < MAX_KUNIT_SUITES)
		registered_suites[num_suites++] = suite;
}

int main(void)
{
	int s_idx;
	int total_cases = 0;
	int total_failures = 0;
	int total_assertions = 0;

	if (num_suites == 0) {
		fprintf(stderr, "ERROR: no KUnit suites registered\n");
		return 2;
	}

	printf("TAP version 14\n");
	printf("1..%d\n", num_suites);
	printf("# Host-side KUnit harness (userspace shims, HZ=250; NOT hardware proof)\n");

	for (s_idx = 0; s_idx < num_suites; s_idx++) {
		struct kunit_suite *suite = registered_suites[s_idx];
		struct kunit_case *tc;
		int suite_cases = 0;
		int suite_cases_failed = 0;
		int suite_failures = 0;
		int suite_assertions = 0;
		int idx = 0;

		for (tc = suite->test_cases; tc && tc->run_case; tc++)
			suite_cases++;

		printf("    # Subtest: %s\n", suite->name);
		printf("    1..%d\n", suite_cases);

		for (tc = suite->test_cases; tc && tc->run_case; tc++) {
			struct kunit ctx = {
				.name = tc->name,
				.assertions = 0,
				.failures = 0,
			};

			idx++;
			tc->run_case(&ctx);
			total_cases++;
			suite_assertions += ctx.assertions;
			total_assertions += ctx.assertions;
			if (ctx.failures > 0) {
				suite_cases_failed++;
				suite_failures += ctx.failures;
				total_failures += ctx.failures;
				printf("    not ok %d - %s (failures=%d assertions=%d)\n",
				       idx, tc->name, ctx.failures, ctx.assertions);
			} else {
				printf("    ok %d - %s (assertions=%d)\n",
				       idx, tc->name, ctx.assertions);
			}
		}

		printf("    # %s: pass=%d fail=%d assertions=%d failures=%d\n",
		       suite->name, suite_cases - suite_cases_failed,
		       suite_cases_failed, suite_assertions, suite_failures);
		if (suite_failures == 0)
			printf("ok %d - %s\n", s_idx + 1, suite->name);
		else
			printf("not ok %d - %s\n", s_idx + 1, suite->name);
	}

	printf("# Totals: suites=%d cases=%d assertions=%d failures=%d\n",
	       num_suites, total_cases, total_assertions, total_failures);

	return (total_failures == 0 && total_cases > 0) ? 0 : 1;
}
