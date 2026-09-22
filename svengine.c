/*
 * svengine.c -- a standalone XBoard/CECP engine wrapped around ShogiVar's
 * rules + AI (backend.c), driven headlessly through nullfront.c.
 *
 * ShogiVar's backend.c is reused verbatim. The only backend change is a
 * behaviour-preserving split of CompMain() into GenCompMoves() (fill CompLegal[])
 * and MakeBestMove() (play CompLegal[BestMove]); CompMain() itself is unchanged.
 *
 * Move exchange strategy: on every position where a move must be validated or
 * chosen, we generate the full legal-move list once (GenCompMoves), format each
 * entry into a CECP coordinate string, and cache string<->index. Incoming moves
 * are matched by string comparison; our own move is formatted from the same
 * table. This makes multi-digit ranks, drops and promotion/deferral all fall out
 * of one formatter, and it disambiguates moves that share a from/to square (Chu
 * lion moves) because their cached strings differ.
 *
 * Coordinate encoding follows XBoard's own macros: file 'a' is the leftmost file
 * (AAA), and the rank character is r + ONE where ONE = '1' - (BOARD_HEIGHT > 9),
 * so on boards taller than 9 ranks the bottom rank is '0' and ranks >= 10 print
 * as two decimal digits (XBoard common.h / CoordsToComputerAlgebraic).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

#include "common.h"
#include "backend.h"
#include "frontend.h"

/* ---- backend.c globals we drive (not all are exported by backend.h) ---- */
#define SZX 26
#define SZY 26

typedef struct { INT StartFile, StartRank, EndFile, EndRank, StartPiece, EndPiece; } LegalList;
typedef struct { INT File, Rank, Piece; } Layout;

extern INT Squares[SZX][SZY], Grafix[SZX][SZY];
extern LegalList CompLegal[2001];
extern Layout ExtraCapture[2001];
extern Layout LionVictim;
extern Layout ExtraCapture2[2001];  /* second intermediate of a 3-leg move */
extern Layout LionVictim2;
extern INT BestMove, CompMove, Evaluate, Influence, EndMove, LionPiece;
extern INT Loading, GameOver, Drop, Capture, Reload, Suggest, LookMate, PieceNum;
extern INT ShowLast, Eval, Notate, Timing, AutoPromote, SeeMove, Level;
extern INT WhiteKing, BlackKing;
extern INT CapRef[2 * 30];
extern INT InHand[2 * 30];
extern INT NoPro, Taken, Dropped, TeachVer, TurnCount;
extern INT MoveCount, EndTurn, Mate, Checked, WhiteLion, BlackLion;
extern STRING CMoveSTR;

/* backend.c history arrays Score/ShortScore/Captures are all [4001], indexed by TurnCount,
 * which NextTurn2() bumps once per ply (backend.c:3669); LionIgui writes ShortScore[TurnCount+1]
 * (backend.c:3036). A pass is the only move that advances TurnCount with zero board progress,
 * so a bare "@@@@" loop from a peer would reach the bound and overflow. Refuse a pass while
 * within this margin of the end. (A 4000-ply *real* game hits the same backend ceiling; that is
 * a pre-existing backend limit, out of scope here -- we only stop the trivially loopable case.) */
#define HISTORY_MAX 4000

extern void GenCompMoves(void);
extern void MakeBestMove(void);
extern void CompMain(void);
extern void LionIgui(void);
extern void SetKings(void);
extern void SetDifficulty(void);
extern void NullFrontInit(void);

/* ---- one variant table row ---- */
typedef struct {
    const char *choice;   /* ShogiVar 'Choice' string */
    const char *xname;    /* name announced to the GUI (variant / label) */
    int enc;              /* move-encoding completeness (informational; all are advertised):
                             0 = every legal move is a coordinate atom (<=9 ranks)
                             1 = plain atomic moves on a board taller than 9 ranks (ranks are
                                 1-based, >=10 as two digits, per XBoard's rule) -- as wire-
                                 complete as tier 0, just on a bigger board
                             2 = exotic: lion two-leg / igui / fire-demon burn / emperor teleport
                                 -- generated & played headlessly; multi-leg wire encoding is
                                 emitted best-effort (from,mid,to) but not yet fully conformant */
} VariantInfo;

/* All 17 ShogiVar variants load, generate legal moves, and play; all are advertised.
 * Names below are the caller's requested tokens. Note: ShogiVar has no Euro Shogi
 * (8x8) variant, so it is not present. ShogiVar 'Heian' is the 13x13 board (Heian Dai
 * Shogi) and 'HShogi' is the 9x8 board (Heian Shogi). */
static const VariantInfo VARIANTS[] = {
    { "Shogi",  "shogi",           0 },
    { "Micro",  "micro_shogi",     0 },
    { "Mini",   "5x5+5_shogi",     0 },
    { "Judkin", "6x6+6_shogi",     0 },  /* Judkins Shogi */
    { "Whale",  "whale_shogi",     0 },
    { "Tori",   "7x7+6_shogi",     0 },
    { "Yari",   "yarishogi",       0 },
    { "HShogi", "heian_shogi",     0 },  /* 9x8  Heian Shogi */
    { "Sho",    "sho",             0 },  /* Sho Shogi */
    { "Wa",     "crazywa",         1 },  /* 11x11 */
    { "Heian",  "heian_dai_shogi", 1 },  /* 13x13 Heian Dai Shogi */
    { "Chu",    "chu",             2 },  /* 12x12: two-leg lion + igui */
    { "Dai",    "dai",             2 },  /* 15x15: lion / lion-dog */
    { "Tenjiku","tenjiku",         2 },  /* 16x16: fire-demon burn; AI internally disabled */
    { "DaiDai", "daidai",          2 },  /* 17x17 */
    { "Maka",   "maka",            2 },  /* 19x19 Maka Dai Dai */
    { "Tai",    "tai",             2 },  /* 25x25: emperor teleport */
};
#define NVARIANTS ((int)(sizeof VARIANTS / sizeof VARIANTS[0]))

static const VariantInfo *findVariant(const char *name)
{
    int i;
    for (i = 0; i < NVARIANTS; i++)
        if (!strcmp(VARIANTS[i].choice, name) || !strcmp(VARIANTS[i].xname, name))
            return &VARIANTS[i];
    return NULL;
}

/* ---- engine state ---- */
static const VariantInfo *curVariant;
static int   forceMode  = 1;      /* CECP starts in force mode until "new"/"go" */
static char  enginePlays[8] = ""; /* "Black" / "White" / "" (nobody) */
static int   gameActive = 0;

/* move cache: cache[k] is the CECP string for CompLegal[k], 1..cacheN.
 * Worst case is a 3-leg move on a 25-rank board: 6 squares x 3 chars + 2 commas
 * + '+' + NUL = 22 chars, so 28 leaves slack. */
static char  cache[2001][28];
static int   cacheN = 0;

/* ---- coordinate formatting (XBoard ONE/AAA convention) ---- */

/* write the rank of ShogiVar Rank r (1..H) to out; returns chars written.
 * Follows XBoard's rule exactly (common.h: ONE = '1' - (BOARD_HEIGHT == 10)):
 * ranks are 1-based (bottom rank '1') on every board EXCEPT one of exactly 10
 * ranks, where counting starts at 0 (bottom '0', ranks 0..9) so each still fits a
 * single digit. On taller boards ranks >= 10 print as two digits. No ShogiVar
 * variant has exactly 10 ranks, so in practice every board here is 1-based. */
static int fmtRank(int r, char *out)
{
    int rtFromBottom = BoardSizeY - r;               /* Rank H = bottom = 0 */
    int one = (BoardSizeY == 10) ? '0' : '1';
    int v = rtFromBottom + (one - '0');              /* the displayed rank number */
    if (rtFromBottom + one <= '9') { out[0] = (char)(rtFromBottom + one); return 1; }
    out[0] = (char)(v / 10 + '0');
    out[1] = (char)(v % 10 + '0');
    return 2;
}

/* ShogiVar (File,Rank) -> "<file><rank>" ; File 1 = 'a' (leftmost) */
static int fmtSquare(int file, int rank, char *out)
{
    int n = 0;
    out[n++] = (char)('a' + (file - 1));
    n += fmtRank(rank, out + n);
    return n;
}

/* A drop letter per droppable piece TYPE (abs piece number). The GUI spells a drop with
 * the variant's own piece letter -- QBoard sends a Wa Shogi Sparrow Pawn as "P@h6" -- so
 * that is what the label has to be. Deriving it from the sname's initial (the fallback
 * below) only agrees with the GUI where the initials happen to BE those letters: true for
 * shogi/mini/judkins/whale/tori, false for Wa, where 11 of the 16 hand pieces came out
 * wrong. The Sparrow Pawn was labelled 'J' (so "P@h6" was refused as an unknown piece),
 * and worse, 'C', 'D', 'E', 'G', 'H', 'L', 'V' and 'W' each named a DIFFERENT piece than
 * the GUI means by them, so those drops silently played the wrong piece.
 *
 * DROP_LABELS overrides the fallback where it disagrees with the GUI, keyed by variant +
 * sname (unique: promoted pieces carry a '+' sname). labels[0] is the letter we emit; the
 * rest are also accepted from the GUI, because QBoard is not always self-consistent -- it
 * writes a Judkins Knight as 'Y' but reads only 'N' back, and the reverse for the Yari
 * Rook, so both directions need both letters. */
static const struct { const char *choice, *sname, *labels; } DROP_LABELS[] = {
    /* Wa Shogi -- CrazyWa's letters */
    { "Wa", "CE",  "E" }, { "Wa", "FFa", "F" }, { "Wa", "BDg", "D" }, { "Wa", "CM",  "M" },
    { "Wa", "FC",  "C" }, { "Wa", "FGs", "G" }, { "Wa", "LH",  "H" }, { "Wa", "OC",  "O" },
    { "Wa", "RR",  "R" }, { "Wa", "SP",  "P" }, { "Wa", "SC",  "U" }, { "Wa", "SW",  "S" },
    { "Wa", "SO",  "L" }, { "Wa", "TFo", "X" }, { "Wa", "VSt", "V" }, { "Wa", "VW",  "W" },
    /* Yari Shogi -- three "Y*" snames, so two of them were getting a bumped letter */
    { "Yari", "YR", "RY" }, { "Yari", "YB", "B" }, { "Yari", "YN", "N" },
    /* Knight: 'Y' on these boards is the GUI's letter, 'N' is the one it parses */
    { "Judkin", "N", "NY" }, { "Micro", "N", "NY" },
};

static char dropLetter[1000];   /* piece type -> the label we print */
static char dropAlias[128];     /* any label the GUI may send -> the label we print */

static const char *guiLabels(const char *sname)
{
    int i;
    for (i = 0; i < (int)(sizeof DROP_LABELS / sizeof DROP_LABELS[0]); i++)
        if (!strcmp(DROP_LABELS[i].choice, Choice) && !strcmp(DROP_LABELS[i].sname, sname))
            return DROP_LABELS[i].labels;
    return NULL;
}

static void buildDropLetters(void)
{
    int i; char used[128];
    memset(dropLetter, 0, sizeof dropLetter);
    memset(dropAlias, 0, sizeof dropAlias);
    memset(used, 0, sizeof used);
    /* pass 1: the tabled GUI letters, claimed before pass 2 can bump another piece onto one */
    for (i = 1; i <= Capture; i++) {
        int p = abs(CapRef[i]);
        const char *labels;
        if (p <= 0 || p >= 1000 || dropLetter[p]) continue;
        if ((labels = guiLabels(Pieces[p].sname)) == NULL) continue;
        dropLetter[p] = labels[0];
        /* the accepted letters are reserved too, so pass 2 cannot bump a piece onto one and
         * leave the GUI's spelling pointing at two pieces */
        for (; *labels; labels++) { dropAlias[(int)*labels] = dropLetter[p]; used[(int)*labels] = 1; }
    }
    /* pass 2: the sname's initial, collisions resolved to the next free letter */
    for (i = 1; i <= Capture; i++) {
        int p = abs(CapRef[i]);
        char c;
        if (p <= 0 || p >= 1000 || dropLetter[p]) continue;
        c = (char)toupper((unsigned char)Pieces[p].sname[0]);
        if (c < 'A' || c > 'Z' || used[(int)c])
            for (c = 'A'; c <= 'Z'; c++) if (!used[(int)c]) break;
        used[(int)c] = 1;
        dropLetter[p] = c;
        dropAlias[(int)c] = c;
    }
}

