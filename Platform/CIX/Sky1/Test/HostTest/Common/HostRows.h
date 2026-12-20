/** @file
  Table-driven cmocka tests: each row of a table runs as its own test, named
  "Function/row", after the fixture's setup, with *State pointing at the row.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef SKY1_HOST_ROWS_H_
#define SKY1_HOST_ROWS_H_

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <setjmp.h>
#include <cmocka.h>

#define HOST_TESTS_MAX  256

typedef struct {
  struct CMUnitTest    Tests[HOST_TESTS_MAX];
  char                 Names[HOST_TESTS_MAX][64];
  size_t               Count;
} HOST_TESTS;

static inline void
HostAddTest (
  HOST_TESTS          *List,
  const char          *Name,
  CMUnitTestFunction  Test,
  CMFixtureFunction   Setup,
  const void          *Row,
  size_t              Index
  )
{
  struct CMUnitTest  *Entry;

  if (List->Count == HOST_TESTS_MAX) {
    fprintf (stderr, "HOST_TESTS_MAX exceeded\n");
    abort ();
  }

  Entry = &List->Tests[List->Count];
  if (Row != NULL) {
    snprintf (List->Names[List->Count], sizeof (List->Names[0]), "%s/%zu", Name, Index);
    Name = List->Names[List->Count];
  }

  *Entry = (struct CMUnitTest){ Name, Test, Setup, NULL, (void *)Row };
  List->Count++;
}

#define HOST_TEST(List, Test, Setup)  HostAddTest ((List), #Test, Test, Setup, NULL, 0)
#define HOST_ROWS(List, Test, Setup, Rows)                              \
  for (size_t Row_ = 0; Row_ < sizeof (Rows) / sizeof ((Rows)[0]); Row_++) \
    HostAddTest ((List), #Test, Test, Setup, &(Rows)[Row_], Row_)
#define HOST_RUN(List)  _cmocka_run_group_tests ("tests", (List)->Tests, (List)->Count, NULL, NULL)

#endif
