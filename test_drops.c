/* Self-check for the GUI-facing drop labels (DROP_LABELS / buildDropLetters / canonDrop).
 * The GUI spells a drop with the variant's own piece letter -- QBoard sends a Wa Shogi
 * Sparrow Pawn as "P@h6" -- so a label that only the engine agrees with makes the drop
 * either refused ("no droppable piece is labelled P") or, when the letter happens to name
 * another hand piece, silently played with the WRONG piece. Includes svengine.c directly
 * (main renamed) so the real buildDropLetters/matchMove/applyIndex are exercised.
 * Build:  cl /nologo /O2 /W2 /I. /Fe:test_drops.exe test_drops.c backend.c nullfront.c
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

/* hand slot of the piece with this sname for the side to move, or 0 */
static int handSlot(const char *sname)
{
    int i, lo = !strcmp(Turn, "Black") ? 1 : Capture + 1;
    for (i = 0; i < Capture; i++)
        if (!strcmp(Pieces[abs(CapRef[lo + i])].sname, sname)) return lo + i;
    return 0;
}

/* clear the side-to-move's pieces of this type off <file> -- a pawn drop needs the file
 * empty of your own pawns (nifu), which at the start position it never is */
static void clearFile(int file, const char *sname)
{
    int r, black = !strcmp(Turn, "Black");     /* Black's pieces are the positive ones */
    for (r = 1; r <= BoardSizeY; r++) {
        int p = Squares[file][r];
        if (p == 0 || (p > 0) != black) continue;
        if (strcmp(Pieces[abs(p)].sname, sname)) continue;
        Squares[file][r] = 0; Grafix[file][r] = -1;
    }
}

/* give the side to move one <sname> in hand and regenerate */
static int giveInHand(const char *sname)
{
    int slot = handSlot(sname);
    assert(slot != 0);
    InHand[slot] = 1;
    buildCache();
    return slot;
}

/* assert that <sname> is labelled <label> in the current variant */
static void checkLabel(const char *sname, char label)
{
    char msg[96]; int i, p = 0;
    for (i = 1; i <= Capture; i++)
        if (!strcmp(Pieces[abs(CapRef[i])].sname, sname)) { p = abs(CapRef[i]); break; }
    sprintf(msg, "%s %s is labelled '%c'", Choice, sname, label);
    CHECK(p && dropLetter[p] == label, msg);
}

/* the move index for <mv>, plus a report of which piece it would drop */
static void checkDrop(const char *mv, const char *sname)
{
    char msg[96];
    int k = matchMove(mv);
    sprintf(msg, "%s: %s drops the %s", Choice, mv, sname);
    CHECK(k && CompLegal[k].StartFile == 0 && !strcmp(Pieces[abs(CompLegal[k].StartPiece)].sname, sname), msg);
}

int main(void)
{
    int k;

    /* ---- Wa Shogi: every hand piece carries CrazyWa's letter ---- */
    startGame(findVariant("Wa"));
    CHECK(Drop == 1 && Capture == 16, "Wa: drops enabled, 16 pieces droppable");
    checkLabel("SP",  'P');   /* Sparrow Pawn    -- the reported bug: was 'J' */
    checkLabel("CE",  'E');   /* Cloud-Eagle     -- was 'C', i.e. QBoard's Flying Cock */
    checkLabel("FC",  'C');   /* Flying Cock     -- was 'E' */
    checkLabel("BDg", 'D');   /* Blind Dog       -- was 'B' */
    checkLabel("FGs", 'G');   /* Flying Goose    -- was 'D', i.e. QBoard's Blind Dog */
    checkLabel("CM",  'M');   /* Climbing Monkey -- was 'G', i.e. QBoard's Flying Goose */
    checkLabel("LH",  'H');   /* Liberated Horse -- was 'L', i.e. QBoard's Swooping Owl */
    checkLabel("SO",  'L');   /* Swooping Owl    -- was 'H', i.e. QBoard's Liberated Horse */
    checkLabel("SC",  'U');   /* Strutting Crow  -- was 'I' */
    checkLabel("VSt", 'V');   /* Violent Stag    -- was 'A' */
    checkLabel("VW",  'W');   /* Violent Wolf    -- was 'V', i.e. QBoard's Violent Stag */
    checkLabel("TFo", 'X');   /* Treacherous Fox -- was 'T' */
    checkLabel("FFa", 'F');
    checkLabel("OC",  'O');
    checkLabel("RR",  'R');
    checkLabel("SW",  'S');

    /* the move from the bug report, in the position it came from: the h-file Sparrow Pawn
     * had already been traded off, so h6 is a legal drop */
    clearFile(8, "SP");
    giveInHand("SP");
    checkDrop("P@h6", "SP");
    k = matchMove("P@h6");
    CHECK(k && applyIndex(k) && Squares[8][6] != 0 &&
          !strcmp(Pieces[abs(Squares[8][6])].sname, "SP"), "Wa: P@h6 puts a Sparrow Pawn on h6");

    /* 'X' is a drop label here, not the "e2xe4" capture marker normalize() strips */
    startGame(findVariant("Wa"));
    giveInHand("TFo");
    checkDrop("X@h6", "TFo");

    /* the engine's own drops go out with the same letters */
    startGame(findVariant("Wa"));
    clearFile(8, "SP");
    giveInHand("SP");
    for (k = 1; k <= cacheN; k++)
        if (CompLegal[k].StartFile == 0) break;
    CHECK(k <= cacheN && cache[k][0] == 'P', "Wa: an emitted Sparrow Pawn drop reads 'P@...'");

    /* ---- Yari Shogi: three "Y*" snames used to collide onto bumped letters ---- */
    startGame(findVariant("Yari"));
    checkLabel("YR", 'R');    /* was 'Y' */
    checkLabel("YB", 'B');    /* was 'A' */
    checkLabel("YN", 'N');    /* was 'B', i.e. QBoard's Yari Bishop */
    checkLabel("P",  'P');
    giveInHand("YR");
    checkDrop("R@d5", "YR");
    checkDrop("Y@d5", "YR");  /* QBoard writes 'Y' for the Yari Rook but only reads 'R' */

    /* ---- Judkins: QBoard writes a Knight 'Y', reads it back as 'N' ---- */
    startGame(findVariant("Judkin"));
    checkLabel("N", 'N');
    giveInHand("N");
    checkDrop("N@c3", "N");
    checkDrop("Y@c3", "N");

    /* ---- Shogi: the sname initials were already the GUI's letters; keep them ---- */
    startGame(findVariant("Shogi"));
    checkLabel("P", 'P'); checkLabel("L", 'L'); checkLabel("N", 'N'); checkLabel("S", 'S');
    checkLabel("G", 'G'); checkLabel("B", 'B'); checkLabel("R", 'R');
    clearFile(5, "P");
    giveInHand("P");
    checkDrop("P@e5", "P");

    printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures != 0;
}