/* Rewrite a drop's label in place to the letter WE spell it with: uppercase, then through
 * dropAlias so a letter the GUI writes but does not read back still finds its piece. */
static void canonDrop(char *s)
{
    unsigned char c;
    if (!s[0] || s[1] != '@') return;
    c = (unsigned char)toupper((unsigned char)s[0]);
    s[0] = (c < sizeof dropAlias && dropAlias[c]) ? dropAlias[c] : (char)c;
}

/* Format CompLegal[k] (+ExtraCapture[k]) into a CECP move string, in HaChu's notation.
 *
 * A lion move that passes through an intermediate square (ExtraCapture[k], set by the backend's
 * CompLion/CompLionPower for every two-leg or igui move) is written as two full legs joined by
 * a comma -- "<from><mid>,<mid><to>" -- exactly as HaChu's MoveToText does (move.c). emitMove()
 * later splits this on the comma to send one `move` line per leg (HaChu's multiLine form). An
 * igui (capture in place) has to == from, so the second leg returns to the start square.
 *
 * Keying on ExtraCapture[k].File (the intermediate square is present) rather than .Piece (an
 * en-route piece was captured) means EVERY two-leg lion move carries its intermediate, matching
 * HaChu and disambiguating two empty-path two-steps that reach the same square via different
 * intermediates -- they used to both collapse to "<from><to>" and alias in matchMove(). */
static void fmtMove(int k, char *out)
{
    LegalList *m = &CompLegal[k];
    int n = 0;
    if (m->StartFile == 0) {
        /* drop: <PieceLetter>@<dest> with a per-type unique letter */
        int p = abs(m->StartPiece);
        char c = (p > 0 && p < 1000 && dropLetter[p]) ? dropLetter[p]
                 : (char)toupper((unsigned char)Pieces[p].sname[0]);
        out[n++] = c;
        out[n++] = '@';
        n += fmtSquare(m->EndFile, m->EndRank, out + n);
    } else {
        n += fmtSquare(m->StartFile, m->StartRank, out + n);
        if (ExtraCapture[k].File != 0) {
            /* lion two-leg / igui: "<from><mid>,<mid><to>" -- close the first leg on the
             * intermediate, then open the second leg from it. */
            n += fmtSquare(ExtraCapture[k].File, ExtraCapture[k].Rank, out + n);
            out[n++] = ',';
            n += fmtSquare(ExtraCapture[k].File, ExtraCapture[k].Rank, out + n);
            if (ExtraCapture2[k].File != 0) {
                /* 3-leg: "<from><mid1>,<mid1><mid2>,<mid2><to>" */
                n += fmtSquare(ExtraCapture2[k].File, ExtraCapture2[k].Rank, out + n);
                out[n++] = ',';
                n += fmtSquare(ExtraCapture2[k].File, ExtraCapture2[k].Rank, out + n);
            }
        }
        n += fmtSquare(m->EndFile, m->EndRank, out + n);
        /* promotion: a board move whose piece type changes carries a trailing '+'.
         * The promote/defer pair share from/to, so '+' is what tells them apart. */
        if (abs(m->EndPiece) != abs(m->StartPiece)) out[n++] = '+';
    }
    out[n] = '\0';
}

/* Send a move to the GUI as one `move` line per leg (HaChu's multiLine convention): a lion
 * cache string "<from><mid>,<mid><to>" is emitted as
 *     move <from><mid>,
 *     move <mid><to>
 * the trailing comma on each non-final leg being the continuation marker. A plain move (no
 * comma) is a single line. The final leg carries the promotion '+' if any. */
static void emitMove(const char *s)
{
    const char *c;
    while ((c = strchr(s, ',')) != NULL) {
        printf("move %.*s,\n", (int)(c - s), s);
        s = c + 1;
    }
    printf("move %s\n", s);
    fflush(stdout);
}

/* ---- move generation + caching ---- */

static void resetSearchFlags(void)
{
    CompMove = 0; Evaluate = 0; Influence = 0; EndMove = 0; SeeMove = 1;
}

/* generate legal moves for the side to move and (re)build the string cache */
static void buildCache(void)
{
    int k;
    LionPiece = -1;
    SeeMove = 1;                 /* REQUIRED: Lion moves are only emitted when SeeMove==1 */
    /* GenCompMoves() writes ExtraCapture[k] only for the lion moves it emits; other slots
     * keep whatever the PREVIOUS generation left there. It is zeroed nowhere GenCompMoves
     * reaches -- only ConsiderMove (backend.c:1813) clears it, and we bypass that. So an
     * ordinary move can inherit a stale en-route square: fmtMove then prints a phantom
     * "<from>,<stale>,<to>" leg (making the move unmatchable, so a legal move is refused),
     * and applyIndex would feed the stale square to LionVictim and delete an innocent piece.
     * Clear it up front so only this generation's real lion legs remain. */
    memset(ExtraCapture, 0, sizeof ExtraCapture);
    memset(ExtraCapture2, 0, sizeof ExtraCapture2);
    GenCompMoves();              /* fills CompLegal[1..LegalMoves], ExtraCapture[], Comp[]=Squares */
    resetSearchFlags();
    cacheN = LegalMoves;
    for (k = 1; k <= cacheN; k++) fmtMove(k, cache[k]);
}

/* case/space-insensitive-ish normalisation of an incoming move string.
 * Output is capped at 27 chars + NUL (callers pass 28-byte buffers); any legal
 * move string is <= 22 chars, so truncation only ever hits junk input. */
static void normalize(const char *in, char *out)
{
    int j = 0;
    while (*in && j < 27) {
        char c = *in++;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        /* tolerate 7g-7f / e2xe4 -- but not on a drop label ("X@d5" is Wa's Treacherous Fox) */
        if ((c == 'x' || c == 'X' || c == '-') && *in != '@') continue;
        out[j++] = c;
    }
    out[j] = '\0';
}

/* like normalize() but strips only whitespace -- 'x' is a real FILE letter on
 * Tai's 25-wide board, so the lenient pass can alias distinct moves there */
static void stripSpace(const char *in, char *out)
{
    int j = 0;
    while (*in && j < 27) {
        char c = *in++;
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') out[j++] = c;
    }
    out[j] = '\0';
}

static int parseSquare(const char *s, int *i, int *file, int *rank);
static int onBoard(int file, int rank);

/* return the CompLegal index whose formatted string is s, or 0 if none */
static int matchFormatted(const char *s)
{
    char want[28], have[28]; int k;
    /* exact pass first: QBoard echoes fmtMove's own format verbatim, and only the
     * exact pass is immune to the 'x'-stripping aliasing above */
    stripSpace(s, want);
    canonDrop(want);
    for (k = 1; k <= cacheN; k++)
        if (!strcmp(want, cache[k])) return k;
    normalize(s, want);
    canonDrop(want);
    for (k = 1; k <= cacheN; k++) {
        normalize(cache[k], have);
        if (!strcmp(want, have)) return k;
    }
    return 0;
}

/* return the CompLegal index matching s, or 0 if none */
static int matchMove(const char *s)
{
    char t[28], one[28], b1[8], b2[8];
    int k = matchFormatted(s);
    int i = 0, f1, r1, f2, r2, f3, r3, f4, r4;

    if (k) return k;

    /* An igui -- capture in place -- arrives from a GUI in the two-leg form it builds for any lion
     * move, "<from><victim>,<victim><from>", because that is the form we send it in (rewriteIgui).
     * Our own cache still holds the one-leg "<from><victim>" that ShogiVar files it as, so the
     * strings do not meet and a legal move would be refused. Reduce the round trip to that one leg.
     * Only when the middle square holds an ENEMY piece: with an empty middle the same shape is a
     * jitto, a lion stepping out and back, which is the pass and has its own path (isPass). */
    stripSpace(s, t);
    if (!strchr(t, ',')) return 0;
    if (!parseSquare(t, &i, &f1, &r1) || !parseSquare(t, &i, &f2, &r2)) return 0;
    if (t[i] == ',') i++;
    if (!parseSquare(t, &i, &f3, &r3) || !parseSquare(t, &i, &f4, &r4)) return 0;
    if (t[i] != '\0') return 0;                       /* a third leg or a promotion: not an igui */
    if (f2 != f3 || r2 != r3) return 0;               /* the legs must join at the victim */
    if (f1 != f4 || r1 != r4) return 0;               /* and come home: that is what makes it igui */
    if (!onBoard(f1, r1) || !onBoard(f2, r2)) return 0;
    if (Squares[f1][r1] == 0 || Squares[f2][r2] == 0) return 0;
    if ((Squares[f1][r1] > 0) == (Squares[f2][r2] > 0)) return 0;   /* own piece: not a capture */

    b1[fmtSquare(f1, r1, b1)] = '\0';                 /* fmtSquare returns a length only */
    b2[fmtSquare(f2, r2, b2)] = '\0';
    sprintf(one, "%s%s", b1, b2);
    return matchFormatted(one);
}

/* ---- illegal-move diagnostics ---- */

static const char *colorOf(int piece) { return piece > 0 ? "Black" : "White"; }

/* Parse one square at s[*i]: a file letter then 1-2 rank digits, into ShogiVar
 * (file 1.., rank 1..). Inverse of fmtSquare/fmtRank. Returns 1 on success. */
static int parseSquare(const char *s, int *i, int *file, int *rank)
{
    int f, digits = 0, val = 0, one;
    char c = s[*i];
    if (c < 'a' || c > 'z') return 0;
    f = c - 'a' + 1;
    (*i)++;
    while (s[*i] >= '0' && s[*i] <= '9') { val = val * 10 + (s[*i] - '0'); (*i)++; digits++; }
    if (!digits) return 0;
    one = (BoardSizeY == 10) ? 0 : 1;            /* inverse of fmtRank's ONE offset */
    *file = f;
    *rank = BoardSizeY - val + one;              /* Rank = H - displayed + one */
    return 1;
}

static int onBoard(int file, int rank)
{
    return file >= 1 && file <= BoardSizeX && rank >= 1 && rank <= BoardSizeY;
}

/* Count this side's legal moves from (ff,fr); append up to `cap` destinations to `list`. */
static int legalFrom(int ff, int fr, char *list, int cap)
{
    int k, n = 0; list[0] = '\0';
    for (k = 1; k <= cacheN; k++) {
        if (CompLegal[k].StartFile != ff || CompLegal[k].StartRank != fr) continue;
        if (n < cap) {
            char sq[8]; int m = fmtSquare(CompLegal[k].EndFile, CompLegal[k].EndRank, sq); sq[m] = 0;
            if (n) strcat(list, " ");
            strcat(list, sq);
        }
        n++;
    }
    return n;
}

/* Print a CECP "Illegal move (reason): mv" line naming the piece + colour and the
 * specific cause. Reason text is kept free of '(' ')' ':' so the line stays parseable.
 * Assumes buildCache() has run for the side to move (cache = its legal moves). */
