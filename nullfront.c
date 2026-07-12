/* nullfront.c -- headless no-op implementation of frontend.h, so backend.c
 * (ShogiVar's rules + AI) can be linked without any GUI.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "common.h"
#include "backend.h"
#include "frontend.h"

extern FORM Board, Start, RulesHelp;

/* Scripted answer for the next MsgBox. 6 = Yes, 7 = No, 1 = OK, 2 = Cancel. */
int NullMsgBoxAnswer = 6;
/* Set to 1 to see what the backend would have popped up. */
int NullFrontVerbose = 0;

INT MsgBox(char *msg, int buttons, char *title)
{
    if (NullFrontVerbose)
        fprintf(stderr, "# MsgBox[%s] %s -> %d\n", title ? title : "", msg ? msg : "", NullMsgBoxAnswer);
    return NullMsgBoxAnswer;
}

void DoEvents(void) {}
char *InputBoxSTR(STRING prompt, STRING title, STRING def) { return def; }
void *LoadPicture(STRING filename) { return NULL; }
char *Cleanse(char *s) { return s; }
int StartTime(void) { return 0; }
int GetTime(void) { return (int)(clock() * 1000.0 / CLOCKS_PER_SEC); }
void Sleep(int ms) {}
void DisplayError(char *message, int error) { fprintf(stderr, "# error %d: %s\n", error, message); }
void UpdateCaptions(void) {}
void DrawBoard(void) {}
void InitBoard(void) {}
void UnloadImages(void) {}

void LoadStart(void) {}
void UnloadStart(void) {}
void LoadAddPieces(void) {}
void UnloadAddPieces(void) {}
void LoadBoard(char *name) {}
void UnloadBoard(void) {}
void LoadPieceHelp(void) {}
void UnloadPieceHelp(void) {}
void UnloadRulesHelp(void) {}
void BoardPopDown(void) {}

void MoveObject(int redraw, OBJECT *piece, int x, int y)
{
    if (piece) { piece->x = x; piece->y = y; }
}
void DrawCircle(int x, int y, int r, int fg, int fill, int style) {}
void DrawLine(int x1, int y1, int x2, int y2, int color, char *options) {}
void StartClockTimer(long millisec) {}
void ScheduleDelayedEvent(DelayedEventCallback cb, long millisec) {}
void MarkMenuItem(char *menuRef, int mark) {}
void EnableNamedMenuItem(char *menuRef, int enable) {}
void TagsPopUp(char *text, char *title) {}

int FileNamePopUpWrapper(char *label, char *def, char *filter, void (*proc)(),
                         Boolean pathFlag, char *openMode, char *name, FILE **fp)
{
    return 0;
}

/* backend.c calls these through FORM function pointers, which the GTK front end
 * would have filled in. Unset they are NULL and any call segfaults. */
static void nf_refresh(void) {}
static void nf_hide(void) {}
static void nf_show(void) {}
static void nf_line(int x1, int y1, int x2, int y2, int color, char *options) {}
static void nf_circle(int x, int y, int r) {}
static void nf_print(char *c) {}

static void nf_init_form(FORM *f)
{
    f->Refresh = nf_refresh;
    f->Hide    = nf_hide;
    f->Show    = nf_show;
    f->Line    = nf_line;
    f->Circle  = nf_circle;
    f->Print   = nf_print;
}

void NullFrontInit(void)
{
    nf_init_form(&Board);
    nf_init_form(&Start);
    nf_init_form(&RulesHelp);
}
