/* ------------------------------------------------------------------ */
/*  tstdtype.c - a number check answers for the text it is given      */
/*                                                                    */
/*  A buffer that held a number is used again for other text: by the  */
/*  next literal, the next BIF argument, the next pass of a loop.     */
/*  DATATYPE must look at the new text (#272).                        */
/*  Every case runs on the bytecode path and on the token walk.       */
/*                                                                    */
/*  Ref: SC28-1883-0, DATATYPE; Chapter 6 (Numbers)                   */
/* ------------------------------------------------------------------ */

#include "tstrun.h"

/* ------------------------------------------------------------------ */
/*  Cases                                                             */
/* ------------------------------------------------------------------ */

static void test_datatype(void)
{
    printf("\n--- DATATYPE after a number ---\n");

    expect("say datatype('1')\nsay datatype('abc')\n", "NUM\nCHAR\n",
           "a word after a number");
    expect("say datatype('12','W')\nsay datatype('12.3','W')\n", "1\n0\n",
           "a fraction after a whole number");
    expect("do i = 1 to 2\n  say datatype(word('1 abc', i))\nend\n",
           "NUM\nCHAR\n", "the next pass of a loop");
    expect("say datatype('1.5','N')\nsay datatype('abc','N')\n", "1\n0\n",
           "option N after a real number");
}

int main(void)
{
    printf("=== TSTDTYPE ===\n");

    test_datatype();

    printf("\n=== TSTDTYPE: %d run, %d passed, %d failed ===\n",
           tests_run, tests_passed, tests_failed);
    return tests_failed == 0 ? 0 : 1;
}