static void explainIllegal(const char *mvRaw)
{
    char s[64]; int i = 0;
    int isDrop = 0; char dl = 0;
    int ff = 0, fr = 0, tf = 0, tr = 0, plus = 0;
    int from, to, sideBlack;
    char reason[300];

    normalize(mvRaw, s);
    canonDrop(s);
    sideBlack = !strcmp(Turn, "Black");

    if (s[0] && s[1] == '@') { isDrop = 1; dl = s[0]; i = 2; }

    if (isDrop) {
        int p = 0, k, inHand = 0;
        for (k = 1; k <= Capture; k++) { int q = abs(CapRef[k]); if (q > 0 && q < 1000 && dropLetter[q] == dl) { p = q; break; } }
        if (!parseSquare(s, &i, &tf, &tr) || !onBoard(tf, tr))
            snprintf(reason, sizeof reason, "the drop square is off the %dx%d board", BoardSizeX, BoardSizeY);
        else if (!p)
            snprintf(reason, sizeof reason, "no droppable piece is labelled %c", dl);
        else {
            int lo = sideBlack ? 1 : Capture + 1, hi = sideBlack ? Capture : Capture * 2, slot;
            for (slot = lo; slot <= hi; slot++) if (abs(CapRef[slot]) == p && InHand[slot] > 0) inHand = 1;
            if (!inHand)
                snprintf(reason, sizeof reason, "%s has no %s in hand to drop", Turn, Pieces[p].Name);
            else if (Squares[tf][tr] != 0)
                snprintf(reason, sizeof reason, "the square holds a %s %s", colorOf(Squares[tf][tr]), Pieces[abs(Squares[tf][tr])].Name);
            else
                snprintf(reason, sizeof reason, "dropping the %s there is not a legal drop", Pieces[p].Name);
        }
        printf("Illegal move (%s): %s\n", reason, mvRaw); fflush(stdout);
        return;
    }

    if (!parseSquare(s, &i, &ff, &fr)) {
        printf("Illegal move (the move cannot be parsed): %s\n", mvRaw); fflush(stdout); return;
    }
    { int j = i, lf, lr, got = 0;         /* to-square = last square token (skip lion mid-legs) */
      while (s[j]) {
        if (s[j] >= 'a' && s[j] <= 'z') { int jj = j; if (parseSquare(s, &jj, &lf, &lr)) { tf = lf; tr = lr; j = jj; got = 1; continue; } }
        j++;
      }
      if (!got) { tf = ff; tr = fr; }
    }
    plus = (strchr(s, '+') != NULL);

    if (!onBoard(ff, fr)) {
        snprintf(reason, sizeof reason, "the from square is off the %dx%d board", BoardSizeX, BoardSizeY);
    } else if (!onBoard(tf, tr)) {
        snprintf(reason, sizeof reason, "the to square is off the %dx%d board", BoardSizeX, BoardSizeY);
    } else if ((from = Squares[ff][fr]) == 0) {
        snprintf(reason, sizeof reason, "there is no piece on the from square");
    } else if ((from > 0) != sideBlack) {
        snprintf(reason, sizeof reason, "that piece is the %s %s but it is %s to move",
                 colorOf(from), Pieces[abs(from)].Name, Turn);
    } else if ((to = Squares[tf][tr]) != 0 && (to > 0) == (from > 0)) {
        snprintf(reason, sizeof reason, "the %s %s cannot capture your own %s",
                 colorOf(from), Pieces[abs(from)].Name, Pieces[abs(to)].Name);
    } else {
        char list[256]; int nfrom = legalFrom(ff, fr, list, 12);
        int k, sameSquare = 0, promRequired = 0, promForbidden = 0;
        for (k = 1; k <= cacheN; k++) {
            if (CompLegal[k].StartFile != ff || CompLegal[k].StartRank != fr) continue;
            if (CompLegal[k].EndFile != tf || CompLegal[k].EndRank != tr) continue;
            sameSquare = 1;
            { int legalProm = (abs(CompLegal[k].EndPiece) != abs(CompLegal[k].StartPiece));
              if (legalProm && !plus) promRequired = 1;
              if (!legalProm && plus) promForbidden = 1; }
        }
        from = Squares[ff][fr];
        if (sameSquare && promRequired)
            snprintf(reason, sizeof reason, "the %s %s must promote on this move so append a +", colorOf(from), Pieces[abs(from)].Name);
        else if (sameSquare && promForbidden)
            snprintf(reason, sizeof reason, "the %s %s cannot promote on this move so remove the +", colorOf(from), Pieces[abs(from)].Name);
        else if (nfrom == 0)
            snprintf(reason, sizeof reason, "the %s %s has no legal move now it may be blocked pinned or your King is in check", colorOf(from), Pieces[abs(from)].Name);
        else
            snprintf(reason, sizeof reason, "the %s %s does not move to that square its legal targets are %s%s",
                     colorOf(from), Pieces[abs(from)].Name, list, nfrom > 12 ? " ..." : "");
    }
    printf("Illegal move (%s): %s\n", reason, mvRaw); fflush(stdout);
}

/* Tenjiku, Maka and Tai are won by capturing the King outright, and that one move does not
 * change hands: CheckMate() (backend.c:839) sets Mate=1, and MakeBestMove() ends with
 * "if(Mate != 1) NextTurn2();" (backend.c:1382), so the turn never flips. The move still
 * stood - the King is off the board and GameOver is set - so the "did Turn flip?" verdict
 * below would read the winning move as refused and report it back as illegal.
 *
 * Put Turn where NextTurn2() would have left it: on the side that just lost. That is the
 * invariant every result announcement reads, and it makes the verdict true again. */
static void settleGameEndingCapture(const char *before, int wasOver)
{
    if (GameOver && !wasOver && !strcmp(before, Turn))
        strcpy(Turn, !strcmp(Turn, "Black") ? "White" : "Black");
}

/* Apply CompLegal[k] onto the board via the backend's own move path.
 * Returns 0 if the backend refused the move. CompLegal[] is only PSEUDO-legal: nothing
 * filters out moves that leave your own King en prise. The backend catches those the way
 * the GUI does -- it plays the move, LookCheck() sees the King attacked (Checked==2) and
 * NextTurn2() rolls it back with TakeBack() (backend.c:3685) -- leaving Turn unflipped.
 * So a flipped Turn is the backend's "the move stood" verdict, for real moves as for the
 * null move. Without this the engine would report nothing, the GUI would believe an
 * illegal move was played, and the two would silently desync. */
static int applyIndex(int k)
{
    char was[8];
    int wasOver = GameOver;
    strcpy(was, Turn);
    BestMove = k;
    LionVictim.Piece = ExtraCapture[k].Piece;   /* mandatory for lion en-route capture */
    LionVictim.File  = ExtraCapture[k].File;
    LionVictim.Rank  = ExtraCapture[k].Rank;
    LionVictim2.Piece = ExtraCapture2[k].Piece;
    LionVictim2.File  = ExtraCapture2[k].File;
    LionVictim2.Rank  = ExtraCapture2[k].Rank;
    resetSearchFlags();
    MakeBestMove();                             /* plays it, flips turn via NextTurn2 */
    settleGameEndingCapture(was, wasOver);
    return strcmp(was, Turn) != 0;
}

/* ---- "@@@@": the CECP null move (pass) ---- */

/* Passing in the large variants is not a rules-level null move -- it is a lion move.
 * A lion-powered piece steps to an adjacent square and straight back (jitto), which
 * leaves the position unchanged and thus reads as a pass. ShogiVar already implements
 * exactly that: LionIgui() (backend.c:3014), reached in the GUI by double-clicking such
 * a piece ("It is now possible to effectively pass a turn with a Lion powered piece",
 * ChangeLog:93). So "@@@@" only has to drive LionIgui(); the rules come for free.
 *
 * LionIgui()'s own gate (backend.c:3027) is also what confines passing to Chu, Dai,
 * Tenjiku, DaiDai, Maka and Tai: those are precisely the six variants whose Data/*.dat
 * carries a piece with lion power, so no variant list is needed here -- the piece data
 * IS the list. (A side with no lion-powered piece left cannot pass, which is the
 * historic rule and what HaChu enforces too.)
 *
 * Returns the Grafix index LionIgui() wants in `I`, or -1 if this side cannot pass. */
static int passPiece(void)
{
    int f, r, black = !strcmp(Turn, "Black");
    if (BoardSizeY <= 11) return -1;            /* LionIgui's board gate (backend.c:3017) */
    for (r = 1; r <= BoardSizeY; r++)
        for (f = 1; f <= BoardSizeX; f++) {
            int p = Squares[f][r];
            if (p == 0 || (p > 0) != black) continue;
            if (Pieces[abs(p)].special == 'L' ||
                !strcmp(Pieces[abs(p)].Name, "Horned Falcon") ||
                !strcmp(Pieces[abs(p)].Name, "Soaring Eagle") ||
                (!strcmp(Pieces[abs(p)].Name, "Teaching King") && TeachVer == 2))
                return Grafix[f][r];
        }
    return -1;
}

/* Play the null move; returns 0 if the backend refused it.
 *
 * We do NOT hand-flip Turn: LionIgui() -> NextTurn() -> NextTurn2() is the backend's own
 * turn change, and it adjudicates the pass for us. A passer who would be left in check
 * trips LookCheck() -> Checked==2 -> TakeBack() (backend.c:3685), which undoes the pass
 * (board and Grafix restored, Turn flipped back) exactly as it would for any other move
 * that leaves the King attacked. So "did Turn flip?" IS the legality verdict, in
 * ShogiVar's own terms -- including its rule that Tenjiku/Maka/Tai *do* let you stay in
 * check (backend.c:3393) while Chu/Dai/DaiDai do not. */
static int applyPass(int graf)
{
    char was[8];
    strcpy(was, Turn);
    I = graf;
    /* A pass must leave the position unchanged, so it must not promote. NextTurn() offers
     * promotion whenever the piece stands in the zone (backend.c:3632) and nullfront's
     * MsgBox answers "Yes" (nullfront.c:16) -- a Tenjiku Lion would silently become a Lion
     * Hawk. NoPro is the backend's own "no promotion this turn" flag; NextTurn2 clears it. */
    NoPro = 1;
    Taken = 0; Dropped = 0;
    LionPiece = -1;              /* buildCache() resets this; the pass path skips buildCache, and a
                                    stale LionPiece==I would send LookCheck's Validate down LionPower2 */
    resetSearchFlags();          /* CompMove=0 -> LionIgui takes NextTurn()'s human path */
    strcpy(CMoveSTR, "");
    LionIgui();                  /* writes the TakeBack-safe Score[] self-entry, then NextTurn() */
    resetSearchFlags();
    return strcmp(was, Turn) != 0;
}

/* "@@@@" (tolerating a trailing \r). Deliberately not routed through normalize(): that
 * strips '-' and 'x', and its callers' buffers are smaller than an input line. */
static int isPass(const char *s)
{
    if (strncmp(s, "@@@@", 4)) return 0;
    for (s += 4; *s; s++) if (!isspace((unsigned char)*s)) return 0;
    return 1;
}

/* ---- variant / game setup ---- */

static void learnCodes(void);   /* defined with the setboard code below */
static void sendThinking(const char *mover, const char *pv, clock_t started);

static void engineDefaults(void)
{
    strcpy(Computer, "None");   /* never let the backend auto-reply */
    ShowLast = 0; Eval = 0; Notate = 0; Timing = 1; AutoPromote = 0;
    Suggest = 0; LookMate = 0; SeeMove = 1;
}

static const char *dataDir(void)
{
    const char *e = getenv("SHOGIVAR_DATA");
    return (e && *e) ? e : "./Data";
}

static void startGame(const VariantInfo *v)
{
    int f, r;
    curVariant = v;
    NullFrontInit();
    /* SetPieces only fills the new variant's own squares, so a switch from a bigger board used to
     * leave its outer files and ranks lying in Squares[][]. Nothing generates moves out there,
     * but a position written out and read back then compared unequal to itself. Start clean. */
    memset(Squares, 0, sizeof Squares);
    for (f = 0; f < SZX; f++) for (r = 0; r < SZY; r++) Grafix[f][r] = -1;
    strcpy(Direct, (char *)dataDir());
    strcpy(Choice, (char *)v->choice);
    strcpy(Grade, "Weak");
    engineDefaults();
    Loading = 0; Reload = 1;
    GameOver = 0;
    SetDifficulty();
    SetPieces();                /* loads Data/<Choice>.dat, sets up the board */
    engineDefaults();
    buildDropLetters();         /* unique drop labels for this variant's hand pieces */
    learnCodes();               /* and the GUI's letters for the pieces on the board */
    gameActive = 1;
    buildCache();               /* ready to accept the first move (Black to move) */
}

