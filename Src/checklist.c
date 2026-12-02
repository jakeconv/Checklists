/*
 * checklist.c - Jakesoft Checklists
 *
 * Reusable checklists for Palm OS 3.0 and newer.
 *   - Templates: saved lists of items you reuse (e.g. a packing list).
 *   - Lists: a copy of a template you check off as you go.
 *   - Beam templates or lists in progress to another Palm over IR.
 *
 * Everything is stored in one database (type 'Data', creator 'JsCL').
 * Each record is one template or list:
 *
 *     UInt8  kind        0 = list in progress, 1 = template
 *     UInt8  count       number of items
 *     char   name[]      NUL-terminated
 *     count x { UInt8 done; char text[]; }   text is NUL-terminated
 *     optional notes block (only written if some item has a note):
 *         UInt8 'N'
 *         count x { char note[]; }            "" if the item has no note
 *
 * The same bytes are what gets beamed.  Records without notes are exactly
 * the 1.0 format, so they still beam to and from version 1.0.
 *
 * Plain C89, PalmOS.h from SDK 3.5.  Builds with prc-tools (see Makefile)
 * or CodeWarrior.
 */

#include <PalmOS.h>
#include "checklist_res.h"

#define CREATOR         'JsCL'
#define DB_TYPE         'Data'
#define DB_NAME         "JakesoftChecklists"

#define KIND_LIST       0
#define KIND_TEMPLATE   1

#define MAX_ITEMS       100
#define ITEM_LEN        40          /* includes the terminating NUL */
#define NAME_LEN        40
#define NOTE_LEN        128         /* includes the terminating NUL */
#define NOTE_TAG        'N'         /* starts the optional notes block */
#define MAX_RECS        200
#define MAX_REC_BYTES   (2 + NAME_LEN + MAX_ITEMS * (1 + ITEM_LEN) + \
                         1 + MAX_ITEMS * NOTE_LEN)
#define NEW_REC         0xFFFF      /* same value as dmMaxRecordIndex */

#define MAIN_VIS        9
#define CHECK_VIS       11
#define EDIT_VIS        11
#define PICK_VIS        6

#define CHECK_ZONE      14          /* taps left of this toggle the item */
#define NOTE_ZONE       12          /* taps on the right edge open a note */

#define ROM_3_0         0x03000000L

typedef struct {
    UInt8 kind;
    UInt8 count;
    Char  name[NAME_LEN];
    Char  text[MAX_ITEMS][ITEM_LEN];
    UInt8 done[MAX_ITEMS];
    Char  note[MAX_ITEMS][NOTE_LEN];    /* "" = no note */
} ListData;

typedef struct {
    UInt16 listID;
    UInt16 sclID;
    Int16  top;
    Int16  total;
    Int16  vis;
} ScrollState;

/* ------------------------------------------------------------------ */
/* Globals (only touched when the app is running normally)             */
/* ------------------------------------------------------------------ */

static DmOpenRef   g_db = 0;
static ListData   *g_list = 0;          /* the list/template being viewed */
static UInt16      g_rec = 0;           /* its record index */
static UInt16      g_return = frmMain;  /* where the editor's Done goes */
static UInt8       g_view = KIND_LIST;  /* main form tab */
static UInt16      g_map[MAX_RECS];     /* main list row -> record index */
static UInt16      g_mapCount = 0;
static UInt16      g_pickMap[MAX_RECS]; /* template picker row -> record */
static UInt16      g_pickCount = 0;
static ScrollState g_scr;               /* scroll state of the current form */
static Char        g_textBuf[ITEM_LEN]; /* result of AskText() */
static Char        g_titleBuf[ITEM_LEN + 3]; /* note dialog title */
static Coord       g_tapX = 0;          /* x of the last pen-down */

#define OBJ(frm, id)  FrmGetObjectPtr((frm), FrmGetObjectIndex((frm), (id)))

/* ------------------------------------------------------------------ */
/* Record format helpers (no globals, so beam-receive can use them)    */
/* ------------------------------------------------------------------ */

static Boolean SkipStr(const UInt8 *p, UInt32 size, UInt32 *pos, UInt16 maxLen)
{
    UInt32 start = *pos;

    while (*pos < size && p[*pos])
        (*pos)++;
    if (*pos >= size)
        return false;                   /* no terminator */
    if (*pos - start >= maxLen)
        return false;                   /* too long */
    (*pos)++;
    return true;
}

static Boolean ValidRecord(const UInt8 *p, UInt32 size)
{
    UInt32 pos;
    UInt16 i, n;

    if (size < 3 || size > MAX_REC_BYTES)
        return false;
    if (p[0] > KIND_TEMPLATE || p[1] > MAX_ITEMS)
        return false;
    n = p[1];
    pos = 2;
    if (!SkipStr(p, size, &pos, NAME_LEN))
        return false;
    for (i = 0; i < n; i++) {
        if (pos >= size)
            return false;
        pos++;                          /* done flag */
        if (!SkipStr(p, size, &pos, ITEM_LEN))
            return false;
    }
    if (pos == size)
        return true;                    /* no notes (1.0 format) */
    if (p[pos] != NOTE_TAG)
        return false;
    pos++;
    for (i = 0; i < n; i++)
        if (!SkipStr(p, size, &pos, NOTE_LEN))
            return false;
    return pos == size;
}

static void CopyStr(Char *dst, const UInt8 *src, UInt16 maxLen)
{
    StrNCopy(dst, (const Char *)src, maxLen - 1);
    dst[maxLen - 1] = 0;
}

/* p must already have passed ValidRecord() */
static void ParseRecord(const UInt8 *p, UInt32 size, ListData *d)
{
    UInt32 pos = 2;
    UInt16 i;

    d->kind = p[0];
    d->count = p[1];
    CopyStr(d->name, p + pos, NAME_LEN);
    pos += StrLen((const Char *)(p + pos)) + 1;
    for (i = 0; i < d->count; i++) {
        d->done[i] = p[pos] ? 1 : 0;
        pos++;
        CopyStr(d->text[i], p + pos, ITEM_LEN);
        pos += StrLen((const Char *)(p + pos)) + 1;
    }
    for (i = 0; i < MAX_ITEMS; i++)
        d->note[i][0] = 0;
    if (pos < size) {
        pos++;                          /* NOTE_TAG */
        for (i = 0; i < d->count; i++) {
            CopyStr(d->note[i], p + pos, NOTE_LEN);
            pos += StrLen((const Char *)(p + pos)) + 1;
        }
    }
}

