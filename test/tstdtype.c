/* ------------------------------------------------------------------ */
/*  tstdtype.c - DATATYPE and the reading of numbers                  */
/*                                                                    */
/*  A buffer that held a number is used again for other text: by the  */
/*  next literal, the next BIF argument, the next pass of a loop.     */
/*  DATATYPE must look at the new text (#272).                        */
/*  'W' goes by the value of a number, not by how it is written, and  */
/*  a blank after the sign is part of a number wherever one is read   */
/*  (#394).  'S' and 'X' follow the manual (#272).                    */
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

static void test_whole(void)
{
    printf("\n--- DATATYPE 'W' goes by the value ---\n");

    expect("say datatype('123.00','W') datatype('123000E-2','W')\n"
           "say datatype('123000E+2','W') datatype('123.123E3','W')\n",
           "1 1\n1 1\n", "a whole number with a point or an exponent");
    expect("say datatype('0.000E0','W') datatype('0E2','W')\n"
           "say datatype('-0.0','W') datatype('17.','W')\n",
           "1 1\n1 1\n", "zero and a trailing point");
    expect("say datatype('123.0000003','W') datatype('1E-1','W')\n"
           "say datatype('100E-3','W') datatype('1000E-3','W')\n",
           "0 0\n0 1\n", "a fraction is not rounded away");
    expect("say datatype('1E10','W') datatype('1234567890','W')\n"
           "say datatype('123456789','W') datatype('0000000001234','W')\n"
           "say datatype('1E8','W') datatype('1E9','W')\n",
           "0 0\n1 1\n1 0\n", "nine digits");
    expect("numeric digits 12\n"
           "say datatype('1E10','W') datatype('1234567890','W')\n"
           "say datatype('1E11','W') datatype('1E12','W')\n",
           "1 1\n1 0\n", "twelve digits");
    expect("say datatype('1E99999999999999999999','W')\n"
           "say datatype('0E99999999999999999999','W')\n"
           "say datatype('1E-99999999999999999999','W')\n"
           "say datatype('1E4294967297','W')\n",
           "0\n1\n0\n0\n", "a very long exponent");
}

static void test_sign_blank(void)
{
    printf("\n--- a blank after the sign ---\n");

    expect("say datatype('- 5') datatype(' + 0.003 ') datatype('- 5','W')\n"
           "say datatype('-','N') datatype('+ ','N') datatype('- -5','N')\n",
           "NUM NUM 1\n0 0 0\n", "DATATYPE");
    expect("x = '- 5'\nsay x + 0\nsay -x\nsay abs('-  5')\n", "-5\n5\n5\n",
           "arithmetic");
    expect("say ('- 5' = -5) ('+  5' = '5') ('- 5' < 0)\n", "1 1 1\n",
           "comparison");
    expect("do '+ 3'\n  say 'x'\nend\n", "x\nx\nx\n", "DO count");
    expect("do i = 1 to 9 for '+ 3'\n  say i\nend\n", "1\n2\n3\n",
           "DO FOR count");
    expect("numeric digits '+ 12'\nsay digits()\n", "12\n",
           "NUMERIC DIGITS");
}

static void test_symbol_hex(void)
{
    printf("\n--- DATATYPE 'S' and 'X' ---\n");

    expect("say datatype('3d?','s') datatype('.x','S') datatype('12','S')\n"
           "say datatype('a b','S') datatype('a-b','S') datatype('','S')\n",
           "1 1 1\n0 0 0\n", "symbol characters");
    expect("say symbol('3d?') symbol('.x')\n", "BAD BAD\n",
           "SYMBOL keeps its rule");
    expect("say datatype('','X') datatype('1 d8','X')\n"
           "say datatype('A BC  DF','X') datatype('ABC','X')\n",
           "1 1\n1 1\n", "hexadecimal strings");
    expect("say datatype('A B C','X') datatype('AB C','X')\n"
           "say datatype(' F7','X') datatype('F7 ','X') datatype(' ','X')\n",
           "0 0\n0 0 0\n", "blanks in the wrong place");
}

int main(void)
{
    printf("=== TSTDTYPE ===\n");

    test_datatype();
    test_whole();
    test_sign_blank();
    test_symbol_hex();

    printf("\n=== TSTDTYPE: %d run, %d passed, %d failed ===\n",
           tests_run, tests_passed, tests_failed);
    return tests_failed == 0 ? 0 : 1;
}