/* ---- engine move ---- */

/* An igui -- capture in place -- is filed as an ordinary from-to whose End is the VICTIM's square,
 * with no intermediate, so fmtMove (which keys the two-leg form on ExtraCapture[k].File) writes it
 * as a plain move. The GUI then walks the piece onto the victim's square while the engine leaves it
 * at home, and the two boards never match again -- silently, since neither side sees an error.
 * ShogiVar carries the distinction in Legal[][] (code 2 -> DoubleMove, backend.c:2889) and clears
 * the Ligui flag inside NextTurn2 (backend.c:3931) before we get control back, so the only witness
 * left by the time we report is the board itself: the mover is still on its from-square and the
 * victim is gone. Re-write those in the two-leg form the GUI already applies correctly for lion
 * moves -- "<from><victim>,<victim><from>" clears the victim and returns the piece home. */
static void rewriteIgui(char *mv, const INT before[SZX][SZY])
{
    char s[28], b1[8], b2[8];
    int i = 0, ff, fr, tf, tr;
    if (strchr(mv, ',')) return;                  /* already multi-leg */
    normalize(mv, s);
    if (!parseSquare(s, &i, &ff, &fr)) return;
    if (!parseSquare(s, &i, &tf, &tr)) return;
    if (s[i] != '\0') return;                     /* a promotion suffix: not an igui */
    if (!onBoard(ff, fr) || !onBoard(tf, tr)) return;
    if (ff == tf && fr == tr) return;
    if (Squares[ff][fr] == 0) return;             /* the mover left: an ordinary move */
    if (Squares[ff][fr] != before[ff][fr]) return;
    if (before[tf][tr] == 0 || Squares[tf][tr] != 0) return;  /* nothing was taken in place */
    b1[fmtSquare(ff, fr, b1)] = '\0';                         /* fmtSquare returns a length only */
    b2[fmtSquare(tf, tr, b2)] = '\0';
    sprintf(mv, "%s%s,%s%s", b1, b2, b2, b1);
}

static void engineMove(void)
{
    char mv[28];
    char searched[8] = "";      /* the side whose move this is, for the thinking line's score */
    clock_t started = clock();
    static INT beforeMove[SZX][SZY];
    if (!gameActive) return;
    if (GameOver) {
        /* The game is already over on entry: the opponent's last move (or pass) checkmated us
         * (or captured our King in Tenjiku/Maka/Tai), and Turn was left on the losing side --
         * us -- by NextTurn2 or, for a King capture, by settleGameEndingCapture. We never
         * reached the search, so the result was never
         * announced. Announce it now, or the GUI waits forever for a move. (When the engine's
         * OWN move ends the game it is announced at the bottom of this function and gameActive
         * is cleared, so a GameOver seen here is always opponent-inflicted.) */
        printf(!strcmp(Turn, "Black") ? "0-1 {Black is mated}\n" : "1-0 {White is mated}\n");
        fflush(stdout);
        gameActive = 0;
        return;
    }
    if (!enginePlays[0] || strcmp(enginePlays, Turn)) return;   /* not our turn */

    buildCache();
    if (cacheN == 0) {          /* no legal move: we are mated / stalemated ... */
        int graf = GameOver ? -1 : passPiece();
        if (graf >= 0 && TurnCount < HISTORY_MAX - 1 && applyPass(graf)) {   /* ... unless we can still pass */
            printf("move @@@@\n");
            fflush(stdout);
            return;
        }
        printf(!strcmp(Turn, "Black") ? "0-1 {No moves: %s loses}\n" : "1-0 {No moves: %s loses}\n", Turn);
        fflush(stdout);
        gameActive = 0;
        return;
    }
    {   /* the engine can win by capturing the King too, and that move skips NextTurn2 */
        char wasTurn[8]; int wasOver = GameOver;
        strcpy(wasTurn, Turn);
        strcpy(searched, Turn);
        started = clock();
        memcpy(beforeMove, Squares, sizeof beforeMove);   /* witness for rewriteIgui */
        CompMain();             /* generate + search + play the best move + flip turn */
        settleGameEndingCapture(wasTurn, wasOver);
    }

    if (BestMove >= 1) {
        /* Emit the string buildCache() formatted BEFORE the search. CompMain() re-runs
         * GenCompMoves() on the same pre-move position (so cache[BestMove] and the played
         * CompLegal[BestMove] are the same move), but its ConsiderMove() zeroes ExtraCapture[]
         * as it walks (backend.c:1813). Re-formatting now would therefore drop a lion move's
         * intermediate leg; the cached string still has it. */
        if (BestMove <= cacheN) strcpy(mv, cache[BestMove]); else fmtMove(BestMove, mv);
        rewriteIgui(mv, beforeMove);
        /* applyIndex checks that a user move really stood before reporting success; this path never
         * did - it announced cache[BestMove] on the strength of BestMove >= 1 alone. If the chosen
         * move ever fails to take, the GUI applies a move the engine did not and the two boards
         * part company silently, which is exactly what stale AreaOK marks used to cause. The board
         * is the witness: nothing changed means nothing was played. NextTurn2 handed the turn over
         * regardless, so what actually happened is a pass - which is also precisely what a lion's
         * jitto is. Say that, rather than name a move that was never made. */
        if (!GameOver && memcmp(beforeMove, Squares, sizeof beforeMove) == 0) strcpy(mv, "@@@@");
        sendThinking(searched, mv, started);    /* the score first: a GUI reads it, then the move */
        emitMove(mv);
    }
    if (GameOver) {
        /* Turn is on the side that just lost: flipped by NextTurn2, or by
         * settleGameEndingCapture when the win was a King capture */
        printf(!strcmp(Turn, "Black") ? "0-1 {Black is mated}\n" : "1-0 {White is mated}\n");
        fflush(stdout);
        gameActive = 0;
    }
}

/* ---- positions: setboard, in the GUI's own FEN spelling --------------------------------
 *
 * CECP hands a position over as a FEN, and a FEN spells its pieces with LETTERS -- the GUI's
 * letters, not ours. QBoard writes a Chu Shogi Blind Tiger "T", a Kylin "O", a promoted Kylin
 * "+O", and hangs marks off a letter where a board holds more pieces than the alphabet ("c!",
 * "s'", "v'"). Nothing in the protocol negotiates them: XBoard would learn ours from a
 * pieceToCharTable, QBoard simply writes its own. So the engine has to know the GUI's spelling
 * of every piece of every variant.
 *
 * PIECE_CODES is that, generated from QBoard's own writing side (Board::GetStringCode and the
 * per-board overrides) by tools/gen_codes.py, which pairs each piece by NAME -- the two programs
 * name the same pieces differently here and there ("Blind Tiger" is its "Tiger", our "Free King"
 * its "Queen"), and the generator carries that list. Matching by name rather than by opening
 * square is deliberate: the two do not always set a variant up the same way (QBoard's Maka Dai
 * Dai has a Chinese Cock and a Coiled Serpent where ShogiVar has an Old Monkey and a Reclining
 * Dragon), so a square pairing would quietly mis-spell those boards. The generator does both and
 * prints every disagreement.
 *
 * Promoted pieces are not in the table: QBoard writes them "+<base code>", so Pieces[].Promotes
 * gives them for free. A code the table does not have is an error, never a guess -- a refused
 * setboard is recoverable, a board that silently differs from the GUI's is not.
 */

#define CODE_MAX 6

typedef struct { const char *choice, *sname, *code; } PieceCode;

/* GENERATED by tools/gen_codes.py from QBoard's Board::GetStringCode -- do not hand-edit.
 * One row per piece of each variant: the ShogiVar sname, and the letter QBoard writes it with. */
