/*******************************************************************
** d i c t . c
** Forth Inspired Command Language - dictionary methods
** Author: John W Sadler
** Created: 19 July 1997
** $Id: dict.c,v 1.12 2001-10-28 10:59:22-08 jsadler Exp jsadler $
*******************************************************************/
/*
** This file implements the dictionary -- FICL's model of
** memory management. All FICL words are stored in the
** dictionary. A word is a named chunk of data with its
** associated code. FICL treats all words the same, even
** precompiled ones, so your words become first-class
** extensions of the language. You can even define new
** control structures.
**
** 29 jun 1998 (sadler) added variable sized hash table support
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
#include <string.h>
#include "ficl.h"

static char *dictCopyName(FICL_DICT *pDict, STRINGINFO si);

static inline UNS8 hashFoldAscii(UNS8 c)
{
    return (UNS8)(c | (((UNS8)(c - 'A') <= (UNS8)('Z' - 'A')) ? 0x20u : 0u));
}

static inline bool hashNameMatch(const char *cp1, const char *cp2, FICL_UNS count)
{
    for (; count > 0; ++cp1, ++cp2, --count)
    {
        UNS8 c1 = (UNS8)*cp1;
        UNS8 c2 = (UNS8)*cp2;

        if (c1 != c2)
        {
            if (hashFoldAscii(c1) != hashFoldAscii(c2))
                return false;
        }
        else if (c1 == '\0')
        {
            return true;
        }
    }
    return true;
}

/**************************************************************************
                        d i c t A b o r t D e f i n i t i o n
** Abort a definition in process: reclaim its memory and unlink it
** from the dictionary list. Assumes that there is a smudged
** definition in process...otherwise does nothing.
** NOTE: this function is not smart enough to unlink a word that
** has been successfully defined (ie linked into a hash). It
** only works for defs in process. If the def has been unsmudged,
** nothing happens.
**************************************************************************/
void dictAbortDefinition(FICL_DICT *pDict)
{
    FICL_WORD *pFW;
    ficlLockDictionary(true);
    pFW = pDict->smudge;

    if (pFW->flags & FW_SMUDGE)
        pDict->here = (CELL *)pFW->name;

    ficlLockDictionary(false);
    return;
}


/**************************************************************************
                        a l i g n P t r
** Aligns the given pointer to CELL_ALIGN address units.
** CELL_ALIGN guaranteed to be >0
** Returns the aligned pointer value.
**************************************************************************/
void *alignPtr(void *ptr)
{
    uintptr_t addr = (uintptr_t)ptr;

    addr = (addr + (uintptr_t)CELL_ALIGN_ADD) & ~(uintptr_t)CELL_ALIGN_ADD;
    return (void *)addr;
}


/**************************************************************************
                        d i c t A l i g n
** Align the dictionary's free space pointer
**************************************************************************/
void dictAlign(FICL_DICT *pDict)
{
    pDict->here = (CELL *)alignPtr(pDict->here);
}

#if FICL_WANT_FLOAT
/**************************************************************************
                        d i c t A l i g n F l o a t
** Align the dictionary pointer (HERE) to FICL_FLOAT size.
**************************************************************************/
void dictAlignFloat(FICL_DICT *pDict)
{
    uintptr_t addr;

    if (FICL_FLOAT_ALIGN_BYTES <= sizeof(CELL))
        return;

    addr = (uintptr_t)pDict->here;
    addr = (addr + FICL_FLOAT_ALIGN_MASK) & ~FICL_FLOAT_ALIGN_MASK;
    pDict->here = (CELL *)addr;
    return;
}
#endif


/**************************************************************************
                        d i c t A l l o t
** Allocate or remove n chars of dictionary space, with
** checks for underrun and overrun
**************************************************************************/
int dictAllot(FICL_DICT *pDict, int n)
{
    const char *cp = (const char *)pDict->here;
#if FICL_ROBUST
    if (n > 0)
    {
        if ((unsigned)n <= dictCellsAvail(pDict) * sizeof (CELL))
            cp += n;
        else
            return 1;       /* dict is full */
    }
    else
    {
        n = -n;
        if ((unsigned)n <= dictCellsUsed(pDict) * sizeof (CELL))
            cp -= n;
        else                /* prevent underflow */
            cp -= dictCellsUsed(pDict) * sizeof (CELL);
    }
#else
    cp += n;
#endif
    pDict->here = PTRtoCELL cp;
    return 0;
}