/* Appends a NUL-terminated string at out + *pos (out may be 0: size only). */
static void PutStr(UInt8 *out, UInt32 *pos, const Char *s)
{
    UInt16 len = StrLen(s) + 1;

    if (out)
        MemMove(out + *pos, s, len);
    *pos += len;
}

/* Writes the record to out and returns its size.  With out = 0 it only
 * returns the size. */
static UInt32 BuildRecord(const ListData *d, UInt8 *out)
{
    UInt32  pos = 2;
    UInt16  i;
    Boolean notes = false;

    if (out) {
        out[0] = d->kind;
        out[1] = d->count;
    }
    PutStr(out, &pos, d->name);
    for (i = 0; i < d->count; i++) {
        if (out)
            out[pos] = d->done[i];
        pos++;
        PutStr(out, &pos, d->text[i]);
        if (d->note[i][0])
            notes = true;
    }
    if (notes) {
        if (out)
            out[pos] = NOTE_TAG;
        pos++;
        for (i = 0; i < d->count; i++)
            PutStr(out, &pos, d->note[i]);
    }
    return pos;
}

/* ------------------------------------------------------------------ */
/* Database                                                            */
/* ------------------------------------------------------------------ */

static Boolean SaveList(UInt16 *rec)
{
    UInt8    *buf;
    UInt32    size;
    MemHandle h = 0, nh;
    MemPtr    dst;
    Boolean   ok = false;

    size = BuildRecord(g_list, 0);
    buf = (UInt8 *)MemPtrNew(size);
    if (!buf)
        return false;
    BuildRecord(g_list, buf);

    if (*rec == NEW_REC) {
        h = DmNewRecord(g_db, rec, size);
    } else {
        h = DmGetRecord(g_db, *rec);
        if (h) {
            nh = DmResizeRecord(g_db, *rec, size);
            if (nh)
                h = nh;
            else {
                DmReleaseRecord(g_db, *rec, false);
                h = 0;
            }
        }
    }
    if (h) {
        dst = MemHandleLock(h);
        DmWrite(dst, 0, buf, size);
        MemHandleUnlock(h);
        DmReleaseRecord(g_db, *rec, true);
        ok = true;
    }
    MemPtrFree(buf);
    return ok;
}

static void SaveCurrent(void)
{
    if (!SaveList(&g_rec))
        FrmAlert(alertSaveFail);
}

static Boolean LoadList(UInt16 rec)
{
    MemHandle    h = DmQueryRecord(g_db, rec);
    const UInt8 *p;
    UInt32       size;
    Boolean      ok = false;

    if (!h)
        return false;
    size = MemHandleSize(h);
    p = (const UInt8 *)MemHandleLock(h);
    if (ValidRecord(p, size)) {
        ParseRecord(p, size, g_list);
        g_rec = rec;
        ok = true;
    }
    MemHandleUnlock(h);
    return ok;
}

/* Name and progress of a stored record, for drawing rows. */
static void RecInfo(UInt16 rec, Char *name, UInt16 *count, UInt16 *done)
{
    MemHandle    h = DmQueryRecord(g_db, rec);
    const UInt8 *p;
    UInt32       pos, size;
    UInt16       i;

    name[0] = 0;
    *count = 0;
    *done = 0;
    if (!h)
        return;
    size = MemHandleSize(h);
    p = (const UInt8 *)MemHandleLock(h);
    if (ValidRecord(p, size)) {
        CopyStr(name, p + 2, NAME_LEN);
        *count = p[1];
        pos = 2 + StrLen((const Char *)(p + 2)) + 1;
        for (i = 0; i < *count; i++) {
            if (p[pos])
                (*done)++;
            pos++;
            pos += StrLen((const Char *)(p + pos)) + 1;
        }
    } else {
        StrCopy(name, "(damaged)");
    }
    MemHandleUnlock(h);
}

/* Fills map with the records of one kind, newest first. */
static UInt16 BuildMap(UInt8 kind, UInt16 *map)
{
    Int32        i;
    UInt16       c = 0;
    MemHandle    h;
    const UInt8 *p;

    for (i = (Int32)DmNumRecords(g_db) - 1; i >= 0 && c < MAX_RECS; i--) {
        h = DmQueryRecord(g_db, (UInt16)i);
        if (!h)
            continue;
        p = (const UInt8 *)MemHandleLock(h);
        if (MemHandleSize(h) >= 2 && p[0] == kind)
            map[c++] = (UInt16)i;
        MemHandleUnlock(h);
    }
    return c;
}

static void AddStarterTemplate(void)
{
    static const Char *items[] = {
        "Passport / photo ID", "Wallet and cards", "Phone and charger",
        "Medications", "Toothbrush and toothpaste", "Underwear",
        "Socks", "Shirts", "Pants / shorts", "Jacket",
        "Comfortable shoes", "Glasses / sunglasses",
        "Handheld and cables", "Tickets / itinerary"
    };
    UInt16 i, rec = NEW_REC;

    MemSet(g_list, sizeof(ListData), 0);
    g_list->kind = KIND_TEMPLATE;
    StrCopy(g_list->name, "Trip packing (sample)");
    for (i = 0; i < sizeof(items) / sizeof(items[0]); i++)
        StrCopy(g_list->text[i], items[i]);
    g_list->count = (UInt8)i;
    SaveList(&rec);
}

/* ------------------------------------------------------------------ */
/* Beaming (Exchange Manager)                                          */
/* ------------------------------------------------------------------ */

/* Written without string literals so it is safe to call from launch
 * codes that arrive without application globals. */