static const PieceCode PIECE_CODES[] = {
    { "Shogi", "K", "K" },                 /* King */
    { "Shogi", "P", "P" },                 /* Pawn */
    { "Shogi", "L", "L" },                 /* Lance */
    { "Shogi", "N", "N" },                 /* Knight */
    { "Shogi", "S", "S" },                 /* Silver */
    { "Shogi", "G", "G" },                 /* Gold */
    { "Shogi", "B", "B" },                 /* Bishop */
    { "Shogi", "R", "R" },                 /* Rook */
    { "Micro", "K", "K" },                 /* King */
    { "Micro", "P", "P" },                 /* Pawn */
    { "Micro", "L", "L" },                 /* Lance */
    { "Micro", "N", "N" },                 /* Knight */
    { "Micro", "S", "S" },                 /* Silver */
    { "Micro", "G", "G" },                 /* Gold */
    { "Micro", "B", "B" },                 /* Bishop */
    { "Micro", "R", "R" },                 /* Rook */
    { "Mini", "K", "K" },                  /* King */
    { "Mini", "P", "P" },                  /* Pawn */
    { "Mini", "S", "S" },                  /* Silver */
    { "Mini", "G", "G" },                  /* Gold */
    { "Mini", "B", "B" },                  /* Bishop */
    { "Mini", "R", "R" },                  /* Rook */
    { "Judkin", "K", "K" },                /* King */
    { "Judkin", "P", "P" },                /* Pawn */
    { "Judkin", "S", "S" },                /* Silver */
    { "Judkin", "G", "G" },                /* Gold */
    { "Judkin", "B", "B" },                /* Bishop */
    { "Judkin", "R", "R" },                /* Rook */
    { "Judkin", "N", "N" },                /* Knight */
    { "Whale", "W", "W" },                 /* White Whale */
    { "Whale", "P", "P" },                 /* Porpoise */
    { "Whale", "G", "G" },                 /* Grey Whale */
    { "Whale", "N", "N" },                 /* Narwhal */
    { "Whale", "B", "B" },                 /* Blue Whale */
    { "Whale", "H", "H" },                 /* Humpback Whale */
    { "Whale", "D", "D" },                 /* Dolphin */
    { "Whale", "K", "K" },                 /* Killer Whale */
    { "Tori", "Ph", "K" },                 /* Phoenix */
    { "Tori", "Cr", "C" },                 /* Crane */
    { "Tori", "Pt", "P" },                 /* Pheasant */
    { "Tori", "LQ", "L" },                 /* Left Quail */
    { "Tori", "RQ", "R" },                 /* Right Quail */
    { "Tori", "Fa", "F" },                 /* Falcon */
    { "Tori", "Sw", "S" },                 /* Swallow */
    { "Yari", "K", "K" },                  /* King */
    { "Yari", "P", "P" },                  /* Pawn */
    { "Yari", "YN", "N" },                 /* Yari Knight */
    { "Yari", "YB", "B" },                 /* Yari Bishop */
    { "Yari", "YR", "Y" },                 /* Yari Rook */
    { "HShogi", "K", "K" },                /* King */
    { "HShogi", "P", "P" },                /* Pawn */
    { "HShogi", "L", "L" },                /* Lance */
    { "HShogi", "N", "N" },                /* Knight */
    { "HShogi", "S", "S" },                /* Silver General */
    { "HShogi", "G", "G" },                /* Gold General */
    { "HShogi", "B", "B" },                /* Bishop */
    { "HShogi", "R", "R" },                /* Rook */
    { "HShogi", "DE", "E" },               /* Drunk Elephant */
    { "HShogi", "CP", "P`" },              /* Crown Prince */
    { "Sho", "K", "K" },                   /* King */
    { "Sho", "P", "P" },                   /* Pawn */
    { "Sho", "L", "L" },                   /* Lance */
    { "Sho", "N", "N" },                   /* Knight */
    { "Sho", "S", "S" },                   /* Silver General */
    { "Sho", "G", "G" },                   /* Gold General */
    { "Sho", "B", "B" },                   /* Bishop */
    { "Sho", "R", "R" },                   /* Rook */
    { "Sho", "DE", "E" },                  /* Drunk Elephant */
    { "Sho", "CP", "P`" },                 /* Crown Prince */
    { "Wa", "CK", "K" },                   /* Crane-King */
    { "Wa", "CE", "E" },                   /* Cloud-Eagle */
    { "Wa", "FFa", "F" },                  /* Flying Falcon */
    { "Wa", "BDg", "D" },                  /* Blind Dog */
    { "Wa", "CM", "M" },                   /* Climbing Monkey */
    { "Wa", "FC", "C" },                   /* Flying Cock */
    { "Wa", "FGs", "G" },                  /* Flying Goose */
    { "Wa", "LH", "H" },                   /* Liberated Horse */
    { "Wa", "OC", "O" },                   /* Ox Cart */
    { "Wa", "RR", "R" },                   /* Running Rabbit */
    { "Wa", "SP", "P" },                   /* Sparrow Pawn */
    { "Wa", "SC", "U" },                   /* Strutting Crow */
    { "Wa", "SW", "S" },                   /* Swallow's Wings */
    { "Wa", "SO", "L" },                   /* Swooping Owl */
    { "Wa", "TFo", "X" },                  /* Treacherous Fox */
    { "Wa", "VSt", "V" },                  /* Violent Stag */
    { "Wa", "VW", "W" },                   /* Violent Wolf */
    { "Heian", "K", "K" },                 /* King */
    { "Heian", "P", "P" },                 /* Pawn */
    { "Heian", "L", "L" },                 /* Lance */
    { "Heian", "N", "N" },                 /* Knight */
    { "Heian", "S", "S" },                 /* Silver General */
    { "Heian", "G", "G" },                 /* Gold General */
    { "Heian", "C", "W" },                 /* Copper General */
    { "Heian", "FT", "F" },                /* Fierce Tiger */
    { "Heian", "FD", "B" },                /* Flying Dragon */
    { "Heian", "GB", "I" },                /* Go-Between */
    { "Heian", "FC", "A" },                /* Free Chariot */
    { "Heian", "SM", "M" },                /* Side Mover */
    { "Heian", "I", "C" },                 /* Iron General */
    { "Chu", "K", "K" },                   /* King */
    { "Chu", "P", "P" },                   /* Pawn */
    { "Chu", "L", "L" },                   /* Lance */
    { "Chu", "S", "S" },                   /* Silver General */
    { "Chu", "G", "G" },                   /* Gold General */
    { "Chu", "C", "C" },                   /* Copper General */
    { "Chu", "B", "B" },                   /* Bishop */
    { "Chu", "R", "R" },                   /* Rook */
    { "Chu", "BT", "T" },                  /* Blind Tiger */
    { "Chu", "DH", "H" },                  /* Dragon Horse */
    { "Chu", "DK", "D" },                  /* Dragon King */
    { "Chu", "DE", "E" },                  /* Drunk Elephant */
    { "Chu", "FL", "F" },                  /* Ferocious Leopard */
    { "Chu", "FK", "Q" },                  /* Free King */
    { "Chu", "GB", "I" },                  /* Go-Between */
    { "Chu", "Ky", "O" },                  /* Kylin */
    { "Chu", "Ph", "X" },                  /* Phoenix */
    { "Chu", "Ln", "N" },                  /* Lion */
    { "Chu", "RC", "A" },                  /* Reverse Chariot */
    { "Chu", "SM", "M" },                  /* Side Mover */
    { "Chu", "VM", "V" },                  /* Vertical Mover */
    { "Dai", "K", "K" },                   /* King */
    { "Dai", "P", "P" },                   /* Pawn */
    { "Dai", "L", "L" },                   /* Lance */
    { "Dai", "S", "S" },                   /* Silver General */
    { "Dai", "G", "G" },                   /* Gold General */
    { "Dai", "C", "C" },                   /* Copper General */
    { "Dai", "B", "B" },                   /* Bishop */
    { "Dai", "R", "R" },                   /* Rook */
    { "Dai", "BT", "T" },                  /* Blind Tiger */
    { "Dai", "DH", "H" },                  /* Dragon Horse */
    { "Dai", "DK", "D" },                  /* Dragon King */
    { "Dai", "DE", "E" },                  /* Drunk Elephant */
    { "Dai", "FL", "F" },                  /* Ferocious Leopard */
    { "Dai", "FK", "Q" },                  /* Free King */
    { "Dai", "GB", "I" },                  /* Go-Between */
    { "Dai", "Ky", "O" },                  /* Kylin */
    { "Dai", "Ph", "X" },                  /* Phoenix */
    { "Dai", "Ln", "N" },                  /* Lion */
    { "Dai", "RC", "A" },                  /* Reverse Chariot */
    { "Dai", "SM", "M" },                  /* Side Mover */
    { "Dai", "VM", "V" },                  /* Vertical Mover */
    { "Dai", "AB", "A'" },                 /* Angry Boar */
    { "Dai", "CSw", "Z" },                 /* Cat Sword */
    { "Dai", "EW", "W" },                  /* Evil Wolf */
    { "Dai", "FD", "F'" },                 /* Flying Dragon */
    { "Dai", "I", "J" },                   /* Iron General */
    { "Dai", "St", "U" },                  /* Stone General */
    { "Dai", "VO", "V'" },                 /* Violent Ox */
    { "Dai", "N", "Y" },                   /* Knight */
    { "Tenjiku", "K", "K" },               /* King */
    { "Tenjiku", "P", "P" },               /* Pawn */
    { "Tenjiku", "L", "L" },               /* Lance */
    { "Tenjiku", "S", "S" },               /* Silver General */
    { "Tenjiku", "G", "G" },               /* Gold General */
    { "Tenjiku", "C", "C" },               /* Copper General */
    { "Tenjiku", "B", "B" },               /* Bishop */
    { "Tenjiku", "R", "R" },               /* Rook */
    { "Tenjiku", "BT", "T" },              /* Blind Tiger */
    { "Tenjiku", "DH", "H" },              /* Dragon Horse */
    { "Tenjiku", "DK", "D" },              /* Dragon King */
    { "Tenjiku", "DE", "E" },              /* Drunk Elephant */
    { "Tenjiku", "FL", "F" },              /* Ferocious Leopard */
    { "Tenjiku", "FK", "Q" },              /* Free King */
    { "Tenjiku", "N", "Y" },               /* Knight */
    { "Tenjiku", "Ky", "O" },              /* Kylin */
    { "Tenjiku", "Ph", "X" },              /* Phoenix */
    { "Tenjiku", "Ln", "N" },              /* Lion */
    { "Tenjiku", "RC", "A" },              /* Reverse Chariot */
    { "Tenjiku", "SM", "M" },              /* Side Mover */
    { "Tenjiku", "VM", "V" },              /* Vertical Mover */
    { "Tenjiku", "CP", "P`" },             /* Crown Prince */
    { "Tenjiku", "FO", "O`" },             /* Flying Ox */
    { "Tenjiku", "HF", "F!" },             /* Horned Falcon */
    { "Tenjiku", "SE", "E!" },             /* Soaring Eagle */
    { "Tenjiku", "W", "W`" },              /* Whale */
    { "Tenjiku", "WH", "H`" },             /* White Horse */
    { "Tenjiku", "Dg", "D'" },             /* Dog */
    { "Tenjiku", "FEg", "Q'" },            /* Free Eagle */
    { "Tenjiku", "SSo", "S'" },            /* Side Soldier */
    { "Tenjiku", "BGn", "B!" },            /* Bishop General */
    { "Tenjiku", "RGn", "R!" },            /* Rook General */
    { "Tenjiku", "LHk", "H!" },            /* Lion Hawk */
    { "Tenjiku", "I", "J" },               /* Iron General */
    { "Tenjiku", "VSo", "V'" },            /* Vertical Soldier */
    { "Tenjiku", "ChS", "C!" },            /* Chariot Soldier */
    { "Tenjiku", "WBf", "W!" },            /* Water Buffalo */
    { "Tenjiku", "FiD", "D!" },            /* Fire Demon */
    { "Tenjiku", "VGn", "V!" },            /* Vice General */
    { "Tenjiku", "GGn", "Q!" },            /* Great General */
    { "DaiDai", "K", "K" },                /* King */
    { "DaiDai", "P", "P" },                /* Pawn */
    { "DaiDai", "L", "L" },                /* Lance */
    { "DaiDai", "S", "S" },                /* Silver General */
    { "DaiDai", "G", "G" },                /* Gold General */
    { "DaiDai", "C", "C" },                /* Copper General */
    { "DaiDai", "B", "B" },                /* Bishop */
    { "DaiDai", "R", "R" },                /* Rook */
    { "DaiDai", "AB", "A'" },              /* Angry Boar */
    { "DaiDai", "DH", "H" },               /* Dragon Horse */
    { "DaiDai", "DK", "D" },               /* Dragon King */
    { "DaiDai", "BM", "C~" },              /* Blind Monkey */
    { "DaiDai", "FL", "F" },               /* Ferocious Leopard */
    { "DaiDai", "FK", "Q" },               /* Free King */
    { "DaiDai", "BD", "K~" },              /* Blue Dragon */
    { "DaiDai", "Ky", "O" },               /* Kylin */
    { "DaiDai", "Ph", "X" },               /* Phoenix */
    { "DaiDai", "Ln", "N" },               /* Lion */
    { "DaiDai", "RC", "A" },               /* Reverse Chariot */
    { "DaiDai", "SM", "M" },               /* Side Mover */
    { "DaiDai", "VM", "V" },               /* Vertical Mover */
    { "DaiDai", "WB", "B'" },              /* Western Barbarian */
    { "DaiDai", "CSw", "Z" },              /* Cat Sword */
    { "DaiDai", "D", "D~" },               /* Dove */
    { "DaiDai", "EB", "C'" },              /* Eastern Barbarian */
    { "DaiDai", "EBa", "E~" },             /* Enchanted Badger */
    { "DaiDai", "EF", "F~" },              /* Enchanted Fox */
    { "DaiDai", "EW", "W" },               /* Evil Wolf */
    { "DaiDai", "FCh", "G~" },             /* Side Chariot */
    { "DaiDai", "FD", "F'" },              /* Flying Dragon */
    { "DaiDai", "FH", "A~" },              /* Flying Horse */
    { "DaiDai", "FEl", "N'" },             /* Fragrant Elephant */
    { "DaiDai", "FDe", "U'" },             /* Free Demon */
    { "DaiDai", "FTp", "P'" },             /* Free Tapir */
    { "DaiDai", "GBd", "P~" },             /* Golden Bird */
    { "DaiDai", "GD", "Q~" },              /* Great Dragon */
    { "DaiDai", "HM", "Y!" },              /* Hook Mover */
    { "DaiDai", "HD", "M~" },              /* Howling Dog */
    { "DaiDai", "I", "J" },                /* Iron General */
    { "DaiDai", "LCh", "L'" },             /* Left Chariot */
    { "DaiDai", "LG", "L~" },              /* Left General */
    { "DaiDai", "LD", "N!" },              /* Lion Dog */
    { "DaiDai", "LGn", "J'" },             /* Long-Nosed Goblin */
    { "DaiDai", "NK", "B~" },              /* Neighbouring King */
    { "DaiDai", "NB", "H'" },              /* Northern Barbarian */
    { "DaiDai", "OK", "K'" },              /* Old Kite Hawk */
    { "DaiDai", "OR", "O!" },              /* Old Rat */
    { "DaiDai", "PS", "M'" },              /* Poisonous Snake */
    { "DaiDai", "PSt", "I~" },             /* Prancing Stag */
    { "DaiDai", "RCh", "R'" },             /* Right Chariot */
    { "DaiDai", "RG", "R~" },              /* Right General */
    { "DaiDai", "RB", "X'" },              /* Rushing Bird */
    { "DaiDai", "ST", "O~" },              /* Savage Tiger */
    { "DaiDai", "SD", "T!" },              /* She-Devil */
    { "DaiDai", "SB", "G'" },              /* Southern Barbarian */
    { "DaiDai", "SMo", "H~" },             /* Square Mover */
    { "DaiDai", "SBr", "Y'" },             /* Standard Bearer */
    { "DaiDai", "St", "U" },               /* Stone General */
    { "DaiDai", "VBe", "N~" },             /* Violent Bear */
    { "DaiDai", "VO", "V'" },              /* Violent Ox */
    { "DaiDai", "WBf", "W!" },             /* Water Buffalo */
    { "DaiDai", "WE", "O'" },              /* White Elephant */
    { "DaiDai", "WT", "J~" },              /* White Tiger */
    { "DaiDai", "Wo", "W'" },              /* Wood General */
    { "Maka", "K", "K" },                  /* King */
    { "Maka", "P", "P" },                  /* Pawn */
    { "Maka", "L", "L" },                  /* Lance */
    { "Maka", "S", "S" },                  /* Silver General */
    { "Maka", "G", "G" },                  /* Gold General */
    { "Maka", "C", "C" },                  /* Copper General */
    { "Maka", "B", "B" },                  /* Bishop */
    { "Maka", "R", "R" },                  /* Rook */
    { "Maka", "AB", "A'" },                /* Angry Boar */
    { "Maka", "DH", "H" },                 /* Dragon Horse */
    { "Maka", "DK", "D" },                 /* Dragon King */
    { "Maka", "BB", "L!" },                /* Blind Bear */
    { "Maka", "FL", "F" },                 /* Ferocious Leopard */
    { "Maka", "FK", "Q" },                 /* Free King */
    { "Maka", "BT", "T" },                 /* Blind Tiger */
    { "Maka", "Ky", "O" },                 /* Kylin */
    { "Maka", "Ph", "X" },                 /* Phoenix */
    { "Maka", "Ln", "N" },                 /* Lion */
    { "Maka", "RC", "A" },                 /* Reverse Chariot */
    { "Maka", "SM", "M" },                 /* Side Mover */
    { "Maka", "VM", "V" },                 /* Vertical Mover */
    { "Maka", "BDe", "S!" },               /* Buddhist Devil */
    { "Maka", "CSw", "Z" },                /* Cat Sword */
    { "Maka", "Ca", "X!" },                /* Capricorn */
    { "Maka", "CC", "K!" },                /* Chinese Cock */
    { "Maka", "CS", "I!" },                /* Coiled Serpent */
    { "Maka", "DSp", "G!" },               /* Dark Spirit */
    { "Maka", "EW", "W" },                 /* Evil Wolf */
    { "Maka", "DV", "A!" },                /* Deva */
    { "Maka", "FD", "F'" },                /* Flying Dragon */
    { "Maka", "Do", "U!" },                /* Donkey */
    { "Maka", "DE", "E" },                 /* Drunk Elephant */
    { "Maka", "Ea", "E'" },                /* Earth General */
    { "Maka", "GB", "I" },                 /* Go-Between */
    { "Maka", "GG", "R!" },                /* Guardian of the Gods */
    { "Maka", "N", "Y" },                  /* Knight */
    { "Maka", "HM", "Y!" },                /* Hook Mover */
    { "Maka", "OM", "M!" },                /* Old Monkey */
    { "Maka", "I", "J" },                  /* Iron General */
    { "Maka", "LCh", "L'" },               /* Left Chariot */
    { "Maka", "RD", "J!" },                /* Reclining Dragon */
    { "Maka", "LD", "N!" },                /* Lion Dog */
    { "Maka", "SF", "Z!" },                /* Side Flyer */
    { "Maka", "T", "T'" },                 /* Tile General */
    { "Maka", "Wr", "P!" },                /* Wrestler */
    { "Maka", "RCh", "R'" },               /* Right Chariot */
    { "Maka", "SD", "T!" },                /* She-Devil */
    { "Maka", "St", "U" },                 /* Stone General */
    { "Maka", "VO", "V'" },                /* Violent Ox */
    { "Maka", "OR", "O!" },                /* Old Rat */
    { "Maka", "E", "E`" },                 /* Emperor */
    { "Maka", "GBd", "P~" },               /* Golden Bird */
    { "Maka", "GD", "Q~" },                /* Great Dragon */
    { "Maka", "Pr", "P`" },                /* Prince */
    { "Tai", "E", "E`" },                  /* Emperor */
    { "Tai", "P", "P" },                   /* Pawn */
    { "Tai", "L", "L" },                   /* Lance */
    { "Tai", "S", "S" },                   /* Silver General */
    { "Tai", "G", "G" },                   /* Gold General */
    { "Tai", "C", "C" },                   /* Copper General */
    { "Tai", "B", "B" },                   /* Bishop */
    { "Tai", "R", "R" },                   /* Rook */
    { "Tai", "AB", "A'" },                 /* Angry Boar */
    { "Tai", "DH", "H" },                  /* Dragon Horse */
    { "Tai", "DK", "D" },                  /* Dragon King */
    { "Tai", "BB", "L!" },                 /* Blind Bear */
    { "Tai", "FL", "F" },                  /* Ferocious Leopard */
    { "Tai", "FK", "Q" },                  /* Free King */
    { "Tai", "BT", "T" },                  /* Blind Tiger */
    { "Tai", "Ky", "O" },                  /* Kylin */
    { "Tai", "Ph", "X" },                  /* Phoenix */
    { "Tai", "Ln", "N" },                  /* Lion */
    { "Tai", "RC", "A" },                  /* Reverse Chariot */
    { "Tai", "SM", "M" },                  /* Side Mover */
    { "Tai", "VM", "V" },                  /* Vertical Mover */
    { "Tai", "BDe", "S!" },                /* Buddhist Devil */
    { "Tai", "CSw", "Z" },                 /* Cat Sword */
    { "Tai", "Ca", "X!" },                 /* Capricorn */
    { "Tai", "CC", "K!" },                 /* Chinese Cock */
    { "Tai", "CS", "I!" },                 /* Coiled Serpent */
    { "Tai", "DSp", "G!" },                /* Dark Spirit */
    { "Tai", "EW", "W" },                  /* Evil Wolf */
    { "Tai", "DV", "A!" },                 /* Deva */
    { "Tai", "FD", "F'" },                 /* Flying Dragon */
    { "Tai", "Do", "U!" },                 /* Donkey */
    { "Tai", "DE", "E" },                  /* Drunk Elephant */
    { "Tai", "Ea", "E'" },                 /* Earth General */
    { "Tai", "GB", "I" },                  /* Go-Between */
    { "Tai", "GG", "R!" },                 /* Guardian of the Gods */
    { "Tai", "N", "Y" },                   /* Knight */
    { "Tai", "HM", "Y!" },                 /* Hook Mover */
    { "Tai", "OM", "M!" },                 /* Old Monkey */
    { "Tai", "I", "J" },                   /* Iron General */
    { "Tai", "LCh", "L'" },                /* Left Chariot */
    { "Tai", "RD", "J!" },                 /* Reclining Dragon */
    { "Tai", "LD", "N!" },                 /* Lion Dog */
    { "Tai", "BD", "K~" },                 /* Blue Dragon */
    { "Tai", "T", "T'" },                  /* Tile General */
    { "Tai", "Wr", "P!" },                 /* Wrestler */
    { "Tai", "RCh", "R'" },                /* Right Chariot */
    { "Tai", "SD", "T!" },                 /* She-Devil */
    { "Tai", "St", "U" },                  /* Stone General */
    { "Tai", "VO", "V'" },                 /* Violent Ox */
    { "Tai", "OR", "O!" },                 /* Old Rat */
    { "Tai", "BM", "C~" },                 /* Blind Monkey */
    { "Tai", "CP", "P`" },                 /* Crown Prince */
    { "Tai", "D", "D~" },                  /* Dove */
    { "Tai", "EB", "C'" },                 /* Eastern Barbarian */
    { "Tai", "EBa", "E~" },                /* Enchanted Badger */
    { "Tai", "FH", "A~" },                 /* Flying Horse */
    { "Tai", "FDe", "U'" },                /* Free Demon */
    { "Tai", "FTp", "P'" },                /* Free Tapir */
    { "Tai", "GBd", "P~" },                /* Golden Bird */
    { "Tai", "GD", "Q~" },                 /* Great Dragon */
    { "Tai", "HD", "M~" },                 /* Howling Dog */
    { "Tai", "LG", "L~" },                 /* Left General */
    { "Tai", "RG", "R~" },                 /* Right General */
    { "Tai", "LGn", "J'" },                /* Long-Nosed Goblin */
    { "Tai", "NK", "B~" },                 /* Neighbouring King */
    { "Tai", "NB", "H'" },                 /* Northern Barbarian */
    { "Tai", "OK", "K'" },                 /* Old Kite Hawk */
    { "Tai", "RB", "X'" },                 /* Rushing Bird */
    { "Tai", "SB", "G'" },                 /* Southern Barbarian */
    { "Tai", "SBr", "Y'" },                /* Standard Bearer */
    { "Tai", "WBf", "W!" },                /* Water Buffalo */
    { "Tai", "WB", "B'" },                 /* Western Barbarian */
    { "Tai", "W", "W`" },                  /* Whale */
    { "Tai", "WE", "O'" },                 /* White Elephant */
    { "Tai", "WH", "H`" },                 /* White Horse */
    { "Tai", "WT", "J~" },                 /* White Tiger */
    { "Tai", "Wo", "W'" },                 /* Wood General */
    { "Tai", "FE", "Y~" },                 /* Fierce Eagle */
    { "Tai", "FO", "O`" },                 /* Flying Ox */
    { "Tai", "GDe", "S~" },                /* Golden Deer */
    { "Tai", "HF", "F!" },                 /* Horned Falcon */
    { "Tai", "PC", "X~" },                 /* Peacock */
    { "Tai", "PS", "M'" },                 /* Poisonous Snake */
    { "Tai", "PSt", "I~" },                /* Prancing Stag */
    { "Tai", "RS", "Z'" },                 /* Ramshead Soldier */
    { "Tai", "SDr", "Z~" },                /* Side Dragon */
    { "Tai", "SCh", "G~" },                /* Sideways Chariot */
    { "Tai", "SDe", "T~" },                /* Silver Demon */
    { "Tai", "SE", "E!" },                 /* Soaring Eagle */
    { "Tai", "So", "W~" },                 /* Soldier */
    { "Tai", "TS", "V~" },                 /* Turtle-Snake */
    { "Tai", "VS", "U~" },                 /* Vermillion Sparrow */
    { "Tai", "VBe", "N~" },                /* Violent Bear */
    { "Tai", "FEl", "N'" },                /* Fragrant Elephant */
    { "Tai", "SMo", "H~" },                /* Square Mover */
};