/**************************************************************************
                        d i c t A l l o t C e l l s
** Reserve space for the requested number of cells in the
** dictionary. If nCells < 0 , removes space from the dictionary.
**************************************************************************/
int dictAllotCells(FICL_DICT *pDict, int nCells)
{
#if FICL_ROBUST
    if (nCells > 0)
    {
        if (nCells <= (int)dictCellsAvail(pDict))
            pDict->here += nCells;
        else
            return 1;       /* dict is full */
    }
    else
    {
        nCells = -nCells;
        if (nCells <= (int)dictCellsUsed(pDict))
            pDict->here -= nCells;
        else                /* prevent underflow */
            pDict->here -= dictCellsUsed(pDict);
    }
#else
    pDict->here += nCells;
#endif
    return 0;
}


/**************************************************************************
                        d i c t A p p e n d C e l l
** Append the specified cell to the dictionary
**************************************************************************/
void dictAppendCell(FICL_DICT *pDict, CELL c)
{
    *pDict->here++ = c;
    return;
}

#if FICL_WANT_FLOAT
/**************************************************************************
                        d i c t A p p e n d F l o a t
** Append the specified FICL_FLOAT to the dictionary.
**************************************************************************/
void dictAppendFloat(FICL_DICT *pDict, FICL_FLOAT f)
{
    /*
    ** Store floats densely in cells. Use falign explicitly when needed.
    */
    memcpy(pDict->here, &f, sizeof(f));
    pDict->here += FICL_FLOAT_CELLS;
    return;
}
#endif


/**************************************************************************
                        d i c t A p p e n d C h a r
** Append the specified char to the dictionary
**************************************************************************/
void dictAppendChar(FICL_DICT *pDict, char c)
{
    char *cp = (char *)pDict->here;
    *cp++ = c;
    pDict->here = PTRtoCELL cp;
    return;
}


/**************************************************************************
                        d i c t A p p e n d W o r d
** Create a new word in the dictionary with the specified
** name, code, and flags. Name must be NULL-terminated.
**************************************************************************/
FICL_WORD *dictAppendWord(FICL_DICT *pDict,
                          const char *name,
                          FICL_CODE pCode,
                          UNS8 flags)
{
    STRINGINFO si;
    SI_SETLEN(si, strlen(name));
    SI_SETPTR(si, name);
    return dictAppendWord2(pDict, si, pCode, flags);
}

/**************************************************************************
                        d i c t A p p e n d O p W o r d
** Create a new word in the dictionary with the specified
** name, code, flags, and opcode. Name must be NULL-terminated.
**************************************************************************/
FICL_WORD *dictAppendOpWord(FICL_DICT *pDict,
                            const char *name,
                            FICL_OPCODE opcode,
                            UNS8 flags)
{
    STRINGINFO si;
    SI_SETLEN(si, strlen(name));
    SI_SETPTR(si, name);
    return dictAppendOpWord2(pDict, si, opcode, flags);
}

FICL_WORD *dictAppendOpWord2(FICL_DICT *pDict,
                             STRINGINFO si,
                             FICL_OPCODE opcode,
                             UNS8 flags)
{
    FICL_WORD *pFW = dictAppendWord2(pDict, si, NULL, flags);
    pFW->opcode = opcode;
    return pFW;
}


/**************************************************************************
                        d i c t A p p e n d W o r d 2
** Create a new word in the dictionary with the specified
** STRINGINFO, code, and flags. Does not require a NULL-terminated
** name.
**************************************************************************/
FICL_WORD *dictAppendWord2(FICL_DICT *pDict,
                           STRINGINFO si,
                           FICL_CODE pCode,
                           UNS8 flags)
{
    FICL_COUNT len  = (FICL_COUNT)SI_COUNT(si);
    char *pName;
    FICL_WORD *pFW;

    ficlLockDictionary(true);

    /*
    ** NOTE: dictCopyName advances "here" as a side-effect.
    ** It must execute before pFW is initialized.
    */
    pName         = dictCopyName(pDict, si);
    pFW           = (FICL_WORD *)pDict->here;
    pDict->smudge = pFW;
    pFW->hash     = hashHashCode(si);
    pFW->code     = pCode;
    pFW->flags    = (UNS8)(flags | FW_SMUDGE);
    pFW->nName    = len;
    pFW->name     = pName;
    pFW->opcode   = FICL_OP_CALL;
    /*
    ** Point "here" to first cell of new word's param area...
    */
    pDict->here   = pFW->param;

    if (!(flags & FW_SMUDGE))
        dictUnsmudge(pDict);

    ficlLockDictionary(false);
    return pFW;
}


