/*******************************************************************
** v m . c
** Forth Inspired Command Language - virtual machine methods
** Author: John W Sadler
** Created: 19 July 1997
** $Id: vm.c,v 1.12 2001-12-04 17:58:14-08 jsadler Exp jsadler $
*******************************************************************/
/*
** This file implements the virtual machine of FICL. Each virtual
** machine retains the state of an interpreter. A virtual machine
** owns a pair of stacks for parameters and return addresses, as
** well as a pile of state variables and the two dedicated registers
** of the interp.
*/
/*
** Get the latest Ficl release at https://sourceforge.net/projects/ficl/
**
** I am interested in hearing from anyone who uses ficl. If you have
** a problem, a success story, a bug or bugfix, a suggestion, or
** if you would like to contribute to Ficl, please contact me on sourceforge.
**
** L I C E N S E  and  D I S C L A I M E R
**
** Copyright (c) 1997-2026 John W Sadler
** All rights reserved.
** Redistribution and use in source and binary forms, with or without
** modification, are permitted provided that the following conditions
** are met:
** 1. Redistributions of source code must retain the above copyright
**    notice, this list of conditions and the following disclaimer.
** 2. Redistributions in binary form must reproduce the above copyright
**    notice, this list of conditions and the following disclaimer in the
**    documentation and/or other materials provided with the distribution.
** 3. Neither the name of the copyright holder nor the names of its contributors
**    may be used to endorse or promote products derived from this software
**    without specific prior written permission.
**
** THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS ``AS IS''
** AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
** IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
** ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
** FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
** DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
** OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
** HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
** LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
** OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
** SUCH DAMAGE.
*/

#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include "ficl.h"
#include <float.h>
#include <math.h>
#include "dpmath.h"

#if FICL_ROBUST > 1
    #define VM_CHECK_UNDERFLOW(top, base, pop) \
        (((pop) == 1) ? ((top) <= (base)) : (((pop) > 0) && (((top) - (base)) < (pop))))
    #define VM_CHECK_OVERFLOW(top, limit, pop, push) \
        ((((push) - (pop)) == 1) ? ((top) >= (limit)) : (((push) > (pop)) && (((limit) - (top)) < ((push) - (pop)))))
    #define VM_CHECK_STACK_LOCAL(pop, push) \
        do { \
            if (FICL_UNLIKELY(VM_CHECK_UNDERFLOW(dataTop, dataBase, (pop)))) { \
                pVM->pStack->sp = dataTop; \
                rStack->sp = returnTop; \
                IF_FLOAT(pVM->fStack->sp = floatTop;) \
                vmThrowUnderflow(pVM); \
            } \
            if (FICL_UNLIKELY(VM_CHECK_OVERFLOW(dataTop, dataLimit, (pop), (push)))) { \
                pVM->pStack->sp = dataTop; \
                rStack->sp = returnTop; \
                IF_FLOAT(pVM->fStack->sp = floatTop;) \
                vmThrowOverflow(pVM); \
            } \
        } while (0)
#else
    #define VM_CHECK_STACK_LOCAL(pop, push) \
        do { } while (0)
#endif

#if FICL_WANT_FLOAT
    #if FICL_ROBUST > 1
        /* Float stack cached - use local floatTop variable */
        #define VM_CHECK_FSTACK_LOCAL(pop, push) \
            do { \
                FICL_FSTACK *_fs = pVM->fStack; \
                if (FICL_UNLIKELY(VM_CHECK_UNDERFLOW(floatTop, _fs->base, (pop)))) { \
                    _fs->sp = floatTop; \
                    pVM->pStack->sp = dataTop; \
                    rStack->sp = returnTop; \
                    vmThrowUnderflow(pVM); \
                } \
                if (FICL_UNLIKELY(VM_CHECK_OVERFLOW(floatTop, _fs->base + _fs->nCells, (pop), (push)))) { \
                    _fs->sp = floatTop; \
                    pVM->pStack->sp = dataTop; \
                    rStack->sp = returnTop; \
                    vmThrowOverflow(pVM); \
                } \
            } while (0)
    #else
        #define VM_CHECK_FSTACK_LOCAL(pop, push) \
            do { } while (0)
    #endif
#endif

/* Conditionally include float statements inside macros */
#if FICL_WANT_FLOAT
    #define IF_FLOAT(x) x
#else
    #define IF_FLOAT(x)
#endif

/*
** Dispatch macros: switch-based by default (for vmExecute, vmStep, and the
** portable vmInnerLoop fallback). Redefined for computed-goto dispatch in
** vmInnerLoop() when FICL_USE_COMPUTED_GOTO is enabled.
*/
#define VM_OP_LABEL(name)    case FICL_OP_##name:
#define VM_OP_DISPATCH(lbl)  goto lbl

/*
** X-Macro definitions for stack operations
** Each operation is defined once and can be instantiated with different continuations.
** The generator takes: (label, name, pop_count, push_count, code_block)
** where 'label' is the goto target (OP_DONE or OP_CONTINUE)
*/
#define GEN_OP_CASE_LABEL(label, name, pop, push, code) \
    VM_OP_LABEL(name) { \
        VM_CHECK_STACK_LOCAL(pop, push); \
        code \
        VM_OP_DISPATCH(label); \
    }

/* Old macro now uses X-macro (fully backward compatible) */
#define VM_OP_CASES_BASE(OP_DONE) \
    STACK_OPS_LIST_WITH_LABEL(OP_DONE, GEN_OP_CASE_LABEL)

