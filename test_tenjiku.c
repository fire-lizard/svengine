/* Self-checks for two Tenjiku move-generation rules.
 *
 * LION HAWK. Wikipedia (Tenjiku shogi, "lion hawk"): "Range: The lion hawk can move any
 * number of free squares in the four diagonal directions. Lion move: It can move as a
 * lion, with the jump, igui, and multiple-capture abilities." So it must be able to
 * capture on the first step and CONTINUE (an area mover "must stop when it captures").
 *
 * FIRE DEMON. Landing beside an enemy BURNS it; the demon does not move onto the burnt
 * square. So a piece the demon can only burn must never appear as a destination.
 *
 * Build:  cl /nologo /O2 /W2 /I. /Fe:test_tenjiku.exe test_tenjiku.c backend.c nullfront.c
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

static void teleport(int ff, int fr, int tf, int tr)
{
    assert(Squares[ff][fr] != 0 && Squares[tf][tr] == 0);
    Squares[tf][tr] = Squares[ff][fr];  Squares[ff][fr] = 0;
    Grafix[tf][tr]  = Grafix[ff][fr];   Grafix[ff][fr]  = -1;
}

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

/* Black Lion Hawk on (8,8) in the empty middle of Tenjiku's 16x16 board, one White
 * victim beside it on (7,9) and one two squares off on (8,10). Ranks 6..11 are empty
 * at game start, so nothing else is in the way. */
static int stage(void)
{
    int f, r, p;
    startGame(findVariant("Tenjiku"));
    p = findPiece(+1, "Lion Hawk", &f, &r);
    assert(p != 0);
    teleport(f, r, 8, 8);
    p = findPiece(-1, NULL, &f, &r); assert(p != 0); teleport(f, r, 7, 9);
    p = findPiece(-1, NULL, &f, &r); assert(p != 0); teleport(f, r, 8, 10);
    buildCache();
    return Squares[8][8];
}

static void sq(int file, int rank, char *out) { out[fmtSquare(file, rank, out)] = '\0'; }

static void legs(int af, int ar, int bf, int br, int df, int dr, char *out)
{
    char a[4], b[4], d[4];
    sq(af, ar, a); sq(bf, br, b); sq(df, dr, d);
    sprintf(out, "%s%s,%s%s", a, b, b, d);
}

int main(void)
{
    int mover, k;
    char mv[32];

    /* 0: a Fire Demon must not offer a square it can only BURN. Demon on (8,10); its
     * victim on (4,8) is unreachable -- four files and two ranks off, so no diagonal, no
     * sideways slide, and outside the 3-square area move -- but it sits next to (5,7)
     * and (5,9), both of which the demon can end its move on and burn from.
     * Runs first: it needs a pristine board, and stage() below rearranges one. */
    {
        int f, r;
        char a[4], b[4];
        startGame(findVariant("Tenjiku"));
        k = findPiece(+1, "Fire Demon", &f, &r); assert(k != 0);
        teleport(f, r, 8, 10);
        k = findPiece(-1, "Pawn", &f, &r); assert(k != 0);
        teleport(f, r, 4, 8);
        buildCache();
        sq(8, 10, a); sq(4, 8, b); sprintf(mv, "%s%s", a, b);
        CHECK(matchMove(mv) == 0, "Fire Demon does not offer a burn-only square");
        sq(5, 7, b); sprintf(mv, "%s%s", a, b);
        CHECK(matchMove(mv) != 0, "Fire Demon can still reach the square it burns from");
    }

    /* 1: capture on the first step, then carry on to an empty square -- the reported
     * "h3g4,g4g5". An area mover cannot do this; a lion can. */
    mover = stage();
    legs(8, 8, 7, 9, 7, 10, mv);
    k = matchMove(mv);
    CHECK(k != 0, "capture-then-continue two-leg matches");
    CHECK(k != 0 && applyIndex(k), "capture-then-continue applies (turn flips)");
    CHECK(Squares[7][10] == mover && Squares[7][9] == 0 && Squares[8][8] == 0,
          "victim dead, Lion Hawk on the far square");

    /* 2: igui -- take the neighbour and stay home */
    mover = stage();
    legs(8, 8, 7, 9, 8, 8, mv);
    k = matchMove(mv);
    CHECK(k != 0, "igui (capture in place) matches");
    CHECK(k != 0 && applyIndex(k), "igui applies");
    CHECK(Squares[8][8] == mover && Squares[7][9] == 0, "igui: victim dead, mover home");

    /* 3: the two-square jump, over the friendly-free gap onto a distance-2 enemy */
    mover = stage();
    { char a[4], b[4]; sq(8, 8, a); sq(8, 10, b); sprintf(mv, "%s%s", a, b); }
    k = matchMove(mv);
    CHECK(k != 0, "distance-2 jump capture matches");

    /* 4: double capture -- neighbour, then the piece two squares out */
    mover = stage();
    { int f, r, p = findPiece(-1, NULL, &f, &r); assert(p != 0); teleport(f, r, 6, 10); }
    buildCache();
    legs(8, 8, 7, 9, 6, 10, mv);
    k = matchMove(mv);
    CHECK(k != 0, "double capture matches");
    CHECK(k != 0 && applyIndex(k), "double capture applies");
    CHECK(Squares[6][10] == mover && Squares[7][9] == 0, "both victims dead");

    /* 5: the bishop ranging is still there (and still blocked by the neighbour) */
    mover = stage();
    { char a[4], b[4]; sq(8, 8, a); sq(11, 5, b); sprintf(mv, "%s%s", a, b); }
    CHECK(matchMove(mv) != 0, "free diagonal slide still offered");
    /* (6,10) is only two squares out, so the lion JUMP reaches it -- take the ray one
     * square further, past the lion's own reach, to test the slide's blocking. */
    { char a[4], b[4]; sq(8, 8, a); sq(5, 11, b); sprintf(mv, "%s%s", a, b); }
    CHECK(matchMove(mv) == 0, "diagonal slide past the victim on (7,9) still blocked");

    /* 6: passing needs a lion-powered piece. Strip the other three Tenjiku pieces
     * passPiece() accepts, so only the Hawk can be answering. */
    {
        int f, r;
        startGame(findVariant("Tenjiku"));
        while (findPiece(+1, "Lion", &f, &r)) Squares[f][r] = 0;
        while (findPiece(+1, "Horned Falcon", &f, &r)) Squares[f][r] = 0;
        while (findPiece(+1, "Soaring Eagle", &f, &r)) Squares[f][r] = 0;
        CHECK(findPiece(+1, "Lion Hawk", &f, &r) != 0, "Lion Hawk still on the board");
        CHECK(passPiece() >= 0, "Lion Hawk alone lets its side pass");
    }

    printf(failures ? "\n%d FAILURE(S)\n" : "\nall checks passed\n", failures);
    return failures ? 1 : 0;
}
