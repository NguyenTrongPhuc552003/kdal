/* SPDX-License-Identifier: GPL-2.0-only */
/* a stand-in for <linux/module.h> (A3-K7), see kunit/test.h */
#define MODULE_LICENSE(x) extern int kunit_license_
#define MODULE_DESCRIPTION(x) extern int kunit_description_