#define STACK_OPS_LIST_WITH_LABEL(label, OP) \
    OP(label, DUP, 1, 2, { \
        *dataTop = dataTop[-1]; \
        dataTop++; \
    }) \
    OP(label, DROP, 1, 0, { \
        dataTop--; \
    }) \
    OP(label, SWAP, 2, 2, { \
        c = dataTop[-1]; \
        dataTop[-1] = dataTop[-2]; \
        dataTop[-2] = c; \
    }) \
    OP(label, OVER, 2, 3, { \
        *dataTop = dataTop[-2]; \
        dataTop++; \
    }) \
    OP(label, ROT, 3, 3, { \
        c = dataTop[-3]; \
        dataTop[-3] = dataTop[-2]; \
        dataTop[-2] = dataTop[-1]; \
        dataTop[-1] = c; \
    }) \
    OP(label, MINUS_ROT, 3, 3, { \
        c = dataTop[-1]; \
        dataTop[-1] = dataTop[-2]; \
        dataTop[-2] = dataTop[-3]; \
        dataTop[-3] = c; \
    }) \
    OP(label, PICK, 1, 1, { \
        i = dataTop[-1].i; \
        if (i >= 0) { \
            VM_CHECK_STACK_LOCAL(i + 2, i + 2); \
            dataTop[-1] = dataTop[-i - 2]; \
        } \
    }) \
    OP(label, ROLL, 1, 0, { \
        i = (--dataTop)->i; \
        if (i > 0) { \
            VM_CHECK_STACK_LOCAL(i + 1, i + 1); \
            c = dataTop[-i - 1]; \
            memmove(&dataTop[-i - 1], &dataTop[-i], i * sizeof(CELL)); \
            dataTop[-1] = c; \
        } \
    }) \
    OP(label, MINUS_ROLL, 1, 0, { \
        i = (--dataTop)->i; \
        if (i > 0) { \
            VM_CHECK_STACK_LOCAL(i + 1, i + 1); \
            c = dataTop[-1]; \
            memmove(&dataTop[-i], &dataTop[-i - 1], i * sizeof(CELL)); \
            dataTop[-i - 1] = c; \
        } \
    }) \
    OP(label, 2DUP, 2, 4, { \
        dataTop[0] = dataTop[-2]; \
        dataTop[1] = dataTop[-1]; \
        dataTop += 2; \
    }) \
    OP(label, 2DROP, 2, 0, { \
        dataTop -= 2; \
    }) \
    OP(label, 2SWAP, 4, 4, { \
        c = dataTop[-1]; \
        c2 = dataTop[-2]; \
        dataTop[-1] = dataTop[-3]; \
        dataTop[-2] = dataTop[-4]; \
        dataTop[-3] = c; \
        dataTop[-4] = c2; \
    }) \
    OP(label, 2OVER, 4, 6, { \
        dataTop[0] = dataTop[-4]; \
        dataTop[1] = dataTop[-3]; \
        dataTop += 2; \
    }) \
    OP(label, QUESTION_DUP, 1, 2, { \
        if (dataTop[-1].i != 0) { \
            *dataTop = dataTop[-1]; \
            dataTop++; \
        } \
    }) \
    OP(label, FETCH, 1, 1, { \
        dataTop[-1] = *(CELL *)dataTop[-1].p; \
    }) \
    OP(label, STORE, 2, 0, { \
        CELL *addr = (CELL *)(--dataTop)->p; \
        *addr = *--dataTop; \
    }) \
    OP(label, 2FETCH, 1, 2, { \
        CELL *addr = (CELL *)dataTop[-1].p; \
        dataTop[-1] = addr[0]; \
        *dataTop = addr[1]; \
        dataTop++; \
        c = dataTop[-1]; \
        dataTop[-1] = dataTop[-2]; \
        dataTop[-2] = c; \
    }) \
    OP(label, 2STORE, 3, 0, { \
        CELL *addr = (CELL *)(--dataTop)->p; \
        addr[0] = *--dataTop; \
        addr[1] = *--dataTop; \
    }) \
    OP(label, PLUS_STORE, 2, 0, { \
        CELL *addr = (CELL *)(--dataTop)->p; \
        addr->u += (--dataTop)->u; \
    }) \
    OP(label, C_FETCH, 1, 1, { \
        dataTop[-1].u = (FICL_UNS)(*(UNS8 *)dataTop[-1].p); \
    }) \
    OP(label, C_STORE, 2, 0, { \
        UNS8 *addr = (UNS8 *)(--dataTop)->p; \
        *addr = (UNS8)(--dataTop)->u; \
    }) \
    OP(label, W_FETCH, 1, 1, { \
        dataTop[-1].u = (FICL_UNS)(*(UNS16 *)dataTop[-1].p); \
    }) \
    OP(label, W_STORE, 2, 0, { \
        UNS16 *addr = (UNS16 *)(--dataTop)->p; \
        *addr = (UNS16)(--dataTop)->u; \
    }) \
    OP(label, PLUS, 2, 1, { \
        u = (--dataTop)->u; \
        dataTop[-1].u += u; \
    }) \
    OP(label, MINUS, 2, 1, { \
        u = (--dataTop)->u; \
        dataTop[-1].u -= u; \
    }) \
    OP(label, STAR, 2, 1, { \
        u = (--dataTop)->u; \
        dataTop[-1].u *= u; \
    }) \
    OP(label, SLASH, 2, 1, { \
        FICL_INT dividend = dataTop[-2].i; \
        i = (--dataTop)->i; \
        if (FICL_UNLIKELY(((FICL_UNS)i + (FICL_UNS)1) <= (FICL_UNS)1)) \
        { \
            if (i == 0) \
                dataTop[-1].i = (dividend < 0) ? 1 : -1; \
            else \
                dataTop[-1].i = (dividend == INTPTR_MIN) ? INTPTR_MIN : -dividend; \
        } \
        else \
        { \
            dataTop[-1].i = dividend / i; \
        } \
    }) \
    OP(label, MOD, 2, 1, { \
        FICL_INT dividend = dataTop[-2].i; \
        i = (--dataTop)->i; \
        if (FICL_UNLIKELY(((FICL_UNS)i + (FICL_UNS)1) <= (FICL_UNS)1)) \
        { \
            dataTop[-1].i = (i == 0) ? dividend : 0; \
        } \
        else \
        { \
            dataTop[-1].i = dividend % i; \
        } \
    }) \
    OP(label, SLASH_MOD, 2, 2, { \
        FICL_INT dividend = dataTop[-2].i; \
        i = dataTop[-1].i; \
        if (FICL_UNLIKELY(((FICL_UNS)i + (FICL_UNS)1) <= (FICL_UNS)1)) \
        { \
            if (i == 0) \
            { \
                dataTop[-2].i = dividend; \
                dataTop[-1].i = (dividend < 0) ? 1 : -1; \
            } \
            else \
            { \
                dataTop[-2].i = 0; \
                dataTop[-1].i = (dividend == INTPTR_MIN) ? INTPTR_MIN : -dividend; \
            } \
        } \
        else \
        { \
            dataTop[-2].i = dividend % i; \
            dataTop[-1].i = dividend / i; \
        } \
    }) \
    OP(label, STAR_SLASH, 3, 1, { \
        DPINT prod; \
        i = (--dataTop)->i; \
        c = *--dataTop; \
        c2 = *--dataTop; \
        prod = dpmMulI(c2.i, c.i); \
        dataTop->i = dpmSymmetricDivI(prod, i).quot; \
        dataTop++; \
    }) \
    OP(label, STAR_SLASH_MOD, 3, 2, { \
        DPINT prod; \
        INTQR qr; \
        i = (--dataTop)->i; \
        c = *--dataTop; \
        c2 = *--dataTop; \
        prod = dpmMulI(c2.i, c.i); \
        qr = dpmSymmetricDivI(prod, i); \
        dataTop[0].i = qr.rem; \
        dataTop[1].i = qr.quot; \
        dataTop += 2; \
    }) \
    OP(label, ONE_PLUS, 1, 1, { \
        dataTop[-1].u += 1u; \
    }) \
    OP(label, ONE_MINUS, 1, 1, { \
        dataTop[-1].u -= 1u; \
    }) \
    OP(label, TWO_STAR, 1, 1, { \
        dataTop[-1].u <<= 1; \
    }) \
    OP(label, TWO_SLASH, 1, 1, { \
        dataTop[-1].i >>= 1; \
    }) \
    OP(label, NEGATE, 1, 1, { \
        dataTop[-1].u = (FICL_UNS)0 - dataTop[-1].u; \
    }) \
    OP(label, MAX, 2, 1, { \
        i = (--dataTop)->i; \
        if (dataTop[-1].i < i) \
            dataTop[-1].i = i; \
    }) \
    OP(label, MIN, 2, 1, { \
        i = (--dataTop)->i; \
        if (dataTop[-1].i > i) \
            dataTop[-1].i = i; \
    }) \
    OP(label, ZERO_LESS, 1, 1, { \
        i = (--dataTop)->i; \
        dataTop->u = FICL_BOOL(i < 0); \
        dataTop++; \
    }) \
    OP(label, ZERO_EQUALS, 1, 1, { \
        i = (--dataTop)->i; \
        dataTop->u = FICL_BOOL(i == 0); \
        dataTop++; \
    }) \
    OP(label, ZERO_GREATER, 1, 1, { \
        i = (--dataTop)->i; \
        dataTop->u = FICL_BOOL(i > 0); \
        dataTop++; \
    }) \
    OP(label, LESS, 2, 1, { \
        i = (--dataTop)->i; \
        c = *--dataTop; \
        dataTop->u = FICL_BOOL(c.i < i); \
        dataTop++; \
    }) \
    OP(label, EQUALS, 2, 1, { \
        c = *--dataTop; \
        i = (--dataTop)->i; \
        dataTop->u = FICL_BOOL(i == c.i); \
        dataTop++; \
    }) \
    OP(label, GREATER, 2, 1, { \
        i = (--dataTop)->i; \
        c = *--dataTop; \
        dataTop->u = FICL_BOOL(c.i > i); \
        dataTop++; \
    }) \
    OP(label, U_LESS, 2, 1, { \
        u = (--dataTop)->u; \
        c = *--dataTop; \
        dataTop->u = FICL_BOOL(c.u < u); \
        dataTop++; \
    }) \
    OP(label, AND, 2, 1, { \
        c = *--dataTop; \
        dataTop[-1].i &= c.i; \
    }) \
    OP(label, OR, 2, 1, { \
        c = *--dataTop; \
        dataTop[-1].i |= c.i; \
    }) \
    OP(label, XOR, 2, 1, { \
        c = *--dataTop; \
        dataTop[-1].i ^= c.i; \
    }) \
    OP(label, INVERT, 1, 1, { \
        dataTop[-1].i = ~dataTop[-1].i; \
    }) \
    OP(label, LSHIFT, 2, 1, { \
        u = (--dataTop)->u; \
        dataTop[-1].u <<= u; \
    }) \
    OP(label, RSHIFT, 2, 1, { \
        u = (--dataTop)->u; \
        dataTop[-1].u >>= u; \
    }) \
    OP(label, TO_R, 1, 0, { \
        *returnTop++ = *--dataTop; \
    }) \
    OP(label, R_FROM, 0, 1, { \
        *dataTop++ = *--returnTop; \
    }) \
    OP(label, R_FETCH, 0, 1, { \
        *dataTop++ = returnTop[-1]; \
    }) \
    OP(label, 2TO_R, 2, 0, { \
        c = dataTop[-1]; \
        dataTop[-1] = dataTop[-2]; \
        dataTop[-2] = c; \
        *returnTop++ = *--dataTop; \
        *returnTop++ = *--dataTop; \
    }) \
    OP(label, 2R_FROM, 0, 2, { \
        *dataTop++ = *--returnTop; \
        *dataTop++ = *--returnTop; \
        c = dataTop[-1]; \
        dataTop[-1] = dataTop[-2]; \
        dataTop[-2] = c; \
    }) \
    OP(label, 2R_FETCH, 0, 2, { \
        dataTop[0] = returnTop[-2]; \
        dataTop[1] = returnTop[-1]; \
        dataTop += 2; \
    }) \
    OP(label, DEPTH, 0, 1, { \
        dataTop->i = dataTop - dataBase; \
        dataTop++; \
    })

/* Old VM_OP_CASES_BASE duplicate code removed - now generated from X-macro above */