typedef struct { char code[CODE_MAX]; int upper; } FenCell;   /* code[0] == 0: empty square */

static char codeOf[NPIECES][CODE_MAX];   /* piece type -> the GUI's code for it */
static struct { char code[CODE_MAX]; int piece; } codeMap[2 * NPIECES];
static int  codeMapN;
static int  codeUpperSign;               /* ShogiVar sign of a piece the GUI writes UPPER case */
static char codeErr[160];                /* why the pairing failed, or "" */
static FenCell fenGrid[SZX][SZY];

/* Read one piece code at s[*i]: an optional '+' (promoted), a letter, then any marks the GUI
 * hangs off it. Stored upper case -- the case only says which side -- and reported in *upper. */
static int scanCode(const char *s, int *i, char *out, int *upper)
{
    int n = 0;
    if (s[*i] == '+') out[n++] = s[(*i)++];
    if (!isalpha((unsigned char)s[*i])) return 0;
    *upper = isupper((unsigned char)s[*i]) != 0;
    out[n++] = (char)toupper((unsigned char)s[*i]);
    (*i)++;
    while (s[*i] && strchr("!'`~", s[*i]) && n < CODE_MAX - 1) out[n++] = s[(*i)++];
    out[n] = '\0';
    return 1;
}

/* Parse a FEN's placement field into fenGrid. On success *end (when given) points at the first
 * character after it -- the hand, the side to move, or the end of the string. */