/**************************************************************************
                        d i c t A p p e n d U N S
** Append the specified FICL_UNS to the dictionary
**************************************************************************/
void dictAppendUNS(FICL_DICT *pDict, FICL_UNS u)
{
    *pDict->here++ = LVALUEtoCELL(u);
    return;
}


/**************************************************************************
                        d i c t C e l l s A v a i l
** Returns the number of empty cells left in the dictionary
**************************************************************************/
unsigned dictCellsAvail(FICL_DICT *pDict)
{
    assert(pDict->size >= dictCellsUsed(pDict));
    return pDict->size - dictCellsUsed(pDict);
}


/**************************************************************************
                        d i c t C e l l s U s e d
** Returns the number of cells consumed in the dicionary
**************************************************************************/
unsigned dictCellsUsed(FICL_DICT *pDict)
{
    return pDict->here - pDict->dict;
}


/**************************************************************************
                        d i c t C h e c k
** Checks the dictionary for corruption and throws appropriate
** errors.
** Input: +n number of ADDRESS UNITS (not Cells) proposed to allot
**        -n number of ADDRESS UNITS proposed to de-allot
**         0 just do a consistency check
**************************************************************************/
void dictCheck(FICL_DICT *pDict, FICL_VM *pVM, int n)
{
    if ((n >= 0) && ((int)dictCellsAvail(pDict) * (int)sizeof(CELL) < n))
    {
        vmThrowErr(pVM, "Error: dictionary full");
    }

    if ((n <= 0) && ((int)dictCellsUsed(pDict) * (int)sizeof(CELL) < -n))
    {
        vmThrowErr(pVM, "Error: dictionary underflow");
    }

    if (pDict->nLists > FICL_DEFAULT_VOCS)
    {
        dictResetSearchOrder(pDict);
        vmThrowErr(pVM, "Error: search order overflow");
    }
    else if (pDict->nLists < 0)
    {
        dictResetSearchOrder(pDict);
        vmThrowErr(pVM, "Error: search order underflow");
    }

    return;
}


/**************************************************************************
                        d i c t C o p y N a m e
** Copy up to nFICLNAME characters of the name specified by si into
** the dictionary starting at "here", then NULL-terminate the name,
** point "here" to the next available byte, and return the address of
** the beginning of the name. Used by dictAppendWord.
** N O T E S :
** 1. "here" is guaranteed to be aligned after this operation.
** 2. If the string has zero length, align and return "here"
**************************************************************************/
static char *dictCopyName(FICL_DICT *pDict, STRINGINFO si)
{
    char *oldCP      = (char *)pDict->here;
    char *cp         = oldCP;
    const char *name = SI_PTR(si);
    int   i          = SI_COUNT(si);

    if (i == 0)
    {
        dictAlign(pDict);
        return (char *)pDict->here;
    }

    if (i > nFICLNAME)
        i = nFICLNAME;

    for (; i > 0; --i)
    {
        *cp++ = *name++;
    }

    *cp++ = '\0';

    pDict->here = PTRtoCELL cp;
    dictAlign(pDict);
    return oldCP;
}


/**************************************************************************
                        d i c t C r e a t e
** Create and initialize a dictionary with the specified number
** of cells capacity, and no hashing (hash size == 1).
**************************************************************************/
FICL_DICT  *dictCreate(unsigned nCells)
{
    return dictCreateHashed(nCells, 1);
}


FICL_DICT  *dictCreateHashed(unsigned nCells, unsigned nHash)
{
    FICL_DICT *pDict;
    size_t nAlloc;

    if (nHash == 0)
        nHash = 1;

    nAlloc = sizeof (FICL_DICT) + nCells * sizeof (CELL)
           + FICL_HASH_BYTES(nHash);

    pDict = (FICL_DICT *)ficlMalloc(nAlloc);
    assert(pDict);

    pDict->size = nCells;
    dictEmpty(pDict, nHash);
    return pDict;
}


