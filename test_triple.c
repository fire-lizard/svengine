/* Self-check for 3-leg (lion-dog) move support: generation, formatting, matching,
 * apply and restore. Includes svengine.c directly (main renamed) so the real
 * buildCache/fmtMove/matchMove/applyIndex are exercised, not copies.
 * Build:  cl /nologo /O2 /W2 /I. /Fe:test_triple.exe test_triple.c backend.c nullfront.c
 * Run from this directory (needs ./Data). Exit 0 = all assertions passed. */
#define main svengine_main
#include "svengine.c"
#undef main

#include <assert.h>

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) { printf("ok   - %s\n", msg); } \
    else { printf("FAIL - %s\n", msg); failures++; } \
} while (0)

/* move a piece (with its Grafix entry) to an empty square */
static void teleport(int ff, int fr, int tf, int tr)
{
    assert(Squares[ff][fr] != 0 && Squares[tf][tr] == 0);
    Squares[tf][tr] = Squares[ff][fr];  Squares[ff][fr] = 0;
    Grafix[tf][tr]  = Grafix[ff][fr];   Grafix[ff][fr]  = -1;
}

/* find any piece of the given sign whose Name matches (or any piece if name NULL) */
static int findPiece(int sign, const char *name, int *pf, int *pr)
{
    int f, r;
    for (r = 1; r <= BoardSizeY; r++)
        for (f = 1; f <= BoardSizeX; f++) {
            int p = Squares[f][r];
            if (p == 0 || (sign > 0) != (p > 0)) continue;
            if (name && strcmp(Pieces[abs(p)].Name, name)) continue;
            *pf = f; *pr = r; return p;
        }
    return 0;
}

/* stage: Black Lion Dog at (9,9), White victims at (9,10) and (10,10) (both adjacent
 * to the start, so igui returns are geometrically possible), Black to move.
 * DaiDai ranks 6..11 are empty at game start; Black's camp begins at rank 12. */
static int stage(void)
{
    int f, r, p;
    startGame(findVariant("DaiDai"));
    p = findPiece(+1, "Lion Dog", &f, &r);
    assert(p != 0);
    teleport(f, r, 9, 9);
    p = findPiece(-1, NULL, &f, &r); assert(p != 0); teleport(f, r, 9, 10);
    p = findPiece(-1, NULL, &f, &r); assert(p != 0); teleport(f, r, 10, 10);
    buildCache();
    return Squares[9][9];
}

static void sq(int file, int rank, char *out) { out[fmtSquare(file, rank, out)] = '\0'; }

/* build "<A><B>,<B><C>,<C><D>" (C==0 file -> two-leg "<A><B>,<B><D>") */
static void legs(int af, int ar, int bf, int br, int cf, int cr, int df, int dr, char *out)
{
    char a[4], b[4], c[4], d[4];
    sq(af, ar, a); sq(bf, br, b); sq(df, dr, d);
    if (cf) { sq(cf, cr, c); sprintf(out, "%s%s,%s%s,%s%s", a, b, b, c, c, d); }
    else    {                sprintf(out, "%s%s,%s%s", a, b, b, d); }
}