static int parsePlacement(const char *fen, const char **end, char *err, size_t cap)
{
    int i = 0, f = 1, r = 1;
    memset(fenGrid, 0, sizeof fenGrid);
    for (;;) {
        char c = fen[i];
        if (c == '\0' || c == ' ' || c == '[') break;
        if (c == '/') {
            if (f != BoardSizeX + 1) { snprintf(err, cap, "rank %d has %d squares, not %d", r, f - 1, BoardSizeX); return 0; }
            if (++r > BoardSizeY) { snprintf(err, cap, "more ranks than the board's %d", BoardSizeY); return 0; }
            f = 1; i++; continue;
        }
        if (isdigit((unsigned char)c)) {
            int n = 0;
            while (isdigit((unsigned char)fen[i])) n = n * 10 + (fen[i++] - '0');
            if (n <= 0) { snprintf(err, cap, "a run of 0 empty squares on rank %d", r); return 0; }
            f += n;
            if (f > BoardSizeX + 1) { snprintf(err, cap, "rank %d runs past the board's %d files", r, BoardSizeX); return 0; }
            continue;
        }
        {
            char code[CODE_MAX];
            int upper = 0;
            if (!scanCode(fen, &i, code, &upper)) { snprintf(err, cap, "unreadable character '%c'", c); return 0; }
            if (f > BoardSizeX) { snprintf(err, cap, "rank %d runs past the board's %d files", r, BoardSizeX); return 0; }
            strcpy(fenGrid[f][r].code, code);
            fenGrid[f][r].upper = upper;
            f++;
        }
    }
    if (f != BoardSizeX + 1) { snprintf(err, cap, "rank %d has %d squares, not %d", r, f - 1, BoardSizeX); return 0; }
    if (r != BoardSizeY)     { snprintf(err, cap, "%d ranks, not the board's %d", r, BoardSizeY); return 0; }
    if (end) *end = fen + i;
    return 1;
}

static int findCode(const char *code)
{
    int i;
    for (i = 0; i < codeMapN; i++) if (!strcmp(codeMap[i].code, code)) return codeMap[i].piece;
    return 0;
}

static int addCode(const char *code, int piece, char *err, size_t cap)
{
    int was = findCode(code);
    if (was) {
        if (was == piece) return 1;
        snprintf(err, cap, "the GUI writes both %s and %s \"%s\"", Pieces[was].Name, Pieces[piece].Name, code);
        return 0;
    }
    if (codeMapN >= (int)(sizeof codeMap / sizeof codeMap[0])) { snprintf(err, cap, "too many piece letters"); return 0; }
    strcpy(codeMap[codeMapN].code, code);
    codeMap[codeMapN].piece = piece;
    codeMapN++;
    if (!codeOf[piece][0]) strcpy(codeOf[piece], code);
    return 1;
}

/* Build this variant's letter map from PIECE_CODES, then extend it with the promoted forms the
 * GUI writes "+<base>". A piece the table does not cover simply has no letter: a position holding
 * one cannot be set, and setPosition says which piece it was rather than guessing. */
static void learnCodes(void)
{
    int i, n;
    codeMapN = 0; codeUpperSign = 1; codeErr[0] = '\0';
    memset(codeOf, 0, sizeof codeOf);
    for (i = 0; i < (int)(sizeof PIECE_CODES / sizeof PIECE_CODES[0]); i++) {
        int p, chosen = 0;
        if (strcmp(PIECE_CODES[i].choice, Choice)) continue;
        /* Tenjiku (and the other big boards) file some pieces TWICE -- once as themselves, once
         * as what another piece promotes into -- and the two are not interchangeable: they carry
         * different powers, so reading a letter as the wrong twin changes the moves. The letter
         * means the piece that stands on the opening board; its twin is reached through "+base".
         * Both still get the letter for WRITING, so either can be written out. */
        for (p = 1; p < NPIECES; p++) {
            int f, r;
            if (!Pieces[p].Name || !Pieces[p].Name[0]) continue;
            if (strcmp(Pieces[p].sname, PIECE_CODES[i].sname)) continue;
            if (!codeOf[p][0]) strcpy(codeOf[p], PIECE_CODES[i].code);
            if (chosen) continue;
            for (r = 1; r <= BoardSizeY && !chosen; r++)
                for (f = 1; f <= BoardSizeX && !chosen; f++)
                    if (abs(Squares[f][r]) == p) chosen = p;
        }
        if (!chosen)                      /* not on the board: the lowest-numbered of that name */
            for (p = 1; p < NPIECES && !chosen; p++)
                if (Pieces[p].Name && Pieces[p].Name[0] && !strcmp(Pieces[p].sname, PIECE_CODES[i].sname))
                    chosen = p;
        if (chosen) {
            addCode(PIECE_CODES[i].code, chosen, codeErr, sizeof codeErr);
            codeErr[0] = '\0';            /* a second piece of that name is not a fault */
        }
    }
    n = codeMapN;                          /* the promoted forms, which the table does not list */
    for (i = 0; i < n; i++) {
        int q = Pieces[codeMap[i].piece].Promotes;
        char promoted[CODE_MAX];
        if (q <= 0 || q >= NPIECES || codeMap[i].code[0] == '+') continue;
        if (strlen(codeMap[i].code) + 2 > CODE_MAX) continue;
        promoted[0] = '+';
        strcpy(promoted + 1, codeMap[i].code);
        if (!addCode(promoted, q, codeErr, sizeof codeErr)) codeErr[0] = '\0';
    }
    if (!codeMapN) snprintf(codeErr, sizeof codeErr, "no piece letters are on file for %s", Choice);
}

/* The piece the GUI means by a letter in the hand. Those are the drop labels -- the letters it
 * spells a drop with -- so ask the drop table first, then the board letters. */
static int handPiece(char letter)
{
    int i;
    unsigned char c = (unsigned char)toupper((unsigned char)letter);
    if (c < sizeof dropAlias && dropAlias[c]) c = (unsigned char)dropAlias[c];
    for (i = 1; i <= Capture; i++) {
        int p = abs(CapRef[i]);
        if (p > 0 && p < NPIECES && dropLetter[p] == (char)c) return p;
    }
    for (i = 0; i < codeMapN; i++)
        if (codeMap[i].code[0] == (char)c && codeMap[i].code[1] == '\0') return codeMap[i].piece;
    return 0;
}

/* Install a position: "<placement>[<hand>] <side> ...". Nothing is touched until the whole
 * string has been read and every letter in it recognised, so a FEN the engine cannot make
 * sense of leaves the game exactly as it was. */
static int setPosition(const char *fen, char *err, size_t cap)
{
    static INT tmp[SZX][SZY];
    int hand[2 * 30];
    const char *p = NULL;
    int f, r, i, count, sideSign;

    if (!gameActive)  { snprintf(err, cap, "no game is set up"); return 0; }
    if (codeErr[0])   { snprintf(err, cap, "%s", codeErr); return 0; }
    if (!parsePlacement(fen, &p, err, cap)) return 0;

    memset(tmp, 0, sizeof tmp);
    for (r = 1; r <= BoardSizeY; r++)
        for (f = 1; f <= BoardSizeX; f++) {
            int id;
            if (!fenGrid[f][r].code[0]) continue;
            id = findCode(fenGrid[f][r].code);
            if (!id) { snprintf(err, cap, "\"%s\" is not a piece of %s", fenGrid[f][r].code, Choice); return 0; }
            tmp[f][r] = ((fenGrid[f][r].upper ? codeUpperSign : -codeUpperSign) > 0) ? id : -id;
        }

    memset(hand, 0, sizeof hand);
    while (*p == ' ') p++;
    if (*p == '[') {                    /* pieces in hand, upper case for the GUI's near side */
        for (p++; *p && *p != ']'; p++) {
            int piece, idx = 0, blk;
            if (!isalpha((unsigned char)*p)) continue;
            piece = handPiece(*p);
            if (!piece) { snprintf(err, cap, "no piece in hand is written \"%c\"", *p); return 0; }
            for (i = 1; i <= Capture; i++) if (abs(CapRef[i]) == piece) { idx = i; break; }
            if (!idx) { snprintf(err, cap, "%s is not a piece that can be held", Pieces[piece].Name); return 0; }
            blk = ((isupper((unsigned char)*p) ? codeUpperSign : -codeUpperSign) > 0) ? 0 : Capture;
            hand[blk + idx]++;
        }
        if (*p != ']') { snprintf(err, cap, "the hand is never closed with ]"); return 0; }
        p++;
    }
    while (*p == ' ') p++;
    if (tolower((unsigned char)*p) != 'w' && tolower((unsigned char)*p) != 'b') {
        snprintf(err, cap, "no side to move"); return 0;
    }
    sideSign = (tolower((unsigned char)*p) == 'w') ? codeUpperSign : -codeUpperSign;

    /* Nothing can fail from here on. */
    memcpy(Squares, tmp, sizeof Squares);
    /* The backend reaches a square's picture through Grafix[][], and the game loader numbers
     * those in the order it fills the squares (backend.c:5247). Number them the same way: an
     * index it never handed out is a wild subscript the first time that piece moves. (Which
     * picture each one holds is the front end's business, and this one draws nothing.) */
    count = 0;
    for (r = 1; r <= BoardSizeY; r++)
        for (f = 1; f <= BoardSizeX; f++) {
            Grafix[f][r] = -1;
            if (!Squares[f][r]) continue;
            Board.showpic[count].Visible = True;
            Grafix[f][r] = count++;
        }
    for (i = count; i < NSQUARES; i++) Board.showpic[i].Visible = False;

    for (i = 1; i <= Capture * 2; i++) InHand[i] = hand[i];
    strcpy(Turn, sideSign > 0 ? "Black" : "White");

    /* A position arrives without its history: the move list, the clocks and the lion-trade
     * flags all start again from here, and whatever the last game ended in is cleared. */
    TurnCount = 0; MoveCount = 0; EndTurn = 0;
    GameOver = 0; Mate = 0; Taken = 0; Checked = 0; NoPro = 0; Dropped = 0;
    LionPiece = -1; WhiteLion = 0; BlackLion = 0;
    SetKings();                          /* king / prince / emperor bookkeeping from the board */
    buildCache();
    return 1;
}

/* The position as the GUI writes it. The inverse of setPosition: `fen` prints it, and the
 * tests compare it against the GUI's own string to prove the letters we learned are its. */
static void fmtPosition(char *out, size_t cap)
{
    int f, r, i, n = 0, empty;
    out[0] = '\0';
    for (r = 1; r <= BoardSizeY; r++) {
        empty = 0;
        for (f = 1; f <= BoardSizeX; f++) {
            int p = Squares[f][r];
            const char *code = p ? codeOf[abs(p)] : NULL;
            char buf[CODE_MAX + 2];
            if (!p) { empty++; continue; }
            if (empty) { n += snprintf(out + n, cap - n, "%d", empty); empty = 0; }
            if (!code || !code[0]) { n += snprintf(out + n, cap - n, "?"); continue; }
            snprintf(buf, sizeof buf, "%s", code);
            if (((p > 0) ? 1 : -1) != codeUpperSign)            /* the GUI's far side is lower case */
                for (i = 0; buf[i]; i++) buf[i] = (char)tolower((unsigned char)buf[i]);
            n += snprintf(out + n, cap - n, "%s", buf);
        }
        if (empty) n += snprintf(out + n, cap - n, "%d", empty);
        if (r < BoardSizeY) n += snprintf(out + n, cap - n, "/");
    }
    if (Drop == 1) {                      /* pieces in hand, the GUI's near side first */
        n += snprintf(out + n, cap - n, "[");
        for (i = 1; i <= Capture * 2; i++) {
            int p = abs(CapRef[i]), k;
            int sign = (i <= Capture) ? 1 : -1;
            char c = (p > 0 && p < NPIECES) ? dropLetter[p] : '?';
            if (sign != codeUpperSign) c = (char)tolower((unsigned char)c);
            for (k = 0; k < InHand[i]; k++) n += snprintf(out + n, cap - n, "%c", c);
        }
        n += snprintf(out + n, cap - n, "]");
    }
    snprintf(out + n, cap - n, " %c", (!strcmp(Turn, "Black") ? (codeUpperSign > 0 ? 'w' : 'b')
                                                              : (codeUpperSign > 0 ? 'b' : 'w')));
}