/**************************************************************************
                        d i c t C r e a t e W o r d l i s t
** Create and initialize an anonymous wordlist
**************************************************************************/
FICL_HASH *dictCreateWordlist(FICL_DICT *dp, int nBuckets)
{
    FICL_HASH *pHash;

    if (nBuckets < 1)
        nBuckets = 1;

    dictAlign(dp);
    pHash    = (FICL_HASH *)dp->here;
    dictAllot(dp, FICL_HASH_BYTES(nBuckets));

    pHash->size = (unsigned)nBuckets;
    hashReset(pHash);
    return pHash;
}


/**************************************************************************
                        d i c t D e l e t e
** Free all memory allocated for the given dictionary
**************************************************************************/
void dictDelete(FICL_DICT *pDict)
{
    assert(pDict);
    ficlFree(pDict);
    return;
}


/**************************************************************************
                        d i c t E m p t y
** Empty the dictionary, reset its hash table, and reset its search order.
** Clears and (re-)creates the hash table with the size specified by nHash.
**************************************************************************/
void dictEmpty(FICL_DICT *pDict, unsigned nHash)
{
    FICL_HASH *pHash;

    if (nHash == 0)
        nHash = 1;

    pDict->here = pDict->dict;

    dictAlign(pDict);
    pHash = (FICL_HASH *)pDict->here;
    dictAllot(pDict, FICL_HASH_BYTES(nHash));

    pHash->size = nHash;
    hashReset(pHash);

    pDict->pForthWords = pHash;
    pDict->smudge = NULL;
    dictResetSearchOrder(pDict);
    return;
}

/**************************************************************************
                        d i c t S u m m a r y
** Print a summary of the dictionary usage to the VM's text output
**************************************************************************/
void dictSummary(FICL_VM *pVM)
{
    FICL_DICT *dp = vmGetDict(pVM);

    snprintf(pVM->scratch, sizeof(pVM->scratch),
        "Dictionary: %ld cells used of %u total",
        (long)(dp->here - dp->dict), dp->size);
    vmTextOut(pVM, pVM->scratch, true);
    return;
}

/**************************************************************************
                        d i c t H a s h S u m m a r y
** Calculate a figure of merit for the dictionary hash table based
** on the average search depth for all the words in the dictionary,
** assuming uniform distribution of target keys. The figure of merit
** is the ratio of the total search depth for all keys in the table
** versus a theoretical optimum that would be achieved if the keys
** were distributed into the table as evenly as possible.
** The figure would be worse if the hash table used an open
** addressing scheme (i.e. collisions resolved by searching the
** table for an empty slot) for a given size table.
**************************************************************************/
#if FICL_WANT_FLOAT
void dictHashSummary(FICL_VM *pVM)
{
    FICL_DICT *dp = vmGetDict(pVM);
    FICL_HASH *pFHash;
    FICL_WORD **pHash;
    unsigned nBuckets;
    FICL_WORD *pFW;
    unsigned i;
    int nMax = 0;
    int nWords = 0;
    int nFilled;
    double avg = 0.0;
    double best;
    int nAvg, nRem, nDepth;
    int nCollisions = 0;

    dictCheck(dp, pVM, 0);

    pFHash   = dp->pSearch[dp->nLists - 1];
    pHash    = pFHash->table;
    nBuckets = nFilled = pFHash->size;

    for (i = 0; i < nBuckets; i++)
    {
        int n = 0;
        pFW = pHash[i];

        while (pFW)
        {
            ++n;        /* accumulate number of keys linked in bin i */
            ++nWords;   /* accumulate total number of keys in all bins */
            pFW = pFW->link;
        }

        avg += (double)(n * (n+1)) / 2.0; /* Sum of digits: summing search depths for all keys in the bucket. Fair.  */

        if (n > 1)
            nCollisions += n-1;

        if (n > nMax)
            nMax = n;
        if (n == 0)
            --nFilled;
    }

    /* Average search depth for this hash */
    avg = avg / nWords;

    /* Calc best possible performance with this size hash */
    assert(nBuckets > 0);
    nAvg = nWords / nBuckets;
    nRem = nWords % nBuckets;
    nDepth = nBuckets * (nAvg * (nAvg+1))/2 + (nAvg+1)*nRem;
    best = (double)nDepth/nWords;

    snprintf(pVM->scratch, sizeof(pVM->scratch),
        "%d bins, %d filled, Depth: Max=%d, Avg=%2.1f, Best Possible=%2.1f, Collisions: %d",
        nBuckets, nFilled, nMax, avg, best, nCollisions);

    vmTextOut(pVM, pVM->scratch, true);

    snprintf(pVM->scratch, sizeof(pVM->scratch),
        "Dictionary: %ld cells used of %u total",
        (long)(dp->here - dp->dict), dp->size);

    vmTextOut(pVM, pVM->scratch, true);
    return;
}
#else
void dictHashSummary(FICL_VM *pVM)
{
    vmTextOut(pVM, "hashSummary requires floating point support", true);
}
#endif

