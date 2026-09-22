/* Self-check for setboard (setPosition / fmtPosition / the PIECE_CODES letter map).
 *
 * setboard is how a GUI hands the engine a position to analyse, and a FEN names its pieces with
 * the GUI's letters. Get one letter wrong and the position arrives with the wrong piece on a
 * square -- quietly, since nothing in the protocol answers back. These pin: every variant's
 * position survives the round trip (board, hand and legal moves identical), the side to move is
 * read the way the GUI writes it, pieces in hand come back as droppable, and a FEN the engine
 * cannot read is refused with the board left alone.
 *
 * Includes svengine.c directly (main renamed) so the real code runs.
 * Build:  cl /nologo /O2 /W2 /I. /Fe:test_setboard.exe test_setboard.c backend.c nullfront.c
 * Run from this directory (needs ./Data). Exit 0 = all assertions passed. */
#define main svengine_main
#include "svengine.c"
#undef main

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) { printf("ok   - %s\n", msg); } \
    else { printf("FAIL - %s\n", msg); failures++; } \
} while (0)

static const char *TOKENS[] = {
    "shogi", "micro_shogi", "5x5+5_shogi", "6x6+6_shogi", "whale_shogi", "7x7+6_shogi",
    "yarishogi", "heian_shogi", "sho", "crazywa", "heian_dai_shogi", "chu", "dai",
    "tenjiku", "daidai", "maka", "tai",
};
#define NTOKENS ((int)(sizeof TOKENS / sizeof TOKENS[0]))

static void start(const char *token)
{
    const VariantInfo *v = findVariant(token);
    if (!v) { printf("FAIL - unknown variant %s\n", token); failures++; return; }
    startGame(v);
}

int main(void)
{
    char msg[160], fen[4096], again[4096], err[192];
    int t;

    /* 1. every variant: write the position out, hand it straight back, expect no change */
    for (t = 0; t < NTOKENS; t++) {
        INT before[SZX][SZY];
        int hand[2 * 30], moves, i, same = 1;
        start(TOKENS[t]);
        if (codeErr[0]) {
            sprintf(msg, "%s: the GUI's letters are known (%s)", TOKENS[t], codeErr);
            CHECK(0, msg);
            continue;
        }
        memcpy(before, Squares, sizeof before);
        for (i = 1; i <= Capture * 2; i++) hand[i] = InHand[i];
        moves = cacheN;
        fmtPosition(fen, sizeof fen);

        start(TOKENS[t]);                     /* a fresh game, then the position handed over */
        sprintf(msg, "%s: setboard accepts the position it just wrote", TOKENS[t]);
        CHECK(setPosition(fen, err, sizeof err), msg);

        if (memcmp(before, Squares, sizeof before)) same = 0;
        for (i = 1; i <= Capture * 2; i++) if (hand[i] != InHand[i]) same = 0;
        sprintf(msg, "%s: the same board and hand come back", TOKENS[t]);
        CHECK(same, msg);
        sprintf(msg, "%s: the same %d legal moves come back", TOKENS[t], moves);
        CHECK(moves == cacheN, msg);

        fmtPosition(again, sizeof again);
        sprintf(msg, "%s: and it writes the position the same way again", TOKENS[t]);
        CHECK(!strcmp(fen, again), msg);
    }

    /* 2. the side to move is the GUI's, not ours: it writes the near (upper-case) side 'w', and
     *    that is ShogiVar's Black -- the side the backend starts with. */
    start("shogi");
    fmtPosition(fen, sizeof fen);
    CHECK(strstr(fen, " w") != NULL, "shogi: the opening position is the upper-case side to move");
    {
        char lower[4096];
        char *p;
        strcpy(lower, fen);
        p = strrchr(lower, 'w');
        if (p) *p = 'b';
        CHECK(setPosition(lower, err, sizeof err), "shogi: the same position with the other side to move");
        CHECK(!strcmp(Turn, "White"), "shogi: which is the far side, White to the backend");
        CHECK(setPosition(fen, err, sizeof err) && !strcmp(Turn, "Black"), "shogi: and back again");
    }

    /* 3. pieces in hand arrive as pieces in hand, and can be dropped */
    start("shogi");
    {
        int k, drops = 0;
        CHECK(setPosition("lnsgkgsnl/1r5b1/ppppppppp/9/9/9/PPPPPPPPP/1B5R1/LNSGKGSNL[Gg] w - 1",
                          err, sizeof err), "shogi: a position with a gold in each hand");
        for (k = 1; k <= cacheN; k++) if (strchr(cache[k], '@')) drops++;
        CHECK(drops > 0, "shogi: the gold in hand can be dropped");
    }

    /* 4. a FEN the engine cannot read changes nothing */
    start("chu");
    {
        INT before[SZX][SZY];
        char kept[4096];
        fmtPosition(kept, sizeof kept);
        memcpy(before, Squares, sizeof before);
        CHECK(!setPosition("lfcsgekgscfl/a1b1txot1b1a w", err, sizeof err),
              "chu: a FEN with too few ranks is refused");
        CHECK(!setPosition("zzzzzzzzzzzz/12/12/12/12/12/12/12/12/12/12/12 w", err, sizeof err),
              "chu: a FEN with a letter of no Chu piece is refused");
        CHECK(!setPosition("lfcsgekgscfl/a1b1txot1b1a/mvrhdqndhrvm/pppppppppppp/3i4i3/12/12/"
                           "3I4I3/PPPPPPPPPPPP/MVRHDNQDHRVM/A1B1TOXT1B1A/LFCSGKEGSCFL",
                           err, sizeof err),
              "chu: a FEN with no side to move is refused");
        CHECK(!memcmp(before, Squares, sizeof before), "chu: and the board is left as it was");
    }

    /* 5. a promoted piece is the GUI's "+<base>" */
    start("shogi");
    {
        int f, r, tokin = 0;
        CHECK(setPosition("lnsgkgsnl/1r5b1/ppppppppp/9/9/9/PP+PPPPPPP/1B5R1/LNSGKGSNL[] w - 1",
                          err, sizeof err), "shogi: a position with a promoted pawn");
        for (r = 1; r <= BoardSizeY; r++)
            for (f = 1; f <= BoardSizeX; f++) {
                int p = Squares[f][r];
                if (p > 0 && Pieces[abs(p)].sname[0] == '+') tokin++;
            }
        CHECK(tokin == 1, "shogi: which arrives as one promoted piece");
    }

    printf(failures ? "\n%d FAILURE(S)\n" : "\nall checks passed\n", failures);
    return failures ? 1 : 0;
}
