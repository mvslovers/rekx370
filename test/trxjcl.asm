         TITLE 'TRXJCL - call an entry point with R0 and R1'
*  ------------------------------------------------------------------
*  int trx_jcl(void *ep, void *r0, void *r1)
*
*  Calls ep with the two registers given and returns its R15.  IRXJCL
*  takes the PARM list in R1 and an optional ENVBLOCK in R0;
*  TRXCALL and TRXCALLV each set only one of the two.
*
*  RS format needs D(B): as370 assembles the RX-style D(,B) form
*  with BASE=0 -- see test/trxcall.asm.
*  ------------------------------------------------------------------
         PRINT NOGEN
R0       EQU   0
R1       EQU   1
R2       EQU   2
R3       EQU   3
R4       EQU   4
R5       EQU   5
R9       EQU   9
R12      EQU   12
R13      EQU   13
R14      EQU   14
R15      EQU   15
         PRINT GEN
*
TRXJCL   CSECT
         STM   R14,R12,12(R13)    save caller regs
         BALR  R12,0
         USING *,R12
         L     R2,0(,R1)          R2 = ep
         L     R3,4(,R1)          R3 = value for R0
         L     R5,8(,R1)          R5 = value for R1
         L     R0,=A(WALEN)
         GETMAIN RU,LV=(0)
         LR    R9,R1              R9 = workarea (for FREEMAIN)
         ST    R13,4(,R1)         back chain
         ST    R1,8(,R13)         forward chain
         LR    R13,R1
         USING WAREA,R13
         LR    R15,R2             R15 = ep
         LR    R0,R3
         LR    R1,R5
         BALR  R14,R15
         LR    R4,R15             R4  = RC (preserve)
         L     R13,WDPREV         R13 = caller save area
         L     R0,=A(WALEN)
         FREEMAIN RU,LV=(0),A=(9)
         LR    R15,R4             R15 = return code
         L     R14,12(,R13)       restore return address
         LM    R0,R12,20(R13)     restore R0-R12
         BR    R14
         LTORG
*
WAREA    DSECT
WDFLAGS  DS    F                  +0  reserved
WDPREV   DS    F                  +4  back chain
WDNEXT   DS    F                  +8  forward chain
         DS    15F                +12..+71 save slots
WALEN    EQU   *-WAREA
         END   TRXJCL