/**************************************************************************
                        d i c t I n c l u d e s
** Returns true if the given pointer is within the address range of
** the dictionary.
**************************************************************************/
bool dictIncludes(FICL_DICT *pDict, const void *p)
{
    CELL *start = pDict->dict;               // decays to CELL *
    CELL *end   = pDict->dict + pDict->size; // one past last CELL

    return (p >= (void *)start) &&
           (p  < (void *)end);
}

/**************************************************************************
                        d i c t L o o k u p
** Find the FICL_WORD that matches the given name and length.
** If found, returns the word's address. Otherwise returns NULL.
** Uses the search order list to search multiple wordlists.
**************************************************************************/
FICL_WORD *dictLookup(FICL_DICT *pDict, STRINGINFO si)
{
    FICL_WORD *pFW = NULL;
    FICL_HASH *pHash;
    int i;
    UNS16 hashCode   = hashHashCode(si);

    assert(pDict);

    ficlLockDictionary(true);

    for (i = pDict->nLists - 1; (i >= 0) && (!pFW); --i)
    {
        pHash = pDict->pSearch[i];
        pFW = hashLookup(pHash, si, hashCode);
    }

    ficlLockDictionary(false);
    return pFW;
}


/**************************************************************************
                        f i c l L o o k u p L o c
** Same as dictLookup, but looks in system locals dictionary first...
** Assumes locals dictionary has only one wordlist...
**************************************************************************/
#if FICL_WANT_LOCALS
FICL_WORD *ficlLookupLoc(FICL_SYSTEM *pSys, STRINGINFO si)
{
    FICL_WORD *pFW;
    FICL_DICT *pDict = pSys->dp;
    FICL_HASH *pHash = ficlGetLoc(pSys)->pForthWords;
    int i;
    UNS16 hashCode   = hashHashCode(si);

    assert(pHash);
    assert(pDict);

    ficlLockDictionary(true);
    /*
    ** check the locals dict first...
    */
    pFW = hashLookup(pHash, si, hashCode);

    /*
    ** If no joy, (!pFW) --------------------------v
    ** iterate over the search list in the main dict
    */
    for (i = pDict->nLists - 1; (i >= 0) && (!pFW); --i)
    {
        pHash = pDict->pSearch[i];
        pFW = hashLookup(pHash, si, hashCode);
    }

    ficlLockDictionary(false);
    return pFW;
}
#endif


/**************************************************************************
                    d i c t R e s e t S e a r c h O r d e r
** Initialize the dictionary search order list to sane state
**************************************************************************/
void dictResetSearchOrder(FICL_DICT *pDict)
{
    assert(pDict);
    pDict->pCompile = pDict->pForthWords;
    pDict->nLists = 1;
    pDict->pSearch[0] = pDict->pForthWords;
    return;
}


/**************************************************************************
                        d i c t S e t F l a g s
** Changes the flags field of the most recently defined word:
** Set all bits that are ones in the set parameter, clear all bits
** that are ones in the clr parameter. Clear wins in case the same bit
** is set in both parameters.
**************************************************************************/
void dictSetFlags(FICL_DICT *pDict, UNS8 set, UNS8 clr)
{
    assert(pDict->smudge);
    pDict->smudge->flags |= set;
    pDict->smudge->flags &= ~clr;
    return;
}