static void RegisterBeaming(void)
{
    Char   ext[4];
    UInt32 romVer = 0;

    FtrGet(sysFtrCreator, sysFtrNumROMVersion, &romVer);
    if (romVer < ROM_3_0)
        return;
    ext[0] = 'j'; ext[1] = 'c'; ext[2] = 'l'; ext[3] = 0;
    ExgRegisterData(CREATOR, exgRegExtensionID, ext);
}

static void BeamRecord(UInt16 rec)
{
    ExgSocketType s;
    Err           err;
    MemHandle     h;
    UInt8        *p;
    UInt32        size, off, n;
    UInt32        romVer = 0;

    FtrGet(sysFtrCreator, sysFtrNumROMVersion, &romVer);
    if (romVer < ROM_3_0) {
        FrmAlert(alertNoBeam);
        return;
    }
    h = DmQueryRecord(g_db, rec);
    if (!h)
        return;
    size = MemHandleSize(h);
    p = (UInt8 *)MemHandleLock(h);

    MemSet(&s, sizeof(s), 0);
    s.description = (Char *)(p + 2);        /* list name */
    s.name = "checklist.jcl";
    s.target = CREATOR;
    s.length = size;

    err = ExgPut(&s);
    if (err == errNone) {
        off = 0;
        while (err == errNone && off < size) {
            n = ExgSend(&s, p + off, size - off, &err);
            if (n == 0 && err == errNone)
                err = exgErrBadData;
            off += n;
        }
        err = ExgDisconnect(&s, err);
    }
    MemHandleUnlock(h);

    if (err != errNone && err != exgErrUserCancel)
        FrmAlert(alertBeamFail);
}

/*
 * Receives a beamed record and adds it to the database.  Uses no globals:
 * pass db = 0 and it opens the database itself (app not running), or pass
 * the running app's open database.  Returns the kind of the received
 * record in *kindOut.
 */
static Err ReceiveBeam(ExgSocketPtr s, DmOpenRef db, UInt8 *kindOut)
{
    Err       err;
    UInt8    *buf;
    UInt32    total = 0, n;
    Boolean   own = false;
    MemHandle h;
    MemPtr    dst;
    UInt16    idx;

    *kindOut = 0xFF;
    err = ExgAccept(s);
    if (err != errNone)
        return err;

    buf = (UInt8 *)MemPtrNew(MAX_REC_BYTES + 1);
    if (!buf) {
        ExgDisconnect(s, exgMemError);
        return exgMemError;
    }

    while (err == errNone) {
        n = ExgReceive(s, buf + total, MAX_REC_BYTES + 1 - total, &err);
        if (err != errNone || n == 0)
            break;
        total += n;
        if (total > MAX_REC_BYTES)
            err = exgErrBadData;
    }

    if (err == errNone && !ValidRecord(buf, total))
        err = exgErrBadData;

    if (err == errNone) {
        if (!db) {
            db = DmOpenDatabaseByTypeCreator(DB_TYPE, CREATOR, dmModeReadWrite);
            own = true;
        }
        if (!db) {
            err = exgErrAppError;       /* run the app once to create it */
        } else {
            idx = dmMaxRecordIndex;
            h = DmNewRecord(db, &idx, total);
            if (h) {
                dst = MemHandleLock(h);
                DmWrite(dst, 0, buf, total);
                MemHandleUnlock(h);
                DmReleaseRecord(db, idx, true);
                *kindOut = buf[0];
            } else {
                err = exgMemError;
            }
            if (own)
                DmCloseDatabase(db);
        }
    }

    MemPtrFree(buf);
    ExgDisconnect(s, err);
    return err;
}

/* ------------------------------------------------------------------ */
/* Scrolling helpers                                                   */
/* ------------------------------------------------------------------ */

static void ScrollSync(FormPtr frm, ScrollState *s, Boolean redraw)
{
    Int16        max = (s->total > s->vis) ? (s->total - s->vis) : 0;
    ListPtr      lst = (ListPtr)OBJ(frm, s->listID);
    ScrollBarPtr sb = (ScrollBarPtr)OBJ(frm, s->sclID);

    if (s->top > max) s->top = max;
    if (s->top < 0)   s->top = 0;
    LstSetTopItem(lst, s->top);
    SclSetScrollBar(sb, s->top, 0, max, s->vis - 1);
    if (redraw)
        LstDrawList(lst);
}

static void SetupList(FormPtr frm, ScrollState *s, UInt16 listID, UInt16 sclID,
                      Int16 total, Int16 vis, Int16 top,
                      ListDrawDataFuncPtr fn, Boolean redraw)
{
    ListPtr lst = (ListPtr)OBJ(frm, listID);

    LstSetListChoices(lst, NULL, total);
    LstSetDrawFunction(lst, fn);
    LstSetSelection(lst, noListSelection);
    s->listID = listID;
    s->sclID = sclID;
    s->total = total;
    s->vis = vis;
    s->top = top;
    ScrollSync(frm, s, redraw);
}

