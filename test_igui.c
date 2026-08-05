/* An igui (capture in place) must go on the wire in the two-leg form, or the GUI walks the piece
 * onto the victim's square while the engine leaves it at home - a silent, permanent board split.
 *
 * ShogiVar files an igui as an ordinary from-to whose End is the VICTIM's square with no
 * intermediate, so fmtMove writes it as a plain move (it keys the two-leg form on
 * ExtraCapture[k].File). rewriteIgui() catches those from the board the move produced.
 *
 * This plays varied Tenjiku lines, finds the real igui moves, and checks that what the engine
 * would SEND, applied the way the GUI applies it, reproduces the engine's own board.
 *
 * Build:  cl /nologo /O2 /W2 /I. /Fe:test_igui.exe test_igui.c backend.c nullfront.c
 * Run from this directory (needs ./Data). Exit 0 = all assertions passed. */
#define main svengine_main
#include "svengine.c"
#undef main

static int failures = 0, iguiSeen = 0, roundTripped = 0;
#define CHECK(cond, msg) do { \
    if (cond) { printf("ok   - %s\n", msg); } \
    else { printf("FAIL - %s\n", msg); failures++; } \
} while (0)

static unsigned long rng;
static int nextRand(int n) { rng = rng * 1103515245UL + 12345UL; return (int)((rng >> 16) % (unsigned)n) + 1; }

/* How QBoard applies an engine move (EngineOutputHandler.cpp:633-686): a single leg moves the
 * piece and takes whatever stands on the destination; a two-leg "A B,B C" clears B and then moves
 * A to C, which for C == A leaves the piece at home. Burns are the board's own Move override and
 * are not modelled here, so callers only compare plies where nothing burned. */
static void guiApply(INT board[SZX][SZY], const char *wire)
{
    char s[28]; int i = 0, f1, r1, f2, r2, f3, r3, f4, r4, legs = 1;
    const char *c;
    for (c = wire; *c; c++) if (*c == ',') legs++;
    normalize(wire, s);
    parseSquare(s, &i, &f1, &r1); parseSquare(s, &i, &f2, &r2);
    if (legs == 1) {
        board[f2][r2] = board[f1][r1];
        board[f1][r1] = 0;
        return;
    }
    parseSquare(s, &i, &f3, &r3); parseSquare(s, &i, &f4, &r4);
    board[f2][r2] = 0;                       /* the mid square is cleared */
    if (f1 != f4 || r1 != r4) { board[f4][r4] = board[f1][r1]; board[f1][r1] = 0; }
}

int main(void)
{
    const VariantInfo *v = findVariant("Tenjiku");
    int seed, ply, mismatched = 0, plainForm = 0;
    static INT snap[SZX][SZY], sim[SZX][SZY];

    setvbuf(stdout, NULL, _IONBF, 0);
    for (seed = 1; seed <= 8; seed++) {
        rng = (unsigned long)seed * 7919UL + 17;
        startGame(v);
        for (ply = 1; ply <= 250 && !GameOver; ply++) {
            char mv[28], mover[8];
            int f, r, changed = 0, ef, er, lf, lr, i = 0, j, got = 0;
            char s[28];

            buildCache();
            if (cacheN == 0) break;
            if (ply % 3 == 0) { if (!applyIndex(nextRand(cacheN))) break; continue; }

            memcpy(snap, Squares, sizeof snap);
            strcpy(mover, Turn);
            CompMain();
            if (BestMove < 1) break;
            if (BestMove <= cacheN) strcpy(mv, cache[BestMove]); else fmtMove(BestMove, mv);

            /* is this an igui? the announced from-square still holds the mover */
            normalize(mv, s); i = 0;
            if (!parseSquare(s, &i, &ef, &er)) continue;
            for (j = i; s[j]; ) {
                int jj = j, tf, tr;
                if (s[j] >= 'a' && s[j] <= 'z' && parseSquare(s, &jj, &tf, &tr)) { lf = tf; lr = tr; j = jj; got = 1; }
                else j++;
            }
            if (!got || (ef == lf && er == lr)) continue;
            if (strchr(mv, ',') || Squares[ef][er] == 0) continue;
            if (snap[lf][lr] == 0 || Squares[lf][lr] != 0) continue;

            iguiSeen++;
            if (!strchr(mv, ',')) plainForm++;          /* before the rewrite it is a plain move */
            rewriteIgui(mv, snap);
            if (!strchr(mv, ',')) { printf("FAIL - igui still sent as a plain move: %s\n", mv); failures++; continue; }

            /* the receive direction: a GUI echoing that two-leg form back must be recognised.
             * matchMove runs against the CURRENT cache, so rebuild it on the pre-move board. */
            {
                static INT after[SZX][SZY];
                char wire[28], turnAfter[8];
                strcpy(wire, mv);
                memcpy(after, Squares, sizeof after);
                strcpy(turnAfter, Turn);
                memcpy(Squares, snap, sizeof after);
                strcpy(Turn, mover);              /* the cache must be the MOVER's, not the reply's */
                buildCache();
                if (matchMove(wire) > 0) roundTripped++;
                else {
                    int q;
                    printf("FAIL - we send \"%s\" but would refuse it back\n", wire);
                    printf("       cache entries from that square:");
                    for (q = 1; q <= cacheN; q++)
                        if (CompLegal[q].StartFile == ef && CompLegal[q].StartRank == er)
                            printf(" %s", cache[q]);
                    printf("\n       victim=%s mover=%s\n",
                           Squares[lf][lr] ? Pieces[abs(Squares[lf][lr])].Name : "empty",
                           Squares[ef][er] ? Pieces[abs(Squares[ef][er])].Name : "empty");
                    failures++;
                }
                memcpy(Squares, after, sizeof after);
                strcpy(Turn, turnAfter);
            }

            for (r = 1; r <= BoardSizeY; r++) for (f = 1; f <= BoardSizeX; f++) if (snap[f][r] != Squares[f][r]) changed++;
            if (changed != 2) continue;                 /* something burned too; not modelled here */

            memcpy(sim, snap, sizeof sim);
            guiApply(sim, mv);
            for (r = 1; r <= BoardSizeY; r++)
                for (f = 1; f <= BoardSizeX; f++)
                    if (sim[f][r] != Squares[f][r]) {
                        if (!mismatched) printf("FAIL - a GUI applying \"%s\" does not reach the engine's board\n", mv);
                        mismatched++;
                    }
        }
    }
    printf("\n# %d igui moves found, all %d of them filed as a plain from-to before the rewrite\n",
           iguiSeen, plainForm);
    CHECK(iguiSeen > 0, "the test actually exercised some igui moves");
    CHECK(mismatched == 0, "a GUI applying what we send reproduces the engine's board");
    CHECK(roundTripped == iguiSeen && iguiSeen > 0,
          "every igui we send is a move we would accept back in that same form");
    printf(failures ? "\n%d failure(s)\n" : "\nall passed\n", failures);
    return failures != 0;
}