/**************************************************************************
                        d i c t S e t I m m e d i a t e
** Set the most recently defined word as IMMEDIATE
**************************************************************************/
void dictSetImmediate(FICL_DICT *pDict)
{
    assert(pDict->smudge);
    pDict->smudge->flags |= FW_IMMEDIATE;
    return;
}


/**************************************************************************
                        d i c t U n s m u d g e
** Completes the definition of a word by linking it
** into the main list
**************************************************************************/
void dictUnsmudge(FICL_DICT *pDict)
{
    FICL_WORD *pFW = pDict->smudge;
    FICL_HASH *pHash = pDict->pCompile;

    assert(pHash);
    assert(pFW);
    /*
    ** :noname words never get linked into the list...
    */
    if (pFW->nName > 0)
        hashInsertWord(pHash, pFW);
    pFW->flags &= ~(FW_SMUDGE);
    return;
}


/**************************************************************************
                        d i c t W h e r e
** Returns the value of the HERE pointer -- the address
** of the next free cell in the dictionary
**************************************************************************/
CELL *dictWhere(FICL_DICT *pDict)
{
    return pDict->here;
}


/**************************************************************************
                        h a s h F o r g e t
** Unlink all words in the hash that have addresses greater than or
** equal to the address supplied. Implementation factor for FORGET
** and MARKER.
**************************************************************************/
void hashForget(FICL_HASH *pHash, const void *where)
{
    FICL_WORD *pWord;
    unsigned i;

    assert(pHash);
    assert(where);

    for (i = 0; i < pHash->size; i++)
    {
        pWord = pHash->table[i];

        while ((void *)pWord >= where)
        {
            pWord = pWord->link;
        }

        pHash->table[i] = pWord;
    }

    return;
}


/**************************************************************************
                        h a s h H a s h C o d e
**
** Generate a 16 bit hashcode from a character string
** PJW_HASH uses a rolling shift+add from PJ Weinberger of Bell Labs.
** Case fold the name before hashing it...
** N O T E : If string has zero length, returns zero.
**************************************************************************/
#if PJW_HASH
/* Based on PJ Weinberger hash algorithm
** Experiments suggest 251 buckets (last prime number before 255)
*/
UNS16 hashHashCode(STRINGINFO si)
{
    /* hashPJW */
    const UNS8 *cp;
    UNS16 code = (UNS16)si.count;
    UNS16 shift = 0;

    if (si.count == 0)
        return 0;

    /* changed to run without errors under Purify -- lch */
    for (cp = (const UNS8 *)si.cp; si.count && *cp; cp++, si.count--)
    {
        code = (UNS16)((code << 4) + hashFoldAscii(*cp));
        shift = (UNS16)(code & 0xf000);
        if (shift)
        {
            code ^= (UNS16)(shift >> 8);
            code ^= (UNS16)shift;
        }
    }

    return (UNS16)code;
}

#else
/*
** Pearson hash optimized to minimize total collisions over the 385 built-in words
** THis spreads the keys very evenly across a 256 slot table
**
** Total collisions computed across all buckets as
** Sum of max(0, (number of keys in bucket n, less 1))
** Buckets with zero or one key count as no collisions
** chain-len    #buckets    cum #
**  0           0           0
**  1           165         165
**  2           65          295
**  3           17          346
**  4           7           374
**  5           1           379
**  6           1           385
*/
static const UNS8 PearsonTable[256] = {
    164, 88,  168, 186, 228, 39, 157, 35, 47,  116, 1,   105, 156, 82,  49,  18,
    14,  141, 94,  138, 245, 4,  254, 48, 240, 63,  51,  144, 33,  106, 53,  184,
    195, 99,  179, 71,  248, 244,125, 40, 43,  220, 84,  128, 223, 147, 46,  226,
    183, 38,  250, 124, 118, 149,172, 214,32,  235, 45,  170, 142, 199, 231, 185,
    253, 146, 227, 192, 76,  135,249, 200,143, 151, 178, 61,  174, 90,  86,  237,
    112, 57,  103, 50,  140, 59, 176, 117,95,  11,  175, 119, 23,  52,  55,  153,
    229, 5,   110, 89,  218, 137,12,  7,  104, 54,  133, 21,  19,  155, 28,  211,
    123, 34,  93,  2,   166, 230,108, 241,209, 29,  187, 246, 78,  225, 251, 152,
    255, 163, 216, 252, 114, 162,102, 70, 134, 100, 130, 221, 154, 8,   160, 44,
    121, 212, 109, 31,  182, 83, 169, 15, 30,  107, 79,  68,  150, 239, 91,  73,
    66,  190, 92,  177, 188, 215,111, 74, 224, 198, 98,  77,  236, 213, 161, 25,
    219, 139, 101, 17,  56,  202,42,  115,167, 238, 87,  80,  85,  27,  208, 0,
    58,  171, 181, 129, 9,   64, 20,  37,  41, 234, 113, 62,  67,  191, 165, 69,
    132, 60,  242, 205, 22,  207,247, 222, 36, 217, 194, 233, 127, 196, 173, 189,
    97,  180, 136, 10,  204, 158,65,  193, 131,72,  203, 201, 96,  232, 81,  6,
    3,   122, 126, 16,  210, 24, 243, 159, 148,75,  206, 120, 26,  13,  145, 197,
};