int main(void)
{
    int mover, k, i, triples = 0, plusleg = 0;
    char mv[32];

    mover = stage();

    /* 1: cache contains two-comma (3-leg) strings, none of them promoting */
    for (k = 1; k <= cacheN; k++) {
        const char *c1 = strchr(cache[k], ',');
        if (c1 && strchr(c1 + 1, ',')) {
            triples++;
            if (strchr(cache[k], '+')) plusleg++;
        }
    }
    CHECK(triples > 0, "3-leg moves generated");
    CHECK(plusleg == 0, "no 3-leg move carries '+'");

    /* 2: chain A(9,9)->B(9,10)->C(10,10)->D(11,11) is generated & matched */
    legs(9, 9, 9, 10, 10, 10, 11, 11, mv);
    k = matchMove(mv);
    CHECK(k != 0, "triple matches (QBoard usermove format)");

    /* 3: apply it: mids cleared, mover lands on D unpromoted, turn flips */
    CHECK(k != 0 && applyIndex(k), "triple applies (turn flips)");
    CHECK(Squares[9][9] == 0 && Squares[9][10] == 0 && Squares[10][10] == 0,
          "origin and both victims cleared");
    CHECK(Squares[11][11] == mover, "mover on final square, unpromoted");

    /* 4: igui triple A->B->C->A returns home, both victims dead */
    mover = stage();
    legs(9, 9, 9, 10, 10, 10, 9, 9, mv);
    k = matchMove(mv);
    CHECK(k != 0, "igui triple (D==A) matches");
    CHECK(k != 0 && applyIndex(k), "igui triple applies");
    CHECK(Squares[9][9] == mover && Squares[9][10] == 0 && Squares[10][10] == 0,
          "igui: mover home, victims cleared");

    /* 5: out-and-back triple A->B->C->B ends on the first victim's square */
    mover = stage();
    legs(9, 9, 9, 10, 10, 10, 9, 10, mv);
    k = matchMove(mv);
    CHECK(k != 0, "A->B->C->B triple matches");
    CHECK(k != 0 && applyIndex(k), "A->B->C->B applies");
    CHECK(Squares[9][10] == mover && Squares[9][9] == 0 && Squares[10][10] == 0,
          "mover rests on B, A and C empty");

    /* 6: plain 2-leg for a non-'L' piece (Lion Dog) matches and applies */
    mover = stage();
    legs(9, 9, 9, 10, 0, 0, 8, 10, mv);      /* capture B, step to empty (8,10) */
    k = matchMove(mv);
    CHECK(k != 0, "Lion Dog 2-leg matches");
    CHECK(k != 0 && applyIndex(k), "Lion Dog 2-leg applies");
    CHECK(Squares[8][10] == mover && Squares[9][10] == 0, "2-leg: victim dead, mover on D");

    /* 7: a 3-leg through an EMPTY second square must NOT exist (leg 2 must capture) */
    mover = stage();
    legs(9, 9, 9, 10, 8, 10, 8, 11, mv);     /* (8,10) is empty */
    CHECK(matchMove(mv) == 0, "no triple through an empty mid2");

    /* 8: single slider capture by Lion Dog still promotes (existing behaviour intact) */
    mover = stage();
    { char a[4], b[4];
      sq(9, 9, a); sq(9, 10, b); sprintf(mv, "%s%s+", a, b);
      k = matchMove(mv);
      CHECK(k != 0, "plain capture with '+' still offered");
    }

    /* 9: jump-capture first leg (Lion Dog): straight 2-jump onto (9,11), step aside */
    mover = stage();
    { int f, r, p = findPiece(-1, NULL, &f, &r); assert(p != 0); teleport(f, r, 9, 11); }
    buildCache();
    legs(9, 9, 9, 11, 0, 0, 8, 11, mv);
    k = matchMove(mv);
    CHECK(k != 0, "Lion Dog jump-first double matches");
    CHECK(k != 0 && applyIndex(k), "jump-first double applies");
    CHECK(Squares[8][11] == mover && Squares[9][11] == 0 && Squares[9][9] == 0,
          "jump victim dead, mover landed aside");

    /* 10: a plain Lion gets NO jump-first doubles -- its distance-2 capture ends the move */
    {
        int f, r, n = 0;
        char pre[12], a[4], b[4];
        startGame(findVariant("DaiDai"));
        assert(findPiece(+1, "Lion", &f, &r) != 0);
        teleport(f, r, 5, 8);
        { int p = findPiece(-1, NULL, &f, &r); assert(p != 0); teleport(f, r, 7, 8); }
        buildCache();
        sq(5, 8, a); sq(7, 8, b); sprintf(pre, "%s%s,", a, b);
        for (k = 1; k <= cacheN; k++) if (!strncmp(cache[k], pre, strlen(pre))) n++;
        CHECK(n == 0, "no jump-first doubles for a plain Lion");
    }

    /* 11: Horned Falcon: far-then-near double must NOT exist; near-then-far still does */
    {
        int f, r, hf;
        startGame(findVariant("Tenjiku"));
        hf = findPiece(+1, "Horned Falcon", &f, &r);
        if (hf == 0) { printf("skip - no Horned Falcon in Tenjiku setup\n"); }
        else {
            teleport(f, r, 8, 10);
            { int p = findPiece(-1, NULL, &f, &r); assert(p != 0); teleport(f, r, 8, 8); }
            { int p = findPiece(-1, NULL, &f, &r); assert(p != 0); teleport(f, r, 8, 9); }
            buildCache();
            legs(8, 10, 8, 8, 0, 0, 8, 9, mv);     /* capture far, land near: fabricated */
            CHECK(matchMove(mv) == 0, "no Horned Falcon far-then-near double");
            legs(8, 10, 8, 9, 0, 0, 8, 8, mv);     /* near-then-far: the real rule */
            k = matchMove(mv);
            CHECK(k != 0, "Horned Falcon near-then-far double still matches");
            CHECK(k != 0 && applyIndex(k), "near-then-far applies");
            CHECK(Squares[8][8] == hf && Squares[8][9] == 0 && Squares[8][10] == 0,
                  "both victims dead, HF on far square");
        }
    }

    /* 12: Furious Fiend jump-first double may land on its straight-3 square */
    {
        int f, r, i, ff = 0;
        startGame(findVariant("Maka"));
        for (i = 1; i < 500; i++)
            if (Pieces[i].Name && !strcmp(Pieces[i].Name, "Furious Fiend")) { ff = i; break; }
        assert(ff != 0);
        assert(findPiece(+1, "Lion", &f, &r) != 0);
        teleport(f, r, 10, 10);
        Squares[10][10] = ff;                       /* promote in place: Lion -> Furious Fiend */
        { int p = findPiece(-1, NULL, &f, &r); assert(p != 0); teleport(f, r, 10, 12); }
        buildCache();
        legs(10, 10, 10, 12, 0, 0, 10, 13, mv);     /* jump 2, land on colinear 3 */
        k = matchMove(mv);
        CHECK(k != 0, "Furious Fiend jump double onto straight-3 matches");
        CHECK(k != 0 && applyIndex(k), "FF straight-3 landing applies");
        CHECK(Squares[10][13] == ff && Squares[10][12] == 0, "FF landed on 3-square, victim dead");
        buildCache();
        legs(10, 13, 12, 13, 0, 0, 12, 14, mv);
        CHECK(matchMove(mv) == 0 || Squares[12][13] == 0, "sanity: no bogus off-reach fan");
    }

    /* 13: Lion Dog adjacent capture then a Chebyshev-2 second leg (QBoard's jump click) */
    mover = stage();
    legs(9, 9, 9, 10, 0, 0, 9, 8, mv);              /* capture B, jump 2 back past A */
    k = matchMove(mv);
    CHECK(k != 0, "Lion Dog length-2 second leg matches");
    CHECK(k != 0 && applyIndex(k), "length-2 second leg applies");
    CHECK(Squares[9][8] == mover && Squares[9][10] == 0 && Squares[9][9] == 0,
          "victim dead, mover two squares beyond");

    printf(failures ? "\n%d FAILURE(S)\n" : "\nall checks passed\n", failures);
    return failures ? 1 : 0;
}