/* Scrollbar drags and the hardware page keys.  Returns true if handled. */
static Boolean ScrollEvent(FormPtr frm, EventType *ev, ScrollState *s)
{
    ListPtr lst;

    if (ev->eType == sclRepeatEvent) {
        if (ev->data.sclRepeat.scrollBarID == s->sclID) {
            s->top = ev->data.sclRepeat.newValue;
            lst = (ListPtr)OBJ(frm, s->listID);
            LstSetTopItem(lst, s->top);
            LstDrawList(lst);
        }
        return false;       /* let the scroll bar finish its own update */
    }
    if (ev->eType == keyDownEvent) {
        if (ev->data.keyDown.chr == pageUpChr) {
            s->top -= (s->vis - 1);
            ScrollSync(frm, s, true);
            return true;
        }
        if (ev->data.keyDown.chr == pageDownChr) {
            s->top += (s->vis - 1);
            ScrollSync(frm, s, true);
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* Row drawing                                                         */
/* ------------------------------------------------------------------ */

static void DrawMainRow(Int16 itemNum, RectangleType *b, Char **itemsText)
{
    Char   name[NAME_LEN], cnt[16], tmp[8];
    UInt16 count, done;
    Int16  w = 0;

    RecInfo(g_map[itemNum], name, &count, &done);
    if (g_view == KIND_LIST) {
        StrIToA(cnt, done);
        StrCat(cnt, "/");
        StrIToA(tmp, count);
        StrCat(cnt, tmp);
    } else {
        StrIToA(cnt, count);
    }
    w = FntCharsWidth(cnt, StrLen(cnt));
    WinDrawChars(cnt, StrLen(cnt), b->topLeft.x + b->extent.x - w - 2, b->topLeft.y);
    WinDrawTruncChars(name, StrLen(name), b->topLeft.x + 2, b->topLeft.y,
                      b->extent.x - w - 8);
}

static void DrawPickRow(Int16 itemNum, RectangleType *b, Char **itemsText)
{
    Char   name[NAME_LEN];
    UInt16 count, done;

    RecInfo(g_pickMap[itemNum], name, &count, &done);
    WinDrawTruncChars(name, StrLen(name), b->topLeft.x + 2, b->topLeft.y,
                      b->extent.x - 4);
}

static void DrawCheckRow(Int16 itemNum, RectangleType *b, Char **itemsText)
{
    RectangleType box;
    Int16 x = b->topLeft.x, y = b->topLeft.y, tw, maxw;
    Char *t = g_list->text[itemNum];

    box.topLeft.x = x + 2;
    box.topLeft.y = y + 1;
    box.extent.x = 9;
    box.extent.y = 9;
    WinDrawRectangleFrame(simpleFrame, &box);

    maxw = b->extent.x - 16;
    if (g_list->note[itemNum][0]) {
        /* small "page" glyph at the right edge: this item has a note */
        box.topLeft.x = x + b->extent.x - 8;
        box.topLeft.y = y + 2;
        box.extent.x = 5;
        box.extent.y = 7;
        WinDrawRectangleFrame(simpleFrame, &box);
        WinDrawLine(box.topLeft.x + 1, y + 4, box.topLeft.x + 3, y + 4);
        WinDrawLine(box.topLeft.x + 1, y + 6, box.topLeft.x + 3, y + 6);
        maxw -= NOTE_ZONE;
    }
    WinDrawTruncChars(t, StrLen(t), x + 14, y, maxw);
    if (g_list->done[itemNum]) {
        WinDrawLine(x + 4, y + 3, x + 8, y + 7);
        WinDrawLine(x + 8, y + 3, x + 4, y + 7);
        tw = FntCharsWidth(t, StrLen(t));
        if (tw > maxw)
            tw = maxw;
        WinDrawLine(x + 14, y + 6, x + 14 + tw, y + 6);
    }
}

static void DrawEditRow(Int16 itemNum, RectangleType *b, Char **itemsText)
{
    Char *t = g_list->text[itemNum];

    WinDrawTruncChars(t, StrLen(t), b->topLeft.x + 2, b->topLeft.y,
                      b->extent.x - 4);
}

#define PROGRESS_X      118         /* right of the Note button */

static void DrawProgress(void)
{
    Char          s[32], n[8];
    UInt16        i, d = 0, len;
    Int16         w;
    RectangleType r;

    for (i = 0; i < g_list->count; i++)
        d += g_list->done[i];
    if (g_list->count > 0 && d == g_list->count) {
        StrCopy(s, "All done!");
    } else {
        StrIToA(s, d);
        StrCat(s, "/");
        StrIToA(n, g_list->count);
        StrCat(s, n);
        StrCat(s, " done");
    }
    len = StrLen(s);
    w = FntCharsWidth(s, len);
    if (w > 160 - PROGRESS_X - 1) {     /* drop " done" if it doesn't fit */
        len = StrLen(s) - 5;
        w = FntCharsWidth(s, len);
    }
    r.topLeft.x = PROGRESS_X;
    r.topLeft.y = 146;
    r.extent.x = 160 - PROGRESS_X;
    r.extent.y = 12;
    WinEraseRectangle(&r, 0);
    WinDrawChars(s, len, 160 - w - 1, 147);
}

static void DrawCheckHint(void)
{
    const Char *a = "No items yet. Tap Add to add";
    const Char *b = "the things to check off.";

    if (g_list->count > 0)
        return;
    WinDrawChars(a, StrLen(a), 4, 24);
    WinDrawChars(b, StrLen(b), 4, 36);
}

static void DrawMainHint(void)
{
    const Char *a, *b;

    if (g_mapCount > 0)
        return;
    if (g_view == KIND_LIST) {
        a = "No lists yet. Tap New to start";
        b = "a blank list or use a template.";
    } else {
        a = "No templates yet. Tap New to";
        b = "make one, then add items.";
    }
    WinDrawChars(a, StrLen(a), 4, 40);
    WinDrawChars(b, StrLen(b), 4, 52);
}

/* ------------------------------------------------------------------ */
/* Dialogs                                                             */
/* ------------------------------------------------------------------ */

static void TrimCopy(Char *dst, const Char *src, UInt16 maxLen)
{
    UInt16 len;

    while (*src == ' ' || *src == linefeedChr)
        src++;
    StrNCopy(dst, src, maxLen - 1);
    dst[maxLen - 1] = 0;
    len = StrLen(dst);
    while (len > 0 && (dst[len - 1] == ' ' || dst[len - 1] == linefeedChr))
        dst[--len] = 0;
}

/*
 * Puts Graffiti into upper-case shift so the first letter typed is a
 * capital.  The fields also have the AUTOSHIFT attribute, which does the
 * same after sentence-ending punctuation.  Available since Palm OS 1.0.
 */
static void ShiftFirstLetter(void)
{
    GrfSetState(false, false, true);
}

/* Returns btnTextOK / btnTextNext, or 0 if cancelled or empty. */
static UInt16 AskText(const Char *title, const Char *initial, Boolean allowMore)
{
    FormPtr  frm = FrmInitForm(frmText);
    FieldPtr fld = (FieldPtr)OBJ(frm, fldText);
    UInt16   btn;
    Char    *t;

    FrmSetTitle(frm, (Char *)title);
    if (!allowMore)
        FrmHideObject(frm, FrmGetObjectIndex(frm, btnTextNext));
    FrmSetFocus(frm, FrmGetObjectIndex(frm, fldText));
    if (initial && initial[0]) {
        FldInsert(fld, initial, StrLen(initial));
        FldSetSelection(fld, 0, StrLen(initial));
    } else {
        ShiftFirstLetter();
    }
    btn = FrmDoDialog(frm);

    g_textBuf[0] = 0;
    if (btn != btnTextCancel) {
        t = FldGetTextPtr(fld);
        if (t)
            TrimCopy(g_textBuf, t, ITEM_LEN);
    }
    FrmDeleteForm(frm);

    if (btn == btnTextCancel || g_textBuf[0] == 0)
        return 0;
    return btn;
}

/* Copies src into g_titleBuf, cut short with "..." to fit maxw in the
 * bold title font. */
static void FitTitle(const Char *src, Int16 maxw)
{
    FontID old = FntSetFont(boldFont);
    UInt16 len;

    StrCopy(g_titleBuf, src);
    len = StrLen(g_titleBuf);
    if (FntCharsWidth(g_titleBuf, len) > maxw) {
        while (len > 0 && FntCharsWidth(g_titleBuf, len) +
                          FntCharsWidth("...", 3) > maxw)
            len--;
        StrCopy(g_titleBuf + len, "...");
    }
    FntSetFont(old);
}

/* Shows the note of item sel for editing.  Returns true if it changed. */
static Boolean EditNote(UInt16 sel)
{
    FormPtr  frm = FrmInitForm(frmNote);
    FieldPtr fld = (FieldPtr)OBJ(frm, fldNote);
    Char    *note = g_list->note[sel];
    Char    *t;
    UInt16   btn;

    FitTitle(g_list->text[sel], 130);
    FrmSetTitle(frm, g_titleBuf);
    FrmSetFocus(frm, FrmGetObjectIndex(frm, fldNote));
    if (note[0])
        FldInsert(fld, note, StrLen(note));
    else
        ShiftFirstLetter();

    btn = FrmDoDialog(frm);

    if (btn == btnNoteOK) {
        t = FldGetTextPtr(fld);
        TrimCopy(note, t ? t : "", NOTE_LEN);
    } else if (btn == btnNoteClear) {
        note[0] = 0;
    }
    FrmDeleteForm(frm);

    if (btn == btnNoteCancel)
        return false;
    SaveCurrent();
    return true;
}

static void ShowAbout(void)
{
    FormPtr frm = FrmInitForm(frmAbout);

    FrmDoDialog(frm);
    FrmDeleteForm(frm);
}

static ScrollState g_pickScr;           /* scroll state of the picker dialog */

/* The picker's scroll bar and page keys need a handler while it is open. */
static Boolean PickHandler(EventType *ev)
{
    if (ev->eType == sclRepeatEvent || ev->eType == keyDownEvent)
        return ScrollEvent(FrmGetActiveForm(), ev, &g_pickScr);
    return false;
}

/*
 * Asks how to start a new list.  Returns btnPickStart (with the chosen
 * template's record index in *tmpl), btnPickBlank, or 0 if cancelled.
 */
static UInt16 PickTemplate(UInt16 *tmpl)
{
    FormPtr frm = FrmInitForm(frmPick);
    ListPtr lst;
    UInt16  btn, result = 0;
    Int16   sel;

    g_pickCount = BuildMap(KIND_TEMPLATE, g_pickMap);
    SetupList(frm, &g_pickScr, lstPick, sclPick, g_pickCount, PICK_VIS, 0,
              DrawPickRow, false);
    lst = (ListPtr)OBJ(frm, lstPick);
    if (g_pickCount > 0)
        LstSetSelection(lst, 0);
    FrmSetEventHandler(frm, PickHandler);

    btn = FrmDoDialog(frm);

    sel = LstGetSelection(lst);
    if (btn == btnPickStart && sel >= 0 && sel < (Int16)g_pickCount) {
        *tmpl = g_pickMap[sel];
        result = btnPickStart;
    } else if (btn == btnPickBlank) {
        result = btnPickBlank;
    }
    FrmDeleteForm(frm);
    return result;
}

/* ------------------------------------------------------------------ */
/* Actions shared by the forms                                         */
/* ------------------------------------------------------------------ */

/* Adds items to g_list.  OK adds one and stops, More adds and asks again. */
static Boolean AddItems(void)
{
    UInt16  btn;
    Boolean changed = false;

    do {
        if (g_list->count >= MAX_ITEMS) {
            FrmAlert(alertListFull);
            break;
        }
        btn = AskText("Add item", "", true);
        if (btn == 0)
            break;
        StrCopy(g_list->text[g_list->count], g_textBuf);
        g_list->done[g_list->count] = 0;
        g_list->note[g_list->count][0] = 0;
        g_list->count++;
        changed = true;
    } while (btn == btnTextNext);

    if (changed)
        SaveCurrent();
    return changed;
}

static void RenameCurrent(FormPtr frm)
{
    if (AskText("Rename", g_list->name, false) != 0) {
        StrCopy(g_list->name, g_textBuf);
        SaveCurrent();
        FrmSetTitle(frm, g_list->name);
    }
}

static Boolean DeleteCurrent(void)
{
    if (FrmCustomAlert(alertDelete, g_list->name, "", "") != 0)
        return false;
    DmRemoveRecord(g_db, g_rec);
    return true;
}

/*
 * Copies the open template or list under a new name and opens the copy.
 * A copied list starts with every item unchecked.
 */
static void CopyCurrent(void)
{
    Char   name[NAME_LEN];
    UInt16 rec = NEW_REC, i;
    UInt8  kind = g_list->kind;

    if (DmNumRecords(g_db) >= MAX_RECS) {
        FrmAlert(alertTooMany);
        return;
    }
    StrCopy(name, "Copy of ");
    StrNCopy(name + 8, g_list->name, NAME_LEN - 9);
    name[NAME_LEN - 1] = 0;
    if (AskText(kind == KIND_TEMPLATE ? "Copy template" : "Copy list",
                name, false) == 0)
        return;

    StrCopy(g_list->name, g_textBuf);
    for (i = 0; i < MAX_ITEMS; i++)
        g_list->done[i] = 0;
    if (!SaveList(&rec)) {
        LoadList(g_rec);                /* drop the renamed in-memory copy */
        FrmAlert(alertSaveFail);
        return;
    }
    g_rec = rec;
    g_view = kind;
    g_return = frmMain;
    FrmGotoForm(kind == KIND_TEMPLATE ? frmEdit : frmChecklist);
}

/*
 * Starts a new list, either from a template or blank.  With no templates
 * yet it goes straight to a blank list.
 */
static void StartList(void)
{
    UInt16 tmpl = NEW_REC, rec = NEW_REC, i, how = btnPickBlank;

    if (DmNumRecords(g_db) >= MAX_RECS) {
        FrmAlert(alertTooMany);
        return;
    }
    if (BuildMap(KIND_TEMPLATE, g_pickMap) > 0) {
        how = PickTemplate(&tmpl);
        if (how == 0)
            return;
    }
    if (how == btnPickStart) {
        if (!LoadList(tmpl))
            return;
    } else {
        MemSet(g_list, sizeof(ListData), 0);
    }
    if (AskText("Name this list", g_list->name, false) == 0)
        return;
    StrCopy(g_list->name, g_textBuf);
    g_list->kind = KIND_LIST;
    for (i = 0; i < MAX_ITEMS; i++) {
        g_list->done[i] = 0;
        g_list->note[i][0] = 0;
    }
    if (!SaveList(&rec)) {
        FrmAlert(alertSaveFail);
        return;
    }
    g_rec = rec;
    g_view = KIND_LIST;
    g_return = frmMain;
    FrmGotoForm(frmChecklist);
}

static void NewTemplate(void)
{
    UInt16 rec = NEW_REC;

    if (DmNumRecords(g_db) >= MAX_RECS) {
        FrmAlert(alertTooMany);
        return;
    }
    if (AskText("New template", "", false) == 0)
        return;
    MemSet(g_list, sizeof(ListData), 0);
    g_list->kind = KIND_TEMPLATE;
    StrCopy(g_list->name, g_textBuf);
    if (!SaveList(&rec)) {
        FrmAlert(alertSaveFail);
        return;
    }
    g_rec = rec;
    g_view = KIND_TEMPLATE;
    g_return = frmMain;
    FrmGotoForm(frmEdit);
}

/* ------------------------------------------------------------------ */
/* Main form                                                           */
/* ------------------------------------------------------------------ */

static void MainSetup(FormPtr frm, Boolean redraw)
{
    g_mapCount = BuildMap(g_view, g_map);
    SetupList(frm, &g_scr, lstMain, sclMain, g_mapCount, MAIN_VIS, 0,
              DrawMainRow, redraw);
    if (redraw)
        DrawMainHint();
}

static Boolean MainHandler(EventType *ev)
{
    FormPtr frm = FrmGetActiveForm();
    Boolean handled = false;
    Int16   sel;

    if (ScrollEvent(frm, ev, &g_scr))
        return true;

    switch (ev->eType) {
    case frmOpenEvent:
    case frmUpdateEvent:
        FrmSetControlGroupSelection(frm, 1,
            (g_view == KIND_LIST) ? btnLists : btnTemplates);
        MainSetup(frm, false);
        FrmDrawForm(frm);
        DrawMainHint();
        handled = true;
        break;

    case ctlSelectEvent:
        switch (ev->data.ctlSelect.controlID) {
        case btnLists:
            g_view = KIND_LIST;
            MainSetup(frm, true);
            handled = true;
            break;
        case btnTemplates:
            g_view = KIND_TEMPLATE;
            MainSetup(frm, true);
            handled = true;
            break;
        case btnNew:
            if (g_view == KIND_LIST)
                StartList();
            else
                NewTemplate();
            handled = true;
            break;
        }
        break;

    case lstSelectEvent:
        if (ev->data.lstSelect.listID == lstMain) {
            sel = ev->data.lstSelect.selection;
            if (sel >= 0 && sel < (Int16)g_mapCount && LoadList(g_map[sel])) {
                g_return = frmMain;
                FrmGotoForm(g_view == KIND_LIST ? frmChecklist : frmEdit);
            }
            handled = true;
        }
        break;

    case menuEvent:
        switch (ev->data.menu.itemID) {
        case mnuNewList:
            StartList();
            handled = true;
            break;
        case mnuNewTemplate:
            NewTemplate();
            handled = true;
            break;
        case mnuAbout:
            ShowAbout();
            handled = true;
            break;
        }
        break;

    default:
        break;
    }
    return handled;
}

/* ------------------------------------------------------------------ */
/* Checklist form (check things off)                                   */
/* ------------------------------------------------------------------ */

static void CheckSetup(FormPtr frm, Int16 top, Boolean redraw)
{
    SetupList(frm, &g_scr, lstCheck, sclCheck, g_list->count, CHECK_VIS, top,
              DrawCheckRow, redraw);
}

/* Opens the note of the selected item (Note button / menu). */
static void NoteSelected(FormPtr frm, ListPtr lst)
{
    Int16 sel = LstGetSelection(lst);

    if (sel < 0 || sel >= g_list->count) {
        FrmAlert(alertNoSelection);
        return;
    }
    EditNote(sel);
    LstSetSelection(lst, sel);
    LstDrawList(lst);
}

/*
 * Taps on a row work like the built-in To Do list: the checkbox column
 * checks the item off, the note glyph on the right opens its note, and
 * anywhere else selects the row (for the Note button).
 */
static void CheckTap(FormPtr frm, ListPtr lst, Int16 sel)
{
    RectangleType r;
    Coord         x;

    FrmGetObjectBounds(frm, FrmGetObjectIndex(frm, lstCheck), &r);
    x = g_tapX - r.topLeft.x;

    if (x < CHECK_ZONE) {
        g_list->done[sel] = g_list->done[sel] ? 0 : 1;
        SaveCurrent();
        LstSetSelection(lst, noListSelection);
        LstDrawList(lst);
        DrawProgress();
    } else if (x >= r.extent.x - NOTE_ZONE && g_list->note[sel][0]) {
        EditNote(sel);
        LstSetSelection(lst, sel);
        LstDrawList(lst);
    }
    /* otherwise the list has already highlighted the row */
}

static Boolean CheckHandler(EventType *ev)
{
    FormPtr frm = FrmGetActiveForm();
    ListPtr lst = (ListPtr)OBJ(frm, lstCheck);
    Boolean handled = false;
    Int16   sel;
    UInt16  i;

    if (ScrollEvent(frm, ev, &g_scr))
        return true;

    switch (ev->eType) {
    case frmOpenEvent:
        FrmSetTitle(frm, g_list->name);
        CheckSetup(frm, 0, false);
        FrmDrawForm(frm);
        DrawProgress();
        DrawCheckHint();
        handled = true;
        break;

    case penDownEvent:
        g_tapX = ev->screenX;           /* where in the row the tap was */
        break;                          /* the list still handles it */

    case lstSelectEvent:
        sel = ev->data.lstSelect.selection;
        if (sel >= 0 && sel < g_list->count)
            CheckTap(frm, lst, sel);
        handled = true;
        break;

    case ctlSelectEvent:
        switch (ev->data.ctlSelect.controlID) {
        case btnCkDone:
            FrmGotoForm(frmMain);
            handled = true;
            break;
        case btnCkAdd:
            if (AddItems()) {
                CheckSetup(frm, 32000, true);
                DrawProgress();
            }
            handled = true;
            break;
        case btnCkEdit:
            g_return = frmChecklist;
            FrmGotoForm(frmEdit);
            handled = true;
            break;
        case btnCkNote:
            NoteSelected(frm, lst);
            handled = true;
            break;
        }
        break;

    case menuEvent:
        switch (ev->data.menu.itemID) {
        case mnuUncheckAll:
            for (i = 0; i < g_list->count; i++)
                g_list->done[i] = 0;
            SaveCurrent();
            LstDrawList(lst);
            DrawProgress();
            handled = true;
            break;
        case mnuEditItems:
            g_return = frmChecklist;
            FrmGotoForm(frmEdit);
            handled = true;
            break;
        case mnuItemNote:
            NoteSelected(frm, lst);
            handled = true;
            break;
        case mnuAddItem:
            if (AddItems()) {
                CheckSetup(frm, 32000, true);
                DrawProgress();
            }
            handled = true;
            break;
        case mnuRename:
            RenameCurrent(frm);
            handled = true;
            break;
        case mnuCopy:
            CopyCurrent();
            handled = true;
            break;
        case mnuBeam:
            BeamRecord(g_rec);
            handled = true;
            break;
        case mnuDelete:
            if (DeleteCurrent())
                FrmGotoForm(frmMain);
            handled = true;
            break;
        case mnuAbout:
            ShowAbout();
            handled = true;
            break;
        }
        break;

    default:
        break;
    }
    return handled;
}

/* ------------------------------------------------------------------ */
/* Editor form (templates, or the items of a list in progress)         */
/* ------------------------------------------------------------------ */

static void EditSetup(FormPtr frm, Int16 top, Boolean redraw)
{
    SetupList(frm, &g_scr, lstEdit, sclEdit, g_list->count, EDIT_VIS, top,
              DrawEditRow, redraw);
}

static void SwapItems(UInt16 a, UInt16 b)
{
    Char  tmp[NOTE_LEN];
    UInt8 d;

    StrCopy(tmp, g_list->text[a]);
    StrCopy(g_list->text[a], g_list->text[b]);
    StrCopy(g_list->text[b], tmp);
    StrCopy(tmp, g_list->note[a]);
    StrCopy(g_list->note[a], g_list->note[b]);
    StrCopy(g_list->note[b], tmp);
    d = g_list->done[a];
    g_list->done[a] = g_list->done[b];
    g_list->done[b] = d;
}

static Boolean EditHandler(EventType *ev)
{
    FormPtr frm = FrmGetActiveForm();
    ListPtr lst = (ListPtr)OBJ(frm, lstEdit);
    Boolean handled = false;
    Int16   sel, i, to;

    if (ScrollEvent(frm, ev, &g_scr))
        return true;

    switch (ev->eType) {
    case frmOpenEvent:
        FrmSetTitle(frm, g_list->name);
        EditSetup(frm, 0, false);
        FrmDrawForm(frm);
        handled = true;
        break;

    case ctlSelectEvent:
        switch (ev->data.ctlSelect.controlID) {
        case btnEdDone:
            FrmGotoForm(g_return);
            handled = true;
            break;

        case btnEdAdd:
            if (AddItems())
                EditSetup(frm, 32000, true);
            handled = true;
            break;

        case btnEdEdit:
            sel = LstGetSelection(lst);
            if (sel < 0 || sel >= g_list->count) {
                FrmAlert(alertNoSelection);
            } else if (AskText("Edit item", g_list->text[sel], false) != 0) {
                StrCopy(g_list->text[sel], g_textBuf);
                SaveCurrent();
                LstSetSelection(lst, sel);
                LstDrawList(lst);
            }
            handled = true;
            break;

        case btnEdDel:
            sel = LstGetSelection(lst);
            if (sel < 0 || sel >= g_list->count) {
                FrmAlert(alertNoSelection);
            } else {
                for (i = sel; i < g_list->count - 1; i++) {
                    StrCopy(g_list->text[i], g_list->text[i + 1]);
                    StrCopy(g_list->note[i], g_list->note[i + 1]);
                    g_list->done[i] = g_list->done[i + 1];
                }
                g_list->count--;
                SaveCurrent();
                EditSetup(frm, g_scr.top, true);
            }
            handled = true;
            break;

        case btnEdUp:
        case btnEdDown:
            sel = LstGetSelection(lst);
            to = (ev->data.ctlSelect.controlID == btnEdUp) ? sel - 1 : sel + 1;
            if (sel < 0 || sel >= g_list->count) {
                FrmAlert(alertNoSelection);
            } else if (to >= 0 && to < g_list->count) {
                SwapItems(sel, to);
                SaveCurrent();
                if (to < g_scr.top)
                    g_scr.top = to;
                else if (to >= g_scr.top + EDIT_VIS)
                    g_scr.top = to - EDIT_VIS + 1;
                ScrollSync(frm, &g_scr, false);
                LstSetSelection(lst, to);
                LstDrawList(lst);
            }
            handled = true;
            break;
        }
        break;

    case menuEvent:
        switch (ev->data.menu.itemID) {
        case mnuAddItem:
            if (AddItems())
                EditSetup(frm, 32000, true);
            handled = true;
            break;
        case mnuRename:
            RenameCurrent(frm);
            handled = true;
            break;
        case mnuCopy:
            CopyCurrent();
            handled = true;
            break;
        case mnuBeam:
            BeamRecord(g_rec);
            handled = true;
            break;
        case mnuDelete:
            if (DeleteCurrent())
                FrmGotoForm(frmMain);
            handled = true;
            break;
        case mnuAbout:
            ShowAbout();
            handled = true;
            break;
        }
        break;

    default:
        break;
    }
    return handled;
}

/* ------------------------------------------------------------------ */
/* Application plumbing                                                */
/* ------------------------------------------------------------------ */

static Boolean ApplicationHandleEvent(EventType *ev)
{
    FormPtr frm;
    UInt16  id;

    if (ev->eType == frmLoadEvent) {
        id = ev->data.frmLoad.formID;
        frm = FrmInitForm(id);
        FrmSetActiveForm(frm);
        switch (id) {
        case frmMain:      FrmSetEventHandler(frm, MainHandler);  break;
        case frmChecklist: FrmSetEventHandler(frm, CheckHandler); break;
        case frmEdit:      FrmSetEventHandler(frm, EditHandler);  break;
        }
        return true;
    }
    return false;
}

static void AppEventLoop(void)
{
    EventType ev;
    UInt16    err;

    do {
        EvtGetEvent(&ev, evtWaitForever);
        if (!SysHandleEvent(&ev))
            if (!MenuHandleEvent(0, &ev, &err))
                if (!ApplicationHandleEvent(&ev))
                    FrmDispatchEvent(&ev);
    } while (ev.eType != appStopEvent);
}

/*
 * Marks the database for HotSync backup so lists and templates are saved
 * to the desktop.  Done on every launch so databases created by 1.0 (which
 * never set the bit) get it too.  These calls exist since Palm OS 1.0.
 */
static void SetBackupBit(DmOpenRef db)
{
    LocalID id;
    UInt16  card, attr;

    if (DmOpenDatabaseInfo(db, &id, NULL, NULL, &card, NULL) != errNone)
        return;
    if (DmDatabaseInfo(card, id, NULL, &attr, NULL, NULL, NULL, NULL,
                       NULL, NULL, NULL, NULL, NULL) != errNone)
        return;
    if (attr & dmHdrAttrBackup)
        return;
    attr |= dmHdrAttrBackup;
    DmSetDatabaseInfo(card, id, NULL, &attr, NULL, NULL, NULL, NULL,
                      NULL, NULL, NULL, NULL, NULL);
}

static Err StartApplication(void)
{
    Boolean created = false;

    g_list = (ListData *)MemPtrNew(sizeof(ListData));
    if (!g_list)
        return memErrNotEnoughSpace;
    MemSet(g_list, sizeof(ListData), 0);

    g_db = DmOpenDatabaseByTypeCreator(DB_TYPE, CREATOR, dmModeReadWrite);
    if (!g_db) {
        if (DmCreateDatabase(0, DB_NAME, CREATOR, DB_TYPE, false) != errNone)
            return DmGetLastErr();
        g_db = DmOpenDatabaseByTypeCreator(DB_TYPE, CREATOR, dmModeReadWrite);
        created = true;
    }
    if (!g_db)
        return DmGetLastErr();

    SetBackupBit(g_db);
    if (created)
        AddStarterTemplate();

    FtrSet(CREATOR, 0, 1);              /* "app is running" marker for beaming */
    RegisterBeaming();
    return errNone;
}

static void StopApplication(void)
{
    FtrUnregister(CREATOR, 0);
    FrmCloseAllForms();
    if (g_db)
        DmCloseDatabase(g_db);
    if (g_list)
        MemPtrFree(g_list);
}

UInt32 PilotMain(UInt16 cmd, void *cmdPBP, UInt16 launchFlags)
{
    Err err;

    switch (cmd) {
    case sysAppLaunchCmdNormalLaunch:
        err = StartApplication();
        if (err != errNone)
            return err;
        FrmGotoForm(frmMain);
        AppEventLoop();
        StopApplication();
        break;

    case sysAppLaunchCmdSyncNotify:
    case sysAppLaunchCmdSystemReset:
        RegisterBeaming();
        break;

    case sysAppLaunchCmdExgReceiveData:
        {
            UInt8   kind;
            UInt32  running = 0;
            Boolean live;

            live = (launchFlags & sysAppLaunchFlagSubCall) &&
                   FtrGet(CREATOR, 0, &running) == errNone && running;
            err = ReceiveBeam((ExgSocketPtr)cmdPBP, live ? g_db : 0, &kind);
            if (live && err == errNone && kind <= KIND_TEMPLATE) {
                g_view = kind;
                if (FrmGetFormId(FrmGetActiveForm()) == frmMain)
                    FrmUpdateForm(frmMain, frmRedrawUpdateCode);
            }
        }
        break;

    default:
        break;
    }
    return errNone;
}