/* ---- thinking lines ("post") ----------------------------------------------------------
 *
 * CECP's thinking line is "<depth> <score> <time> <nodes> <pv>", and it is where a GUI reads
 * an engine's opinion of a position: an analysis window that gets a move and no line has a
 * move and no evaluation.
 *
 * The score is NOT ShogiVar's own running tally. That tally (FinalTally/BestScore in
 * LookAhead) is in units of its own, counts king safety as well as material, is only filled
 * in at all when Level > 1, and reads the wrong way round -- the search keeps the LOWEST one.
 * Reporting it would put a number in the GUI that nobody can check, and an inverted score
 * marks every good move as a blunder. What is reported instead is the MATERIAL standing on
 * the board once the engine's move has been played, from the point of view of the side that
 * was to move, using ShogiVar's own piece values with a Pawn worth 100. Pieces in hand count
 * at face value. It is a plain number with a plain meaning, and it moves when material does,
 * which is what the mistake marks in an analysis window are measuring.
 *
 * A move that ends the game is reported as CECP's mate score, +-(100000 + N).
 */

static int postOn = 0;

/* Material in centipawns from `forBlack`'s point of view. ShogiVar values a Pawn at 1 in
 * every variant, so one unit is one hundredth of the scale a GUI expects. */
static long materialCp(int forBlack)
{
    long units = 0;
    int f, r, i, pawn = 0;
    for (r = 1; r <= BoardSizeY; r++)
        for (f = 1; f <= BoardSizeX; f++) {
            int p = Squares[f][r];
            /* Kings are not material. ShogiVar values one at a thousand Pawns (piece 1 in every
             * variant), so counting it would put a bare-king position past CECP's +-100000, the
             * range that means MATE -- the GUI would read a won game as "mate in 1400". */
            if (!p || abs(p) == 1) continue;
            units += (((p > 0) == (forBlack != 0)) ? 1 : -1) * (long)Pieces[abs(p)].Value;
        }
    if (Drop == 1)
        for (i = 1; i <= Capture * 2; i++) {
            int p = abs(CapRef[i]);
            if (p <= 0 || p >= NPIECES || InHand[i] <= 0) continue;
            units += (((i <= Capture) == (forBlack != 0)) ? 1 : -1)
                     * (long)Pieces[p].Value * InHand[i];
        }
    for (i = 1; i < NPIECES; i++)            /* the Pawn is the unit; 1 in every variant */
        if (Pieces[i].Name && !strcmp(Pieces[i].Name, "Pawn")) { pawn = Pieces[i].Value; break; }
    if (pawn <= 0) pawn = 1;
    return units * 100 / pawn;
}

/* What the thinking line reports for the side that has just moved: the material it stands to
 * have, or CECP's mate score when the move ended the game (the loser is the other side, so a
 * game that is over here was won by the mover). */
static long thinkScore(const char *mover)
{
    if (GameOver) return 100000 + 1;
    return materialCp(!strcmp(mover, "Black"));
}

/* One thinking line for the move just played by `mover`, who has since handed the turn over. */
static void sendThinking(const char *mover, const char *pv, clock_t started)
{
    long score;
    int centis = (int)((clock() - started) * 100 / CLOCKS_PER_SEC);
    if (!postOn) return;
    score = thinkScore(mover);
    /* depth is the search level in force; "nodes" is the number of moves it had to choose
     * between, which is what this engine can honestly count */
    printf("%d %ld %d %d %s\n", Level > 0 ? Level : 1, score, centis < 0 ? 0 : centis, cacheN, pv);
    fflush(stdout);
}

/* ---- CECP feature line ---- */

static void sendFeatures(void)
{
    int i, first = 1;
    printf("feature myname=\"ShogiVar 1.55\" ");
    printf("variants=\"");
    for (i = 0; i < NVARIANTS; i++)      /* advertise all 17 variants */
        { printf("%s%s", first ? "" : ",", VARIANTS[i].xname); first = 0; }
    printf("\" ");
    printf("usermove=1 ping=1 setboard=1 sigint=0 sigterm=0 colors=0 draw=0 analyze=0 san=0 debug=1 done=1\n");
    fflush(stdout);
}

/* ---- main protocol loop ---- */

static int startsWith(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }

int main(void)
{
    char line[4096];

    setvbuf(stdout, NULL, _IONBF, 0);   /* unbuffered: GUI must see replies immediately */
    curVariant = &VARIANTS[0];

    while (fgets(line, sizeof line, stdin)) {
        char *nl = strchr(line, '\n'); if (nl) *nl = '\0';
        if (line[0] == '\0') continue;

        if (!strcmp(line, "xboard")) { continue; }
        if (startsWith(line, "protover")) { sendFeatures(); continue; }
        if (startsWith(line, "accepted") || startsWith(line, "rejected")) continue;

        if (!strcmp(line, "new")) {
            forceMode = 0;
            startGame(curVariant);
            strcpy(enginePlays, "White");   /* CECP: after 'new', engine plays 2nd mover */
            continue;
        }
        if (startsWith(line, "variant")) {
            const char *nm = line + 7; while (*nm == ' ') nm++;
            const VariantInfo *v = findVariant(nm);
            if (v) { startGame(v); if (!forceMode) strcpy(enginePlays, "White"); }
            else printf("Error (unknown variant): %s\n", nm);
            continue;
        }
        if (!strcmp(line, "force"))  { forceMode = 1; enginePlays[0] = '\0'; continue; }
        if (!strcmp(line, "go"))     { forceMode = 0; strcpy(enginePlays, Turn); engineMove(); continue; }
        if (!strcmp(line, "playother")) {
            forceMode = 0;
            strcpy(enginePlays, !strcmp(Turn, "Black") ? "White" : "Black");
            continue;
        }
        if (startsWith(line, "ping")) {
            const char *n = line + 4; while (*n == ' ') n++;
            printf("pong %s\n", n); fflush(stdout); continue;
        }
        if (!strcmp(line, "quit")) break;

        if (!strcmp(line, "moves")) {   /* engine debug extension (XBoard never sends it) */
            int k;
            if (!gameActive) { printf("# no game\n"); continue; }
            buildCache();
            printf("# %d legal moves for %s:", cacheN, Turn);
            for (k = 1; k <= cacheN; k++) printf(" %s", cache[k]);
            if (passPiece() >= 0) printf(" @@@@");
            printf("\n");
            continue;
        }

        if (startsWith(line, "setboard")) {
            const char *f = line + 8;
            char err[192];
            while (*f == ' ') f++;
            if (!setPosition(f, err, sizeof err)) printf("Error (%s): setboard %s\n", err, f);
            fflush(stdout);
            continue;
        }

        if (!strcmp(line, "fen")) {    /* engine debug extension (XBoard never sends it) */
            char buf[2048];
            if (!gameActive) { printf("# no game\n"); fflush(stdout); continue; }
            if (codeErr[0]) { printf("# no GUI letters: %s\n", codeErr); fflush(stdout); continue; }
            fmtPosition(buf, sizeof buf);
            printf("# fen %s\n", buf);
            fflush(stdout);
            continue;
        }

        if (!strcmp(line, "squares")) { /* engine debug extension (XBoard never sends it) */
            int f, r, first = 1;
            if (!gameActive) { printf("# no game\n"); fflush(stdout); continue; }
            printf("# squares ");
            for (r = 1; r <= BoardSizeY; r++)
                for (f = 1; f <= BoardSizeX; f++)
                    if (Squares[f][r]) { printf("%s%d", first ? "" : ",", Squares[f][r]); first = 0; }
            printf("\n"); fflush(stdout);
            continue;
        }

        if (!strcmp(line, "pieces")) { /* engine debug extension (XBoard never sends it) */
            int p;
            if (!gameActive) { printf("# no game\n"); fflush(stdout); continue; }
            for (p = 1; p < PieceNum / 2 + 1 && p < NPIECES; p++) {
                if (!Pieces[p].Name || !Pieces[p].Name[0]) continue;
                printf("# piece %d|%s|%s|%d|%s|%d\n", p, Pieces[p].sname, Pieces[p].Name,
                       Pieces[p].Promotes, codeOf[p][0] ? codeOf[p] : "-", Pieces[p].Value);
            }
            fflush(stdout);
            continue;
        }

        if (!strcmp(line, "dump")) {   /* engine debug extension (XBoard never sends it) */
            /* Occupancy as a FEN-style string, top rank first, upper case for the side that moves
             * first - which is Black here and White to a GUI that names the near side White. Only
             * squares and colours, no piece letters, because every GUI spells the pieces its own
             * way; that is still enough to diff two boards and find where they parted. */
            int f, r, empty;
            if (!gameActive) { printf("# no game\n"); fflush(stdout); continue; }
            printf("# dump ");
            for (r = 1; r <= BoardSizeY; r++) {
                empty = 0;
                for (f = 1; f <= BoardSizeX; f++) {
                    int p = Squares[f][r];
                    if (p == 0) { empty++; continue; }
                    if (empty) { printf("%d", empty); empty = 0; }
                    putchar(p > 0 ? 'X' : 'x');
                }
                if (empty) printf("%d", empty);
                if (r < BoardSizeY) putchar('/');
            }
            printf("\n"); fflush(stdout);
            continue;
        }

        if (!strcmp(line, "post"))   { postOn = 1; continue; }
        if (!strcmp(line, "nopost")) { postOn = 0; continue; }

        /* ignorable session/clock/option commands */
        if (startsWith(line, "level") || startsWith(line, "st") || startsWith(line, "sd") ||
            startsWith(line, "time")  || startsWith(line, "otim") || startsWith(line, "result") ||
            startsWith(line, "hard") ||
            startsWith(line, "easy")  || startsWith(line, "random") || startsWith(line, "computer") ||
            startsWith(line, "name")  || startsWith(line, "rating") || startsWith(line, "ics") ||
            startsWith(line, "cores") || startsWith(line, "memory") || startsWith(line, "?"))
            continue;

        {   /* remaining input is treated as a move ("usermove M" or bare "M") */
            const char *mv = line;
            int k;
            if (startsWith(line, "usermove")) { mv = line + 8; while (*mv == ' ') mv++; }
            if (!gameActive) { printf("Error (no game active): %s\n", line); continue; }

            if (isPass(mv)) {           /* the null move: a pass, not a drop */
                int graf = passPiece();
                if (TurnCount >= HISTORY_MAX - 1)
                    printf("Illegal move (the move history is full so a pass cannot be recorded): %s\n", mv);
                else if (graf < 0)
                    printf("Illegal move (%s has no Lion-powered piece to pass with): %s\n", Turn, mv);
                else if (!applyPass(graf))
                    printf("Illegal move (passing would leave your King in check): %s\n", mv);
                else { fflush(stdout); if (!forceMode) engineMove(); continue; }
                fflush(stdout);
                continue;
            }

            buildCache();
            k = matchMove(mv);
            if (k == 0) { explainIllegal(mv); continue; }
            if (!applyIndex(k)) {   /* pseudo-legal: the backend played it and took it back */
                printf("Illegal move (it would leave your King in check): %s\n", mv);
                fflush(stdout);
                continue;
            }
            if (!forceMode) engineMove();
        }
    }
    return 0;
}
