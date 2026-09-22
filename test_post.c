/* Self-check for the CECP thinking line (post / materialCp / thinkScore).
 *
 * The thinking line is where a GUI's analysis window reads the engine's opinion: without one
 * it gets a move and no evaluation. The number has to mean something, and mean it the same way
 * round as the protocol does -- a score with the sign inverted marks every good move as a
 * blunder, and one on a scale of its own makes "mistake" and "blunder" arbitrary. These pin:
 * the score is from the side to move's point of view, a Pawn is worth 100, pieces in hand
 * count, kings do not (a thousand-Pawn king would put an ordinary position inside CECP's mate
 * range), and a game that ends is reported as a mate score.
 *
 * Includes svengine.c directly (main renamed) so the real code runs.
 * Build:  cl /nologo /O2 /W2 /I. /Fe:test_post.exe test_post.c backend.c nullfront.c
 * Run from this directory (needs ./Data). Exit 0 = all assertions passed. */
#define main svengine_main
#include "svengine.c"
#undef main

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) { printf("ok   - %s\n", msg); } \
    else { printf("FAIL - %s\n", msg); failures++; } \
} while (0)

static void startShogi(void)
{
    const VariantInfo *v = findVariant("shogi");
    startGame(v);
}

static long valueOf(const char *name)
{
    int p;
    for (p = 1; p < NPIECES; p++)
        if (Pieces[p].Name && !strcmp(Pieces[p].Name, name)) return Pieces[p].Value;
    return 0;
}

int main(void)
{
    char err[192];
    long rook;

    startShogi();
    rook = valueOf("Rook") * 100;          /* in centipawns, as the thinking line reports */

    CHECK(materialCp(1) == 0 && materialCp(0) == 0, "the opening position is level for both sides");

    /* the near side (upper case in the GUI's FEN, the backend's Black) a Rook up */
    CHECK(setPosition("4k4/9/9/9/9/9/9/4R4/4K4[] w", err, sizeof err), "a position with one extra Rook");
    CHECK(materialCp(1) == rook, "a Rook up is worth a Rook, from that side");
    CHECK(materialCp(0) == -rook, "and the same the other way round");

    /* kings are not material: a bare-king position is level, not a mate score */
    CHECK(setPosition("4k4/9/9/9/9/9/9/9/4K4[] w", err, sizeof err), "a position of two bare kings");
    CHECK(materialCp(1) == 0, "two bare kings are level");
    CHECK(thinkScore("Black") < 100000 && thinkScore("Black") > -100000,
          "which stays out of the range that means mate");

    /* pieces in hand are material too */
    CHECK(setPosition("4k4/9/9/9/9/9/9/9/4K4[R] w", err, sizeof err), "a position with a Rook in hand");
    CHECK(materialCp(1) == rook, "a Rook in hand is worth a Rook");
    CHECK(setPosition("4k4/9/9/9/9/9/9/9/4K4[r] w", err, sizeof err), "the same Rook in the other hand");
    CHECK(materialCp(1) == -rook, "and counts against the side that does not hold it");

    /* a Pawn is the unit: 100 */
    CHECK(setPosition("4k4/9/9/9/9/9/9/4P4/4K4[] w", err, sizeof err), "a position with one extra Pawn");
    CHECK(materialCp(1) == 100, "a Pawn is worth 100");

    /* a game that has ended is a mate score for the side that just moved */
    {
        int was = GameOver;
        GameOver = 1;
        CHECK(thinkScore("Black") >= 100000, "a move that ends the game scores as mate");
        GameOver = was;
    }

    /* the line itself only appears when the GUI has asked for it */
    CHECK(postOn == 0, "thinking lines are off until the GUI sends post");

    printf(failures ? "\n%d FAILURE(S)\n" : "\nall checks passed\n", failures);
    return failures ? 1 : 0;
}