UNS16 hashHashCode(STRINGINFO si)
{
    FICL_UNS len = si.count;
    const UNS8 *cp = (const UNS8 *)si.cp;

    if (len == 0)
        return 0;

    UNS8 h = PearsonTable[hashFoldAscii(*cp++)];
    while (--len > 0)
    {
        h = PearsonTable[h ^ hashFoldAscii(*cp++)];
    }

    return h;
}
#endif


/**************************************************************************
                        h a s h I n s e r t W o r d
** Put a word into the hash table using the word's hashcode as
** an index (modulo the table size).
**************************************************************************/
void hashInsertWord(FICL_HASH *pHash, FICL_WORD *pFW)
{
    FICL_WORD **pList;
    unsigned size;

    assert(pHash);
    assert(pFW);

    size = pHash->size;
    if (FICL_UNLIKELY(size == 0u))
        return;

    if (FICL_UNLIKELY((size & (size - 1u)) != 0u))
    {
        pList = pHash->table + (pFW->hash % size);
    }
    else
    {
        pList = pHash->table + (pFW->hash & (size - 1u));
    }

    pFW->link = *pList;
    *pList = pFW;
    return;
}


/**************************************************************************
                        h a s h L o o k u p
** Find a name in the hash table given the hashcode and text of the name.
** Returns the address of the corresponding FICL_WORD if found,
** otherwise NULL.
** Note: outer loop on link field supports inheritance in wordlists.
** It's not part of ANS Forth - ficl only. hashReset creates wordlists
** with NULL link fields.
**************************************************************************/
FICL_WORD *hashLookup(FICL_HASH *pHash, STRINGINFO si, UNS16 hashCode)
{
    FICL_UNS nCmp = si.count;
    FICL_WORD *pFW;
    UNS16 hashIdx;

    if (nCmp > nFICLNAME)
        nCmp = nFICLNAME;

    for (; pHash != NULL; pHash = pHash->link)
    {
        unsigned size = pHash->size;
        if (FICL_UNLIKELY(size == 0u))
            continue;

        if (FICL_UNLIKELY((size & (size - 1u)) != 0u))
            hashIdx = (UNS16)(hashCode % size);
        else
            hashIdx = (UNS16)(hashCode & (size - 1u));

        for (pFW = pHash->table[hashIdx]; pFW; pFW = pFW->link)
        {
            if ((pFW->nName == si.count)
                && hashNameMatch(si.cp, pFW->name, nCmp))
                return pFW;
#if FICL_ROBUST
            assert(pFW != pFW->link);
#endif
        }
    }

    return NULL;
}


/**************************************************************************
                    d i c t C o m p i l e L i t
** Emit a literal push instruction into a colon definition.
** Uses a 1-cell FICL_OP_LIT if value fits in the signed immediate field;
** falls back to a 2-cell FICL_OP_WIDLIT + data cell otherwise.
**************************************************************************/
void dictCompileLit(FICL_DICT *dp, FICL_INT value)
{
    FICL_INT check = (FICL_INT)((FICL_UNS)value << 8) >> 8;
    if (check == value)
        dictAppendCell(dp, (CELL){.u = BC_MAKE(FICL_OP_LIT, value)});
    else
    {
        dictAppendCell(dp, (CELL){.u = BC_MAKE(FICL_OP_WIDLIT, 0)});
        dictAppendCell(dp, LVALUEtoCELL(value));
    }
}