#if FICL_WANT_FLOAT
    /* Macro to access float stack top - abstracts whether it's cached or not */
    #define FSTACK_TOP floatTop

    #define VM_OP_CASES_FLOAT(OP_DONE) \
        VM_OP_LABEL(FDUP) { \
            VM_CHECK_FSTACK_LOCAL(1, 2); \
            *FSTACK_TOP = FSTACK_TOP[-1]; \
            FSTACK_TOP++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FDROP) { \
            VM_CHECK_FSTACK_LOCAL(1, 0); \
            FSTACK_TOP--; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FSWAP) { \
            FICL_FLOAT f; \
            VM_CHECK_FSTACK_LOCAL(2, 2); \
            f = FSTACK_TOP[-1]; \
            FSTACK_TOP[-1] = FSTACK_TOP[-2]; \
            FSTACK_TOP[-2] = f; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FOVER) { \
            VM_CHECK_FSTACK_LOCAL(2, 3); \
            *FSTACK_TOP = FSTACK_TOP[-2]; \
            FSTACK_TOP++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FROT) { \
            FICL_FLOAT f; \
            VM_CHECK_FSTACK_LOCAL(3, 3); \
            f = FSTACK_TOP[-3]; \
            FSTACK_TOP[-3] = FSTACK_TOP[-2]; \
            FSTACK_TOP[-2] = FSTACK_TOP[-1]; \
            FSTACK_TOP[-1] = f; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FMINUS_ROT) { \
            FICL_FLOAT f; \
            VM_CHECK_FSTACK_LOCAL(3, 3); \
            f = FSTACK_TOP[-1]; \
            FSTACK_TOP[-1] = FSTACK_TOP[-2]; \
            FSTACK_TOP[-2] = FSTACK_TOP[-3]; \
            FSTACK_TOP[-3] = f; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FPICK) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            i = (--dataTop)->i; \
            VM_CHECK_FSTACK_LOCAL(i + 1, i + 2); \
            *FSTACK_TOP = FSTACK_TOP[-i - 1]; \
            FSTACK_TOP++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FROLL) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            i = (--dataTop)->i; \
            if (i < 0) \
                i = 0; \
            VM_CHECK_FSTACK_LOCAL(i + 1, i + 1); \
            if (i > 0) { \
                FICL_FLOAT f = FSTACK_TOP[-i - 1]; \
                memmove(&FSTACK_TOP[-i - 1], &FSTACK_TOP[-i], i * sizeof(FICL_FLOAT)); \
                FSTACK_TOP[-1] = f; \
            } \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FMINUS_ROLL) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            i = (--dataTop)->i; \
            if (i < 0) \
                i = 0; \
            VM_CHECK_FSTACK_LOCAL(i + 1, i + 1); \
            if (i > 0) { \
                FICL_FLOAT f = FSTACK_TOP[-1]; \
                memmove(&FSTACK_TOP[-i], &FSTACK_TOP[-i - 1], i * sizeof(FICL_FLOAT)); \
                FSTACK_TOP[-i - 1] = f; \
            } \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(F2DUP) { \
            VM_CHECK_FSTACK_LOCAL(2, 4); \
            FSTACK_TOP[0] = FSTACK_TOP[-2]; \
            FSTACK_TOP[1] = FSTACK_TOP[-1]; \
            FSTACK_TOP += 2; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(F2DROP) { \
            VM_CHECK_FSTACK_LOCAL(2, 0); \
            FSTACK_TOP -= 2; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(F2SWAP) { \
            FICL_FLOAT f1, f2; \
            VM_CHECK_FSTACK_LOCAL(4, 4); \
            f1 = FSTACK_TOP[-1]; \
            f2 = FSTACK_TOP[-2]; \
            FSTACK_TOP[-1] = FSTACK_TOP[-3]; \
            FSTACK_TOP[-2] = FSTACK_TOP[-4]; \
            FSTACK_TOP[-3] = f1; \
            FSTACK_TOP[-4] = f2; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(F2OVER) { \
            VM_CHECK_FSTACK_LOCAL(4, 6); \
            FSTACK_TOP[0] = FSTACK_TOP[-4]; \
            FSTACK_TOP[1] = FSTACK_TOP[-3]; \
            FSTACK_TOP += 2; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FQUESTION_DUP) { \
            VM_CHECK_FSTACK_LOCAL(1, 2); \
            if (FSTACK_TOP[-1] != 0) { \
                *FSTACK_TOP = FSTACK_TOP[-1]; \
                FSTACK_TOP++; \
            } \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FPLUS) { \
            FICL_FLOAT f; \
            VM_CHECK_FSTACK_LOCAL(2, 1); \
            f = *--FSTACK_TOP; \
            FSTACK_TOP[-1] += f; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FMINUS) { \
            FICL_FLOAT f; \
            VM_CHECK_FSTACK_LOCAL(2, 1); \
            f = *--FSTACK_TOP; \
            FSTACK_TOP[-1] -= f; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FSTAR) { \
            FICL_FLOAT f; \
            VM_CHECK_FSTACK_LOCAL(2, 1); \
            f = *--FSTACK_TOP; \
            FSTACK_TOP[-1] *= f; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FSLASH) { \
            FICL_FLOAT f; \
            VM_CHECK_FSTACK_LOCAL(2, 1); \
            f = *--FSTACK_TOP; \
            FSTACK_TOP[-1] /= f; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FNEGATE) { \
            VM_CHECK_FSTACK_LOCAL(1, 1); \
            FSTACK_TOP[-1] = -FSTACK_TOP[-1]; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FABS) { \
            VM_CHECK_FSTACK_LOCAL(1, 1); \
            FSTACK_TOP[-1] = (FICL_FLOAT)fabs((double)FSTACK_TOP[-1]); \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FMAX) { \
            FICL_FLOAT f; \
            VM_CHECK_FSTACK_LOCAL(2, 1); \
            f = *--FSTACK_TOP; \
            if (FSTACK_TOP[-1] < f) \
                FSTACK_TOP[-1] = f; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FMIN) { \
            FICL_FLOAT f; \
            VM_CHECK_FSTACK_LOCAL(2, 1); \
            f = *--FSTACK_TOP; \
            if (FSTACK_TOP[-1] > f) \
                FSTACK_TOP[-1] = f; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FPLUS_STORE) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            VM_CHECK_FSTACK_LOCAL(1, 0); \
            { \
                FICL_FLOAT *addr = (FICL_FLOAT *)(--dataTop)->p; \
                *addr += *--FSTACK_TOP; \
            } \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FFETCH) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            VM_CHECK_FSTACK_LOCAL(0, 1); \
            FSTACK_TOP[0] = *(FICL_FLOAT *)(--dataTop)->p; \
            FSTACK_TOP++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FSTORE) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            VM_CHECK_FSTACK_LOCAL(1, 0); \
            *(FICL_FLOAT *)(--dataTop)->p = *--FSTACK_TOP; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(F0LESS) { \
            VM_CHECK_STACK_LOCAL(0, 1); \
            VM_CHECK_FSTACK_LOCAL(1, 0); \
            dataTop->u = FICL_BOOL(*--FSTACK_TOP < 0); \
            dataTop++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(F0EQUALS) { \
            VM_CHECK_STACK_LOCAL(0, 1); \
            VM_CHECK_FSTACK_LOCAL(1, 0); \
            dataTop->u = FICL_BOOL(*--FSTACK_TOP == 0); \
            dataTop++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(F0GREATER) { \
            VM_CHECK_STACK_LOCAL(0, 1); \
            VM_CHECK_FSTACK_LOCAL(1, 0); \
            dataTop->u = FICL_BOOL(*--FSTACK_TOP > 0); \
            dataTop++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FLESS) { \
            FICL_FLOAT f; \
            VM_CHECK_STACK_LOCAL(0, 1); \
            VM_CHECK_FSTACK_LOCAL(2, 0); \
            f = *--FSTACK_TOP; \
            dataTop->u = FICL_BOOL(*--FSTACK_TOP < f); \
            dataTop++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FGREATER) { \
            FICL_FLOAT f; \
            VM_CHECK_STACK_LOCAL(0, 1); \
            VM_CHECK_FSTACK_LOCAL(2, 0); \
            f = *--FSTACK_TOP; \
            dataTop->u = FICL_BOOL(*--FSTACK_TOP > f); \
            dataTop++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FCLOSE) { \
            FICL_FLOAT diff; \
            FICL_FLOAT f1; \
            FICL_FLOAT f2; \
            VM_CHECK_STACK_LOCAL(0, 1); \
            VM_CHECK_FSTACK_LOCAL(2, 0); \
            f1 = *--FSTACK_TOP; \
            f2 = *--FSTACK_TOP; \
            diff = (FICL_FLOAT)fabs((double)(f2 - f1)); \
            dataTop->u = FICL_BOOL(diff < (2 * FICL_FLOAT_EPSILON)); \
            dataTop++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FEQUAL) { \
            FICL_FLOAT x; \
            FICL_FLOAT y; \
            VM_CHECK_STACK_LOCAL(0, 1); \
            VM_CHECK_FSTACK_LOCAL(2, 0); \
            y = *--FSTACK_TOP; \
            x = *--FSTACK_TOP; \
            dataTop->u = FICL_BOOL(x == y); \
            dataTop++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FDEPTH) { \
            VM_CHECK_STACK_LOCAL(0, 1); \
            dataTop->i = (FSTACK_TOP - pVM->fStack->base); \
            dataTop++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(S_TO_F) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            VM_CHECK_FSTACK_LOCAL(0, 1); \
            *FSTACK_TOP++ = (FICL_FLOAT)(--dataTop)->i; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(F_TO_S) { \
            VM_CHECK_STACK_LOCAL(0, 1); \
            VM_CHECK_FSTACK_LOCAL(1, 0); \
            dataTop->i = (FICL_INT)(*--FSTACK_TOP); \
            dataTop++; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FPLUS_I) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            VM_CHECK_FSTACK_LOCAL(1, 1); \
            FSTACK_TOP[-1] += (FICL_FLOAT)(--dataTop)->i; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FMINUS_I) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            VM_CHECK_FSTACK_LOCAL(1, 1); \
            FSTACK_TOP[-1] -= (FICL_FLOAT)(--dataTop)->i; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FSTAR_I) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            VM_CHECK_FSTACK_LOCAL(1, 1); \
            FSTACK_TOP[-1] *= (FICL_FLOAT)(--dataTop)->i; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(FSLASH_I) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            VM_CHECK_FSTACK_LOCAL(1, 1); \
            FSTACK_TOP[-1] /= (FICL_FLOAT)(--dataTop)->i; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(I_MINUS_F) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            VM_CHECK_FSTACK_LOCAL(1, 1); \
            FSTACK_TOP[-1] = (FICL_FLOAT)(--dataTop)->i - FSTACK_TOP[-1]; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        VM_OP_LABEL(I_SLASH_F) { \
            VM_CHECK_STACK_LOCAL(1, 0); \
            VM_CHECK_FSTACK_LOCAL(1, 1); \
            FSTACK_TOP[-1] = (FICL_FLOAT)(--dataTop)->i / FSTACK_TOP[-1]; \
            VM_OP_DISPATCH(OP_DONE); \
        }
/* FICL_OP_FCONSTANT is handled inline in vmExecute only (uses pWord->param).
** In the inner loop, FCONSTANT words are compiled as FICL_OP_FLIT. */
#else
    #define VM_OP_CASES_FLOAT(OP_DONE)
#endif

#if FICL_WANT_INTERRUPT
/* Sync VM state before throwing so stacks and ip are consistent.
** Only used at backward branches - the sole path where an inlined
** endless loop can be interrupted without a non-inlined word call. */
#define VM_CHECK_INTERRUPT(pVM, dataTop, returnTop, ip) \
    do { \
        if (FICL_UNLIKELY((pVM)->interrupt)) { \
            (pVM)->interrupt = 0; \
            (pVM)->pStack->sp = (dataTop); \
            rStack->sp = (returnTop); \
            IF_FLOAT((pVM)->fStack->sp = (floatTop);) \
            (pVM)->ip = (ip); \
            vmThrow((pVM), VM_INTERRUPT); \
        } \
    } while (0)
#else
#define VM_CHECK_INTERRUPT(pVM, dataTop, returnTop, ip) ((void)0)
#endif

/* VM_OP_CASES_IP: inline opcodes that access ip or imm.  All branch offsets
** and literal values now live in the imm field (high bits of the opcode cell).
** ip has already been incremented past the opcode cell before dispatch. */
#define VM_OP_CASES_IP(OP_DONE) \
    VM_OP_LABEL(BRANCH) { \
        FICL_INT imm = BC_IMM(bc); \
        ip += imm; \
        if (imm < 0) VM_CHECK_INTERRUPT(pVM, dataTop, returnTop, ip); \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(BRANCH0) { \
        VM_CHECK_STACK_LOCAL(1, 0); \
        u = (--dataTop)->u; \
        if (u) { \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        { \
            FICL_INT imm = BC_IMM(bc); \
            ip += imm; \
            if (imm < 0) VM_CHECK_INTERRUPT(pVM, dataTop, returnTop, ip); \
        } \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(DO) { \
        CELL index; \
        CELL limit; \
        VM_CHECK_STACK_LOCAL(2, 0); \
        *returnTop++ = *ip; /* absolute leave target cell */ \
        ip += 1; \
        index = *--dataTop; \
        limit = *--dataTop; \
        *returnTop++ = limit; \
        *returnTop++ = index; \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(QDO) { \
        CELL index; \
        CELL limit; \
        VM_CHECK_STACK_LOCAL(2, 0); \
        *returnTop++ = *ip; /* absolute leave target cell */ \
        ip += 1; \
        index = *--dataTop; \
        limit = *--dataTop; \
        if (limit.u == index.u) { \
            ip = (IPTYPE)(--returnTop)->p; \
        } else { \
            *returnTop++ = limit; \
            *returnTop++ = index; \
        } \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(LOOP) { \
        FICL_INT index = (FICL_INT)(returnTop[-1].u + 1u); \
        FICL_INT limit = returnTop[-2].i; \
        if (index >= limit) { \
            returnTop -= 3; \
            VM_OP_DISPATCH(OP_DONE); \
        } \
        returnTop[-1].i = index; \
        ip += BC_IMM(bc); \
        VM_CHECK_INTERRUPT(pVM, dataTop, returnTop, ip); \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(PLOOP) { \
        FICL_UNS index; \
        FICL_UNS limit; \
        FICL_UNS increment; \
        int flag; \
        VM_CHECK_STACK_LOCAL(1, 0); \
        index = returnTop[-1].u; \
        limit = returnTop[-2].u; \
        increment = (--dataTop)->u; \
        { \
            FICL_UNS oldOffset = index - limit; \
            FICL_UNS newOffset = oldOffset + increment; \
            flag = (((oldOffset ^ newOffset) & (increment ^ oldOffset)) & CELL_HI_BIT) != 0; \
        } \
        index += increment; \
        if (flag) { \
            returnTop -= 3; \
        } else { \
            returnTop[-1].u = index; \
            ip += BC_IMM(bc); \
            VM_CHECK_INTERRUPT(pVM, dataTop, returnTop, ip); \
        } \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(LIT) { \
        VM_CHECK_STACK_LOCAL(0, 1); \
        (dataTop++)->i = BC_IMM(bc); \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(WIDLIT) { \
        VM_CHECK_STACK_LOCAL(0, 1); \
        *dataTop++ = *ip++; \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(ADDRLIT) { \
        VM_CHECK_STACK_LOCAL(0, 1); \
        (dataTop++)->p = dictBase + BC_IMM(bc); \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(VALUE) { \
        VM_CHECK_STACK_LOCAL(0, 1); \
        *dataTop++ = dictBase[BC_IMM(bc)]; \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(2LIT) { \
        VM_CHECK_STACK_LOCAL(0, 2); \
        dataTop[0] = ip[0]; \
        dataTop[1] = ip[1]; \
        dataTop += 2; \
        ip += 2; \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(EXIT) { \
        ip = (IPTYPE)(--returnTop)->p; \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(SEMI) { \
        ip = (IPTYPE)(--returnTop)->p; \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(OF) { \
        FICL_UNS a, b; \
        VM_CHECK_STACK_LOCAL(2, 1); \
        a = (--dataTop)->u; \
        b = (dataTop - 1)->u; \
        if (a == b) { \
            dataTop--; \
        } else { \
            ip += BC_IMM(bc); \
        } \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(LEAVE) { \
        returnTop -= 2; \
        ip = (IPTYPE)(--returnTop)->p; \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(UNLOOP) { \
        returnTop -= 3; \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(COLON) { \
        *returnTop++ = (CELL){.p = ip}; \
        ip = dictBase + BC_IMM(bc); \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(DOES_CALL) { \
        FICL_WORD *_pFW = (FICL_WORD *)(ip++)->p; \
        VM_CHECK_STACK_LOCAL(0, 1); \
        (dataTop++)->p = _pFW->param + 1; \
        *returnTop++ = (CELL){.p = ip}; \
        ip = (IPTYPE)(_pFW->param[0].p); \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(STRINGLIT) { \
        FICL_STRING *_sp = (FICL_STRING *)(ip); \
        char *_cp; \
        VM_CHECK_STACK_LOCAL(0, 2); \
        _cp = _sp->text; \
        (dataTop++)->p = _cp; \
        (dataTop++)->u = _sp->count; \
        _cp += _sp->count + 1; \
        ip = (IPTYPE)alignPtr(_cp); \
        VM_OP_DISPATCH(OP_DONE); \
    } \
    VM_OP_LABEL(CSTRINGLIT) { \
        FICL_STRING *_sp = (FICL_STRING *)(ip); \
        char *_cp = _sp->text; \
        _cp += _sp->count + 1; \
        ip = (IPTYPE)alignPtr(_cp); \
        VM_CHECK_STACK_LOCAL(0, 1); \
        (dataTop++)->p = _sp; \
        VM_OP_DISPATCH(OP_DONE); \
    }

#if FICL_WANT_FLOAT
#define VM_OP_CASES_FLIT(OP_DONE) \
    VM_OP_LABEL(FLIT) { \
        FICL_FLOAT _f; \
        VM_CHECK_FSTACK_LOCAL(0, 1); \
        memcpy(&_f, ip, sizeof(_f)); \
        *floatTop++ = _f; \
        ip += FICL_FLOAT_CELLS; \
        VM_OP_DISPATCH(OP_DONE); \
    }
#else
#define VM_OP_CASES_FLIT(OP_DONE)
#endif

#define VM_OP_CASES_WORD(OP_DONE) \
    case FICL_OP_CONSTANT: { \
        VM_CHECK_STACK_LOCAL(0, 1); \
        *dataTop++ = pWord->param[0]; \
        goto OP_DONE; \
    } \
    case FICL_OP_VALUE: { \
        VM_CHECK_STACK_LOCAL(0, 1); \
        *dataTop++ = pWord->param[0]; \
        goto OP_DONE; \
    } \
    case FICL_OP_2CONSTANT: { \
        VM_CHECK_STACK_LOCAL(0, 2); \
        *dataTop++ = pWord->param[0]; \
        *dataTop++ = pWord->param[1]; \
        goto OP_DONE; \
    } \
    case FICL_OP_VARIABLE: { \
        VM_CHECK_STACK_LOCAL(0, 1); \
        (dataTop++)->p = pWord->param; \
        goto OP_DONE; \
    } \
    case FICL_OP_CREATE: { \
        VM_CHECK_STACK_LOCAL(0, 1); \
        (dataTop++)->p = pWord->param + 1; \
        goto OP_DONE; \
    }

/* VM_OP_CASES_USER: used in the inner loop - USER index is in the imm field. */
#if FICL_WANT_USER
#define VM_OP_CASES_USER(OP_DONE) \
    VM_OP_LABEL(USER) { \
        VM_CHECK_STACK_LOCAL(0, 1); \
        (dataTop++)->p = &pVM->user[BC_IMM(bc)]; \
        VM_OP_DISPATCH(OP_DONE); \
    }
#else
#define VM_OP_CASES_USER(OP_DONE)
#endif

#define VM_OP_CASES_STEP_BREAK(OP_DONE) \
    VM_OP_LABEL(STEP_BREAK) { \
        pVM->pStack->sp = dataTop; \
        rStack->sp = returnTop; \
        pVM->ip = ip; \
        IF_FLOAT(pVM->fStack->sp = floatTop;) \
        pVM->runningWord = pVM->pSys->pStepBreak; \
        pVM->pSys->pStepBreak->code(pVM); \
        ip = pVM->ip; \
        dataTop = pVM->pStack->sp; \
        returnTop = rStack->sp; \
        IF_FLOAT(floatTop = pVM->fStack->sp;) \
        VM_OP_DISPATCH(OP_DONE); \
    }

#define VM_OP_SWITCH_INNER(OP_DONE) \
    switch (opcode) { \
        VM_OP_CASES_BASE(OP_DONE) \
        VM_OP_CASES_FLOAT(OP_DONE) \
        VM_OP_CASES_USER(OP_DONE) \
        VM_OP_CASES_IP(OP_DONE) \
        VM_OP_CASES_FLIT(OP_DONE) \
        VM_OP_CASES_STEP_BREAK(OP_DONE) \
        case FICL_OP_CALL: \
            break; /* fall through to CALL path */ \
        default: \
            assert(!"unexpected opcode in inner loop"); \
            FICL_UNREACHABLE(); \
    }

static char digits[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";


/**************************************************************************
                        v m B r a n c h R e l a t i v e
**
**************************************************************************/
void vmBranchRelative(FICL_VM *pVM, int offset)
{
    pVM->ip += offset;
    return;
}


/**************************************************************************
                        v m C r e a t e
** Creates a virtual machine either from scratch (if pVM is NULL on entry)
** or by resizing and reinitializing an existing VM to the specified stack
** sizes.
**************************************************************************/
FICL_VM *vmCreate(FICL_VM *pVM, unsigned nPStack, unsigned nRStack)
{
    if (pVM == NULL)
    {
        pVM = (FICL_VM *)ficlMalloc(sizeof (FICL_VM));
        assert (pVM);
        memset(pVM, 0, sizeof (FICL_VM));
    }

    if (pVM->pStack)
        stackDelete(pVM->pStack);
    pVM->pStack = stackCreate(nPStack);

    if (pVM->rStack)
        stackDelete(pVM->rStack);
    pVM->rStack = stackCreate(nRStack);

#if FICL_WANT_FLOAT
    if (pVM->fStack)
        stackDeleteFloat(pVM->fStack);
    pVM->fStack = stackCreateFloat(nPStack);
    pVM->fPrecision = 5; /* default float output precision */
#endif

    pVM->textOut = ficlTextOut;

    vmReset(pVM);
    return pVM;
}


/**************************************************************************
                        v m D e l e t e
** Free all memory allocated to the specified VM and its subordinate
** structures.
**************************************************************************/
void vmDelete (FICL_VM *pVM)
{
    if (pVM)
    {
        ficlFree(pVM->pStack);
        ficlFree(pVM->rStack);
#if FICL_WANT_FLOAT
        stackDeleteFloat(pVM->fStack);
#endif
        ficlFree(pVM);
    }

    return;
}


/**************************************************************************
                        v m E x e c u t e
** Sets up the specified word to be run by the inner interpreter.
** Executes the word's code part immediately, but in the case of
** colon definition, the definition itself needs the inner interp
** to complete. This does not happen until control reaches ficlExec
**************************************************************************/
void vmExecute(FICL_VM *pVM, FICL_WORD *pWord)
{
    pVM->runningWord = pWord;
    if (pWord->opcode != FICL_OP_CALL)
    {
        CELL *dataTop = pVM->pStack->sp;
        CELL * const dataBase = pVM->pStack->base;
#if FICL_ROBUST > 1
        CELL * const dataLimit = dataBase + pVM->pStack->nCells;
#endif
        FICL_STACK * const rStack = pVM->rStack;
        CELL *returnTop = rStack->sp;
#if FICL_WANT_FLOAT
        FICL_FLOAT *floatTop = pVM->fStack->sp;
#endif
        FICL_INT i;
        FICL_UNS u;
        CELL c, c2;
        FICL_OPCODE opcode = pWord->opcode;

        switch (opcode) {
            VM_OP_CASES_BASE(OP_DONE)
            VM_OP_CASES_FLOAT(OP_DONE)
            VM_OP_CASES_WORD(OP_DONE)
#if FICL_WANT_USER
            case FICL_OP_USER: {
                VM_CHECK_STACK_LOCAL(0, 1);
                (dataTop++)->p = &pVM->user[pWord->param[0].i];
                goto OP_DONE;
            }
#endif
#if FICL_WANT_FLOAT
            case FICL_OP_FCONSTANT: {
                FICL_FLOAT _f;
                VM_CHECK_FSTACK_LOCAL(0, 1);
                memcpy(&_f, pWord->param, sizeof(_f));
                *floatTop++ = _f;
                goto OP_DONE;
            }
#endif
            case FICL_OP_COLON: {
                (returnTop++)->p = pVM->ip;
                pVM->ip = pWord->param;
                goto OP_DONE;
            }
            case FICL_OP_DOES: {
                (dataTop++)->p = pWord->param + 1;
                (returnTop++)->p = pVM->ip;
                pVM->ip = (IPTYPE)(pWord->param[0].p);
                goto OP_DONE;
            }
            default:
                goto CALL_FALLBACK;
        }

OP_DONE:
        pVM->pStack->sp = dataTop;
        rStack->sp = returnTop;
#if FICL_WANT_FLOAT
        pVM->fStack->sp = floatTop;
#endif
        return;
    }

CALL_FALLBACK:
    pWord->code(pVM);
}

/**************************************************************************
                        v m S t e p
** Execute a single instruction.
**************************************************************************/
void vmStep(FICL_VM *pVM)
{
    FICL_WORD *pWord;
    CELL *dataTop = pVM->pStack->sp;
    CELL * const dataBase = pVM->pStack->base;
#if FICL_ROBUST > 1
    CELL * const dataLimit = dataBase + pVM->pStack->nCells;
#endif
    FICL_STACK * const rStack = pVM->rStack;
    CELL *returnTop = rStack->sp;
    CELL * const dictBase = pVM->pSys->dp->dict;
#if FICL_WANT_FLOAT
    FICL_FLOAT *floatTop = pVM->fStack->sp;
#endif
    IPTYPE ip = pVM->ip;

    FICL_INT i;
    FICL_UNS u;
    CELL c, c2;
    CELL bc;
    FICL_OPCODE opcode;

    bc = *ip++;
    opcode = BC_OP(bc);

    if (opcode != FICL_OP_CALL)
    {
        VM_OP_SWITCH_INNER(OP_DONE);
    }

    pWord = (FICL_WORD *)(ip++)->p;
    pVM->runningWord = pWord;
    pVM->pStack->sp = dataTop;
    rStack->sp = returnTop;
#if FICL_WANT_FLOAT
    pVM->fStack->sp = floatTop;
#endif
    pVM->ip = ip;

    pWord->code(pVM);

    return;

OP_DONE:
    pVM->pStack->sp = dataTop;
    rStack->sp = returnTop;
#if FICL_WANT_FLOAT
    pVM->fStack->sp = floatTop;
#endif
    pVM->ip = ip;
    return;
}


#if FICL_USE_COMPUTED_GOTO
/*
** Positional dispatch-table manifest matching FICL_OPCODE in ficl.h.
** Using positional initialization avoids C99 array designators (rejected by
** C++20 / g++), while the generated enum + static_asserts enforce exact 1:1
** correspondence with FICL_OPCODE at compile time.
*/
#define VM_DISPATCH_ENTRIES_PRE_USER(E) \
    E(FICL_OP_CALL,          CALL) \
    E(FICL_OP_DUP,           DUP) \
    E(FICL_OP_DROP,          DROP) \
    E(FICL_OP_SWAP,          SWAP) \
    E(FICL_OP_OVER,          OVER) \
    E(FICL_OP_ROT,           ROT) \
    E(FICL_OP_MINUS_ROT,     MINUS_ROT) \
    E(FICL_OP_PICK,          PICK) \
    E(FICL_OP_ROLL,          ROLL) \
    E(FICL_OP_MINUS_ROLL,    MINUS_ROLL) \
    E(FICL_OP_2DUP,          2DUP) \
    E(FICL_OP_2DROP,         2DROP) \
    E(FICL_OP_2SWAP,         2SWAP) \
    E(FICL_OP_2OVER,         2OVER) \
    E(FICL_OP_QUESTION_DUP,  QUESTION_DUP) \
    E(FICL_OP_FETCH,         FETCH) \
    E(FICL_OP_STORE,         STORE) \
    E(FICL_OP_2FETCH,        2FETCH) \
    E(FICL_OP_2STORE,        2STORE) \
    E(FICL_OP_PLUS_STORE,    PLUS_STORE) \
    E(FICL_OP_C_FETCH,       C_FETCH) \
    E(FICL_OP_C_STORE,       C_STORE) \
    E(FICL_OP_W_FETCH,       W_FETCH) \
    E(FICL_OP_W_STORE,       W_STORE) \
    E(FICL_OP_PLUS,          PLUS) \
    E(FICL_OP_MINUS,         MINUS) \
    E(FICL_OP_STAR,          STAR) \
    E(FICL_OP_SLASH,         SLASH) \
    E(FICL_OP_MOD,           MOD) \
    E(FICL_OP_SLASH_MOD,     SLASH_MOD) \
    E(FICL_OP_STAR_SLASH,    STAR_SLASH) \
    E(FICL_OP_STAR_SLASH_MOD, STAR_SLASH_MOD) \
    E(FICL_OP_ONE_PLUS,      ONE_PLUS) \
    E(FICL_OP_ONE_MINUS,     ONE_MINUS) \
    E(FICL_OP_TWO_STAR,      TWO_STAR) \
    E(FICL_OP_TWO_SLASH,     TWO_SLASH) \
    E(FICL_OP_NEGATE,        NEGATE) \
    E(FICL_OP_MAX,           MAX) \
    E(FICL_OP_MIN,           MIN) \
    E(FICL_OP_ZERO_LESS,     ZERO_LESS) \
    E(FICL_OP_ZERO_EQUALS,   ZERO_EQUALS) \
    E(FICL_OP_ZERO_GREATER,  ZERO_GREATER) \
    E(FICL_OP_LESS,          LESS) \
    E(FICL_OP_EQUALS,        EQUALS) \
    E(FICL_OP_GREATER,       GREATER) \
    E(FICL_OP_U_LESS,        U_LESS) \
    E(FICL_OP_AND,           AND) \
    E(FICL_OP_OR,            OR) \
    E(FICL_OP_XOR,           XOR) \
    E(FICL_OP_INVERT,        INVERT) \
    E(FICL_OP_LSHIFT,        LSHIFT) \
    E(FICL_OP_RSHIFT,        RSHIFT) \
    E(FICL_OP_TO_R,          TO_R) \
    E(FICL_OP_R_FROM,        R_FROM) \
    E(FICL_OP_R_FETCH,       R_FETCH) \
    E(FICL_OP_2TO_R,         2TO_R) \
    E(FICL_OP_2R_FROM,       2R_FROM) \
    E(FICL_OP_2R_FETCH,      2R_FETCH) \
    E(FICL_OP_DEPTH,         DEPTH) \
    E(FICL_OP_BRANCH,        BRANCH) \
    E(FICL_OP_BRANCH0,       BRANCH0) \
    E(FICL_OP_DO,            DO) \
    E(FICL_OP_QDO,           QDO) \
    E(FICL_OP_LOOP,          LOOP) \
    E(FICL_OP_PLOOP,         PLOOP) \
    E(FICL_OP_LIT,           LIT) \
    E(FICL_OP_2LIT,          2LIT) \
    E(FICL_OP_EXIT,          EXIT) \
    E(FICL_OP_SEMI,          SEMI) \
    E(FICL_OP_OF,            OF) \
    E(FICL_OP_LEAVE,         LEAVE) \
    E(FICL_OP_UNLOOP,        UNLOOP) \
    E(FICL_OP_COLON,         COLON) \
    E(FICL_OP_CONSTANT,      UNEXPECTED) \
    E(FICL_OP_2CONSTANT,     UNEXPECTED) \
    E(FICL_OP_VALUE,         VALUE) \
    E(FICL_OP_CREATE,        UNEXPECTED) \
    E(FICL_OP_DOES,          UNEXPECTED) \
    E(FICL_OP_VARIABLE,      UNEXPECTED)

#if FICL_WANT_USER
    #define VM_DISPATCH_ENTRIES_USER(E) \
        E(FICL_OP_USER,          USER)
#else
    #define VM_DISPATCH_ENTRIES_USER(E)
#endif

#define VM_DISPATCH_ENTRIES_MID(E) \
    E(FICL_OP_STRINGLIT,     STRINGLIT) \
    E(FICL_OP_CSTRINGLIT,    CSTRINGLIT)

#if FICL_WANT_FLOAT
    #define VM_DISPATCH_ENTRIES_FLOAT(E) \
        E(FICL_OP_FCONSTANT,     UNEXPECTED) \
        E(FICL_OP_FDUP,          FDUP) \
        E(FICL_OP_FDROP,         FDROP) \
        E(FICL_OP_FSWAP,         FSWAP) \
        E(FICL_OP_FOVER,         FOVER) \
        E(FICL_OP_FROT,          FROT) \
        E(FICL_OP_FMINUS_ROT,    FMINUS_ROT) \
        E(FICL_OP_FPICK,         FPICK) \
        E(FICL_OP_FROLL,         FROLL) \
        E(FICL_OP_FMINUS_ROLL,   FMINUS_ROLL) \
        E(FICL_OP_F2DUP,         F2DUP) \
        E(FICL_OP_F2DROP,        F2DROP) \
        E(FICL_OP_F2SWAP,        F2SWAP) \
        E(FICL_OP_F2OVER,        F2OVER) \
        E(FICL_OP_FQUESTION_DUP, FQUESTION_DUP) \
        E(FICL_OP_FPLUS,         FPLUS) \
        E(FICL_OP_FMINUS,        FMINUS) \
        E(FICL_OP_FSTAR,         FSTAR) \
        E(FICL_OP_FSLASH,        FSLASH) \
        E(FICL_OP_FNEGATE,       FNEGATE) \
        E(FICL_OP_FABS,          FABS) \
        E(FICL_OP_FMAX,          FMAX) \
        E(FICL_OP_FMIN,          FMIN) \
        E(FICL_OP_FPLUS_STORE,   FPLUS_STORE) \
        E(FICL_OP_FFETCH,        FFETCH) \
        E(FICL_OP_FSTORE,        FSTORE) \
        E(FICL_OP_F0LESS,        F0LESS) \
        E(FICL_OP_F0EQUALS,      F0EQUALS) \
        E(FICL_OP_F0GREATER,     F0GREATER) \
        E(FICL_OP_FLESS,         FLESS) \
        E(FICL_OP_FCLOSE,        FCLOSE) \
        E(FICL_OP_FEQUAL,        FEQUAL) \
        E(FICL_OP_FGREATER,      FGREATER) \
        E(FICL_OP_FDEPTH,        FDEPTH) \
        E(FICL_OP_S_TO_F,        S_TO_F) \
        E(FICL_OP_F_TO_S,        F_TO_S) \
        E(FICL_OP_FPLUS_I,       FPLUS_I) \
        E(FICL_OP_FMINUS_I,      FMINUS_I) \
        E(FICL_OP_FSTAR_I,       FSTAR_I) \
        E(FICL_OP_FSLASH_I,      FSLASH_I) \
        E(FICL_OP_I_MINUS_F,     I_MINUS_F) \
        E(FICL_OP_I_SLASH_F,     I_SLASH_F)
    #define VM_DISPATCH_ENTRIES_FLIT(E) \
        E(FICL_OP_FLIT,          FLIT)
#else
    #define VM_DISPATCH_ENTRIES_FLOAT(E)
    #define VM_DISPATCH_ENTRIES_FLIT(E)
#endif

#define VM_DISPATCH_ENTRIES_EXT(E) \
    E(FICL_OP_ADDRLIT,       ADDRLIT) \
    E(FICL_OP_WIDLIT,        WIDLIT) \
    E(FICL_OP_DOES_CALL,     DOES_CALL)

#define VM_DISPATCH_ENTRIES_END(E) \
    E(FICL_OP_STEP_BREAK,    STEP_BREAK)

#define VM_DISPATCH_ALL(E) \
    VM_DISPATCH_ENTRIES_PRE_USER(E) \
    VM_DISPATCH_ENTRIES_USER(E) \
    VM_DISPATCH_ENTRIES_MID(E) \
    VM_DISPATCH_ENTRIES_FLOAT(E) \
    VM_DISPATCH_ENTRIES_EXT(E) \
    VM_DISPATCH_ENTRIES_FLIT(E) \
    VM_DISPATCH_ENTRIES_END(E)

#define VM_DT_ENUM(op, lbl)   VM_DT_IDX_##op,
#define VM_DT_ASSERT(op, lbl) static_assert((int)VM_DT_IDX_##op == (int)op, "dispatch table order mismatch: " #op);
#define VM_DT_ADDR(op, lbl)   &&L_FICL_OP_##lbl,

#define VM_DT_PAD_1   &&L_FICL_OP_UNEXPECTED,
#define VM_DT_PAD_2   VM_DT_PAD_1  VM_DT_PAD_1
#define VM_DT_PAD_4   VM_DT_PAD_2  VM_DT_PAD_2
#define VM_DT_PAD_8   VM_DT_PAD_4  VM_DT_PAD_4
#define VM_DT_PAD_16  VM_DT_PAD_8  VM_DT_PAD_8
#define VM_DT_PAD_32  VM_DT_PAD_16 VM_DT_PAD_16
#define VM_DT_PAD_64  VM_DT_PAD_32 VM_DT_PAD_32

/* Pad positional dispatchTable[] to cover all 256 possible 8-bit opcodes. */
#define VM_DT_PAD_BASE \
    VM_DT_PAD_64 VM_DT_PAD_32 VM_DT_PAD_16 VM_DT_PAD_8 VM_DT_PAD_4 VM_DT_PAD_2 VM_DT_PAD_1
#if !FICL_WANT_USER
    #define VM_DT_PAD_USER VM_DT_PAD_1
#else
    #define VM_DT_PAD_USER
#endif
#if !FICL_WANT_FLOAT
    #define VM_DT_PAD_FLOAT VM_DT_PAD_32 VM_DT_PAD_8 VM_DT_PAD_2 VM_DT_PAD_1
#else
    #define VM_DT_PAD_FLOAT
#endif
#endif /* FICL_USE_COMPUTED_GOTO */


/**************************************************************************
                        v m I n n e r L o o p
** The heart of the VM, this is the loop that executes instructions for colon
** definitions.
**************************************************************************/
FICL_VM_OPTIMIZE
void vmInnerLoop(FICL_VM *pVM)
{
    FICL_WORD *pWord;
    CELL *dataTop = pVM->pStack->sp;
    CELL * const dataBase = pVM->pStack->base;
#if FICL_ROBUST > 1
    CELL * const dataLimit = dataBase + pVM->pStack->nCells;
#endif
    FICL_STACK * const rStack = pVM->rStack;
    CELL *returnTop = rStack->sp;
    CELL * const dictBase = pVM->pSys->dp->dict;
#if FICL_WANT_FLOAT
    FICL_FLOAT *floatTop = pVM->fStack->sp;
#endif
    IPTYPE ip = pVM->ip;

    FICL_INT i;
    FICL_UNS u;
    CELL c, c2;
    CELL bc;
    FICL_OPCODE opcode;

#if FICL_USE_COMPUTED_GOTO
#if defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wpedantic"
#endif
    enum {
        VM_DISPATCH_ALL(VM_DT_ENUM)
        VM_DT_COUNT
    };
    VM_DISPATCH_ALL(VM_DT_ASSERT)
    static_assert((int)VM_DT_COUNT == (int)FICL_OP_COUNT,
                  "dispatch table size mismatch");

    __extension__ static const void * const dispatchTable[] = {
        VM_DISPATCH_ALL(VM_DT_ADDR)
        VM_DT_PAD_BASE
        VM_DT_PAD_USER
        VM_DT_PAD_FLOAT
    };
    static_assert(sizeof(dispatchTable) / sizeof(dispatchTable[0]) == 256,
                  "dispatch table must cover all 256 8-bit opcodes");

#undef VM_OP_LABEL
#undef VM_OP_DISPATCH
#define VM_OP_LABEL(name) L_FICL_OP_##name:
#define VM_OP_DISPATCH(lbl) \
    do { \
        const void *_next; \
        bc = *ip++; \
        opcode = BC_OP(bc); \
        _next = dispatchTable[opcode]; \
        FICL_DISPATCH_BARRIER(_next); \
        goto *_next; \
    } while (0)

    VM_OP_DISPATCH(OP_CONTINUE);

    VM_OP_CASES_BASE(OP_CONTINUE)
    VM_OP_CASES_FLOAT(OP_CONTINUE)
    VM_OP_CASES_USER(OP_CONTINUE)
    VM_OP_CASES_IP(OP_CONTINUE)
    VM_OP_CASES_FLIT(OP_CONTINUE)
    VM_OP_CASES_STEP_BREAK(OP_CONTINUE)

L_FICL_OP_CALL:
    pWord = (FICL_WORD *)(ip++)->p;
    pVM->runningWord = pWord;
    pVM->pStack->sp = dataTop;
    rStack->sp = returnTop;
#if FICL_WANT_FLOAT
    pVM->fStack->sp = floatTop;
#endif
    pVM->ip = ip;

    pWord->code(pVM);

    dataTop = pVM->pStack->sp;
    returnTop = rStack->sp;
#if FICL_WANT_FLOAT
    floatTop = pVM->fStack->sp;
#endif
    ip = pVM->ip;
    VM_OP_DISPATCH(OP_CONTINUE);

L_FICL_OP_UNEXPECTED:
    assert(!"unexpected opcode in inner loop");
    FICL_UNREACHABLE();

#undef VM_OP_LABEL
#undef VM_OP_DISPATCH
#if defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic pop
#endif
#else
    for (;;)
    {
        bc = *ip++;
        opcode = BC_OP(bc);

        VM_OP_SWITCH_INNER(OP_CONTINUE);

        pWord = (FICL_WORD *)(ip++)->p;
        pVM->runningWord = pWord;
        pVM->pStack->sp = dataTop;
        rStack->sp = returnTop;
#if FICL_WANT_FLOAT
        pVM->fStack->sp = floatTop;
#endif
        pVM->ip = ip;

        pWord->code(pVM);

        dataTop = pVM->pStack->sp;
        returnTop = rStack->sp;
#if FICL_WANT_FLOAT
        floatTop = pVM->fStack->sp;
#endif
        ip = pVM->ip;
        continue;

OP_CONTINUE:
        continue;
    }
#endif /* FICL_USE_COMPUTED_GOTO */
}

/**************************************************************************
                        v m G e t D i c t
** Returns the address dictionary for this VM's system
**************************************************************************/
FICL_DICT  *vmGetDict(FICL_VM *pVM)
{
    assert(pVM);
    return pVM->pSys->dp;
}


/**************************************************************************
                        v m G e t S t r i n g
** Parses a string out of the VM input buffer and copies up to the first
** FICL_STRING_MAX characters to the supplied destination buffer, a
** FICL_STRING. The destination string is NULL terminated.
**
** Returns the address of the first unused character in the dest buffer.
**************************************************************************/
char *vmGetString(FICL_VM *pVM, FICL_STRING *spDest, char delimiter)
{
    STRINGINFO si = vmParseStringEx(pVM, delimiter, false);

    if (SI_COUNT(si) > FICL_STRING_MAX)
    {
        SI_SETLEN(si, FICL_STRING_MAX);
    }

    strncpy(spDest->text, SI_PTR(si), SI_COUNT(si));
    spDest->text[SI_COUNT(si)] = '\0';
    spDest->count = (FICL_COUNT)SI_COUNT(si);

    return spDest->text + SI_COUNT(si) + 1;
}


/**************************************************************************
                        v m G e t W o r d
** vmGetWord calls vmGetWord0 repeatedly until it gets a string with
** non-zero length.
**************************************************************************/
STRINGINFO vmGetWord(FICL_VM *pVM)
{
    STRINGINFO si = vmGetWord0(pVM);

    if (SI_COUNT(si) == 0)
    {
        vmThrow(pVM, VM_RESTART);
    }

    return si;
}


/**************************************************************************
                        v m G e t W o r d 0
** Skip leading whitespace and parse a space delimited word from the tib.
** Returns the start address and length of the word. Updates the tib
** to reflect characters consumed, including the trailing delimiter.
** If there's nothing of interest in the tib, returns zero. This function
** does not use vmParseString because it uses isspace() rather than a
** single  delimiter character.
**************************************************************************/
STRINGINFO vmGetWord0(FICL_VM *pVM)
{
    const char *pSrc = vmGetInBuf(pVM);
    const char *pEnd = vmGetInBufEnd(pVM);
    STRINGINFO si;
    FICL_UNS count = 0;
    char ch = 0;

    pSrc = skipSpace(pSrc, pEnd);
    SI_SETPTR(si, pSrc);

#if 0
    for (ch = *pSrc; (pEnd != pSrc) && !isspace(ch); ch = *++pSrc)
    {
        count++;
    }
#else
    /* Changed to make Purify happier.  --lch */
    for (;;)
    {
        if (pEnd == pSrc)
            break;
        ch = *pSrc;
        if (isspace(ch))
            break;
        count++;
        pSrc++;
    }
#endif

    SI_SETLEN(si, count);

    if ((pEnd != pSrc) && isspace(ch))    /* skip one trailing delimiter */
        pSrc++;

    vmUpdateTib(pVM, pSrc);

    return si;
}


/**************************************************************************
                        v m G e t W o r d T o S c r
** Does vmGetWord and copies the result to the scratch buffer as a NULL terminated
** string. Returns the length of the string. If the string is too long
** to fit in the scratch buffer, it is truncated.
**************************************************************************/
int vmGetWordToScr(FICL_VM *pVM)
{
    STRINGINFO si;
    char *cp = pVM->scratch;
    si = vmGetWord(pVM);

    if (SI_COUNT(si) > nSCRATCH-1)
        SI_SETLEN(si, nSCRATCH-1);

    strncpy(cp, SI_PTR(si), SI_COUNT(si));
    cp[SI_COUNT(si)] = '\0';
    return (int)(SI_COUNT(si));
}


/**************************************************************************
                        v m P a r s e S t r i n g
** Parses a string out of the input buffer using the delimiter
** specified. Skips leading delimiters, marks the start of the string,
** and counts characters to the next delimiter it encounters. It then
** updates the vm input buffer to consume all these chars, including the
** trailing delimiter.
** Returns the address and length of the parsed string, not including the
** trailing delimiter.
**************************************************************************/
STRINGINFO vmParseString(FICL_VM *pVM, char delim)
{
    return vmParseStringEx(pVM, delim, true);
}

STRINGINFO vmParseStringEx(FICL_VM *pVM, char delim, bool fSkipLeading)
{
    STRINGINFO si;
    const char *pSrc = vmGetInBuf(pVM);
    const char *pEnd = vmGetInBufEnd(pVM);
    char ch;

    if (fSkipLeading)
    {                       /* skip lead delimiters */
        while ((pSrc != pEnd) && (*pSrc == delim))
            pSrc++;
    }

    SI_SETPTR(si, pSrc);    /* mark start of text */

    for (ch = *pSrc; (pSrc != pEnd)
                  && (ch != delim)
                  && (ch != '\r')
                  && (ch != '\n'); ch = *++pSrc)
    {
        ;                   /* find next delimiter or end of line */
    }

                            /* set length of result */
    SI_SETLEN(si, pSrc - SI_PTR(si));

    if ((pSrc != pEnd) && (*pSrc == delim))     /* gobble trailing delimiter */
        pSrc++;

    vmUpdateTib(pVM, pSrc);
    return si;
}


/**************************************************************************
                        v m P o p
**
**************************************************************************/
CELL vmPop(FICL_VM *pVM)
{
    return stackPop(pVM->pStack);
}


/**************************************************************************
                        v m P u s h
**
**************************************************************************/
void vmPush(FICL_VM *pVM, CELL c)
{
    stackPush(pVM->pStack, c);
    return;
}


/**************************************************************************
                        v m P o p I P
**
**************************************************************************/
void vmPopIP(FICL_VM *pVM)
{
    pVM->ip = (IPTYPE)(stackPopPtr(pVM->rStack));
    return;
}


/**************************************************************************
                        v m P u s h I P
**
**************************************************************************/
void vmPushIP(FICL_VM *pVM, IPTYPE newIP)
{
    stackPushPtr(pVM->rStack, (void *)pVM->ip);
    pVM->ip = newIP;
    return;
}


/**************************************************************************
                        v m P u s h T i b
** Binds the specified input string to the VM and clears >IN (the index)
**************************************************************************/
void vmPushTib(FICL_VM *pVM, const char *text, FICL_INT nChars, TIB *pSaveTib)
{
    if (pSaveTib)
    {
        *pSaveTib = pVM->tib;
    }

    pVM->tib.cp = text;
    pVM->tib.end = text + nChars;
    pVM->tib.index = 0;
}


void vmPopTib(FICL_VM *pVM, TIB *pTib)
{
    if (pTib)
    {
        pVM->tib = *pTib;
    }
    return;
}


/**************************************************************************
                        v m Q u i t
**
**************************************************************************/
void vmQuit(FICL_VM *pVM)
{
    if (pVM->pSys)                      /* not yet set while vmCreate resets */
        ficlDebugQuit(pVM);
    stackReset(pVM->rStack);
    pVM->fRestart    = false;
    pVM->ip          = NULL;
    pVM->runningWord = NULL;
    pVM->state       = INTERPRET;
    pVM->tib.cp      = NULL;
    pVM->tib.end     = NULL;
    pVM->tib.index   = 0;
    pVM->pad[0]      = '\0';
    pVM->sourceID.i  = 0;
    return;
}


/**************************************************************************
                        v m R e s e t
**
**************************************************************************/
void vmReset(FICL_VM *pVM)
{
    vmQuit(pVM);
    stackReset(pVM->pStack);
#if FICL_WANT_FLOAT
    stackResetFloat(pVM->fStack);
#endif
    pVM->base        = 10;
    return;
}


/**************************************************************************
                        v m S e t T e x t O u t
** Binds the specified output callback to the vm. If you pass NULL,
** binds the default output function (ficlTextOut)
**************************************************************************/
void vmSetTextOut(FICL_VM *pVM, OUTFUNC textOut)
{
    if (textOut)
        pVM->textOut = textOut;
    else
        pVM->textOut = ficlTextOut;

    return;
}


/**************************************************************************
                        v m T e x t O u t
** Feeds text to the vm's output callback
**************************************************************************/
void vmTextOut(FICL_VM *pVM, const char *text, bool fNewline)
{
    assert(pVM);
    assert(pVM->textOut);
    assert(text);
    (pVM->textOut)(pVM, text, fNewline);

    return;
}


/**************************************************************************
                        v m T h r o w
**
**************************************************************************/
void vmThrow(FICL_VM *pVM, int except)
{
    if (pVM->pState)
        FICL_LONGJMP(*(pVM->pState), except);
}

FICL_NORETURN void vmThrowErr(FICL_VM *pVM, const char *fmt, ...)
{
    va_list va;
    va_start(va, fmt);
    vsnprintf(pVM->scratch, sizeof(pVM->scratch), fmt, va);
    vmTextOut(pVM, pVM->scratch, true);
    va_end(va);
    FICL_LONGJMP(*(pVM->pState), VM_ERREXIT);
}

FICL_NORETURN void vmThrowOverflow(FICL_VM *pVM)
{
    vmTextOut(pVM, "Error: Stack overflow", true);
    FICL_LONGJMP(*(pVM->pState), VM_ERREXIT);
}

FICL_NORETURN void vmThrowUnderflow(FICL_VM *pVM)
{
    vmTextOut(pVM, "Error: Stack underflow", true);
    FICL_LONGJMP(*(pVM->pState), VM_ERREXIT);
}


/**************************************************************************
                        v m S i g i n t
** Interrupt the VM's inner loop from a POSIX signal handler. Causes the VM
** to longjmp back to the nearest exception recovery point with VM_INTERRUPT.
** Safe to call from POSIX signal handlers on targets that use siglongjmp.
**************************************************************************/
void vmSigint(FICL_VM *pVM)
{
    if (pVM->pState)
        FICL_LONGJMP(*(pVM->pState), VM_INTERRUPT);
}

#if FICL_WANT_INTERRUPT
/**************************************************************************
                        v m I n t e r r u p t
** Interrupt the VM's inner loop from a hardware ISR or watchdog timer.
** Sets a volatile flag and redirects the VM's instruction pointer to the
** interrupt-exit word so the inner loop breaks at the next backward branch
** or non-inlined word call.
** Safe to call from hardware ISRs: only a volatile flag write and a
** pointer-width store - no longjmp.
** Call vmAcknowledgeInterrupt() after handling the interrupt to clear the
** flag; until then any subsequent ficlExec call will also be interrupted.
**************************************************************************/
void vmInterrupt(FICL_VM *pVM)
{
    pVM->interrupt = 1;
    pVM->ip = pVM->pSys->pInterruptExitCode;
}

#endif /* FICL_WANT_INTERRUPT */

/**************************************************************************
                        w o r d I s I m m e d i a t e
**
**************************************************************************/
bool wordIsImmediate(FICL_WORD *pFW)
{
    return (pFW != NULL) && (pFW->flags & FW_IMMEDIATE);
}


/**************************************************************************
                        w o r d I s C o m p i l e O n l y
**
**************************************************************************/
bool wordIsCompileOnly(FICL_WORD *pFW)
{
    return (pFW != NULL) && (pFW->flags & FW_COMPILE);
}


/**************************************************************************
                        s t r r e v
**
**************************************************************************/
char *ficlStrrev(char *string )
{                               /* reverse a string in-place */
    int i = strlen(string);
    char *p1 = string;          /* first char of string */
    char *p2 = string + i - 1;  /* last non-NULL char of string */
    char c;

    if (i > 1)
    {
        while (p1 < p2)
        {
            c = *p2;
            *p2 = *p1;
            *p1 = c;
            p1++; p2--;
        }
    }

    return string;
}


/**************************************************************************
                        d i g i t _ t o _ c h a r
**
**************************************************************************/
char digit_to_char(int value)
{
    return digits[value];
}


/**************************************************************************
                        i s P o w e r O f T w o
** Tests whether supplied argument is an integer power of 2 (2**n)
** where 32 > n > 1, and returns n if so. Otherwise returns zero.
**************************************************************************/
int isPowerOfTwo(FICL_UNS u)
{
    int i = 1;
    FICL_UNS t = 2;

    for (; ((t <= u) && (t != 0)); i++, t <<= 1)
    {
        if (u == t)
            return i;
    }

    return 0;
}


/**************************************************************************
                        l t o a   &   u l t o a
**
**************************************************************************/
static char *ltoaFactor( FICL_UNS value, char *string, int radix )
{
    char *cp = string;
    int pwr = isPowerOfTwo((FICL_UNS)radix);
    assert(radix > 1);
    assert(radix < 37);
    assert(string);

    if (value == 0)
        *cp++ = '0';
    else if (pwr != 0)
    {
        FICL_UNS v = value;
        FICL_UNS mask = ~(~0u << pwr);
        while (v)
        {
            *cp++ = digits[v & mask];
            v >>= pwr;
        }
    }
    else
    {
        UNSQR result;
        DPUNS v;
        v.hi = 0;
        v.lo = value;
        while (v.lo)
        {
            result = ficlLongDiv(v, (FICL_UNS)radix);
            *cp++ = digits[result.rem];
            v.lo = result.quot;
        }
    }

    *cp = '\0';
    return cp;
}


char *ficlLtoa( FICL_INT value, char *string, int radix )
{                               /* convert long to string, any base */
    int isNeg = (value < 0);
    FICL_UNS uval = isNeg ? ((FICL_UNS)0 - (FICL_UNS)value) : (FICL_UNS)value;

    char *cp = ltoaFactor( uval, string, radix );

    if (isNeg)
        *cp++ = '-';

    *cp++ = '\0';

    return ficlStrrev(string);
}


char *ficlUltoa(FICL_UNS value, char *string, int radix )
{                               /* convert long to string, any base */
    char *cp = ltoaFactor( value, string, radix );
    *cp++ = '\0';
    return ficlStrrev(string);
}


/**************************************************************************
                        s t r i n c m p
** Case-insensitive ASCII prefix comparison.
**************************************************************************/
int strincmp(const char *cp1, const char *cp2, FICL_UNS count)
{
    for (; 0 < count; ++cp1, ++cp2, --count)
    {
        UNS8 c1 = (UNS8)*cp1;
        UNS8 c2 = (UNS8)*cp2;

        if (c1 != c2)
        {
            if ((UNS8)(c1 - 'A') <= (UNS8)('Z' - 'A'))
                c1 = (UNS8)(c1 | 0x20u);
            if ((UNS8)(c2 - 'A') <= (UNS8)('Z' - 'A'))
                c2 = (UNS8)(c2 | 0x20u);
            if (c1 != c2)
                return (int)c1 - (int)c2;
        }
        else if (c1 == '\0')
        {
            return 0;
        }
    }
    return 0;
}

/**************************************************************************
                        s k i p S p a c e
** Given a string pointer, returns a pointer to the first non-space
** char of the string, or to the NULL terminator if no such char found.
** If the pointer reaches "end" first, stop there. Pass NULL to
** suppress this behavior.
**************************************************************************/
const char *skipSpace(const char *cp, const char *end)
{
    assert(cp);

    while ((cp != end) && isspace(*cp))
        cp++;

    return cp;
}
