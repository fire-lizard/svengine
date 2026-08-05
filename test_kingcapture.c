/* Repro for QBoard.log: "Illegal move (it would leave your King in check): m16a4".
 * In Tenjiku/Maka/Tai the King may be captured outright - that IS the win condition.
 * CheckMate() sets Mate=1 on the capture and MakeBestMove() then skips NextTurn2(), so Turn
 * never flips - and applyIndex()'s "did Turn flip?" verdict reads the winning move as refused.
 *
 * Build:  cl /nologo /O2 /W2 /I. /Fe:test_kingcapture.exe test_kingcapture.c backend.c nullfront.c
 * Run from this directory (needs ./Data). Exit 0 = all assertions passed. */
#define main svengine_main
#include "svengine.c"
#undef main

#include <assert.h>

extern INT Mate;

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

/* Piece index 1 is the royal CheckMate() watches for; Tai calls its own something else. */
static int findRoyal(int sign, int *pf, int *pr)
{
    int f, r;
    for (r = 1; r <= BoardSizeY; r++)
        for (f = 1; f <= BoardSizeX; f++) {
            int p = Squares[f][r];
            if (p != 0 && (sign > 0) == (p > 0) && abs(p) == 1) { *pf = f; *pr = r; return p; }
        }
    return 0;
}

/* Stand a Black lion-powered piece and the White King diagonally adjacent on empty middle
 * squares, so the capture is unmistakably in the move list and nothing else interferes. */
static void tryVariant(const char *name, const char *attacker)
{
    const VariantInfo *v = findVariant(name);
    int f, r, k, capture = 0, af = 0, ar = 0, kf = 0, kr = 0;
    char msg[160];

    assert(v != 0);
    startGame(v);
    for (r = 2; r < BoardSizeY && !af; r++)
        for (f = 2; f < BoardSizeX; f++)
            if (Squares[f][r] == 0 && Squares[f - 1][r + 1] == 0) { af = f; ar = r; break; }
    assert(af != 0);
    kf = af - 1; kr = ar + 1;

    assert(findPiece(+1, attacker, &f, &r) != 0);
    teleport(f, r, af, ar);
    assert(findRoyal(-1, &f, &r) != 0);
    teleport(f, r, kf, kr);
    printf("# %-8s black %s (%d,%d) vs white King (%d,%d)\n", name, attacker, af, ar, kf, kr);

    buildCache();
    for (k = 1; k <= cacheN; k++)
        if (CompLegal[k].EndFile == kf && CompLegal[k].EndRank == kr) { capture = k; break; }
    sprintf(msg, "%-8s the king capture is generated", name);
    CHECK(capture != 0, msg);
    if (!capture) return;
    printf("#   %s plays %s\n", attacker, cache[capture]);

    sprintf(msg, "%-8s applyIndex accepts it (it is the winning move, not an illegal one)", name);
    CHECK(applyIndex(capture) != 0, msg);
    printf("#   Turn=%s GameOver=%d Mate=%d whiteKingLeft=%s\n",
           Turn, (int)GameOver, (int)Mate, findRoyal(-1, &f, &r) ? "yes" : "no");
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    tryVariant("Tenjiku", "Lion Hawk");
    tryVariant("Maka", "Lion");
    tryVariant("Tai", "Lion");
    printf(failures ? "\n%d failure(s)\n" : "\nall passed\n", failures);
    return failures != 0;
}