/**************************************************************************
                d i c t C o m p i l e W o r d R e f
** Emit the bytecode representation of pFW into a colon definition.
** Near primitives become a 1-cell opcode. Colon definitions, constants,
** variables, and user variables are inlined using the immediate field.
** DOES>-defined words and far primitives use the 2-cell CALL form.
**************************************************************************/
void dictCompileWordRef(FICL_DICT *dp, FICL_SYSTEM *pSys, FICL_WORD *pFW)
{
    FICL_INT dictOffset;

    switch (pFW->opcode)
    {
    case FICL_OP_COLON:
        /* dict-relative offset (in CELLs) to the PFA bytecode stream */
        dictOffset = pFW->param - pSys->dp->dict;
        dictAppendCell(dp, (CELL){.u = BC_MAKE(FICL_OP_COLON, dictOffset)});
        break;

    case FICL_OP_CONSTANT:
        dictCompileLit(dp, pFW->param[0].i);
        break;

    case FICL_OP_VALUE:
        /* dict-relative offset to the VALUE's live storage cell */
        dictOffset = pFW->param - pSys->dp->dict;
        dictAppendCell(dp, (CELL){.u = BC_MAKE(FICL_OP_VALUE, dictOffset)});
        break;

    case FICL_OP_2CONSTANT:
        /* push lo then hi */
        dictCompileLit(dp, pFW->param[0].i);
        dictCompileLit(dp, pFW->param[1].i);
        break;

    case FICL_OP_VARIABLE:
        /* push address of param[0] */
        dictOffset = pFW->param - pSys->dp->dict;
        dictAppendCell(dp, (CELL){.u = BC_MAKE(FICL_OP_ADDRLIT, dictOffset)});
        break;

    case FICL_OP_CREATE:
        /* push address of param[1] (per-instance data starts after DOES> ptr) */
        dictOffset = (pFW->param + 1) - pSys->dp->dict;
        dictAppendCell(dp, (CELL){.u = BC_MAKE(FICL_OP_ADDRLIT, dictOffset)});
        break;

#if FICL_WANT_USER
    case FICL_OP_USER:
        /* imm = user-area index stored in param[0] */
        dictAppendCell(dp, (CELL){.u = BC_MAKE(FICL_OP_USER, pFW->param[0].i)});
        break;
#endif

#if FICL_WANT_FLOAT
    case FICL_OP_FCONSTANT:
        /* float value doesn't fit in the 56-bit immediate field: use 2-cell FLIT */
        dictAppendCell(dp, (CELL){.u = BC_MAKE(FICL_OP_FLIT, 0)});
        /* *(FICL_FLOAT *)pFW->param violates strict-aliasing; memcpy is the portable idiom */
        FICL_FLOAT fval;
        memcpy(&fval, pFW->param, sizeof(FICL_FLOAT));
        dictAppendFloat(dp, fval);
        break;
#endif

    case FICL_OP_DOES:
        /* DOES>-defined words need pWord at runtime: 2-cell DOES_CALL */
        dictAppendCell(dp, (CELL){.u = BC_MAKE(FICL_OP_DOES_CALL, 0)});
        dictAppendCell(dp, (CELL){.p = pFW});
        break;

    case FICL_OP_CALL:
        /* far primitive: 2-cell form - opcode cell + word ptr */
        dictAppendCell(dp, (CELL){.u = BC_MAKE(FICL_OP_CALL, 0)});
        dictAppendCell(dp, (CELL){.p = pFW});
        break;

    default:
        /* near primitive with no immediate: 1-cell opcode */
        dictAppendCell(dp, (CELL){.u = (FICL_UNS)(pFW->opcode)});
        break;
    }
}


/**************************************************************************
                             h a s h R e s e t
** Initialize a FICL_HASH to empty state.
**************************************************************************/
void hashReset(FICL_HASH *pHash)
{
    unsigned i;

    assert(pHash);

    for (i = 0; i < pHash->size; i++)
    {
        pHash->table[i] = NULL;
    }

    pHash->link = NULL;
    pHash->name = NULL;
    return;
}
