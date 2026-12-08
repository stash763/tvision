/*------------------------------------------------------------*/
/* filename -       hardwwin.cpp                              */
/*                                                            */
/* function(s)                                                */
/*                  THardwareInfo for a Win32 window: the     */
/*                  screen is a client area painted from this */
/*                  file's shadow, the keyboard and mouse are */
/*                  window messages, and the wait is          */
/*                  MsgWaitForMultipleObjects                 */
/*------------------------------------------------------------*/
/*
 * A windowed front for the classic layer, in the shape atuipm proved on OS/2:
 * one translation unit answers THardwareInfo's members for a window instead of
 * a console, an application compiled once for every front draws into it without
 * knowing, and a message loop stands where ReadConsoleInput used to be.
 *
 * Which front an image has is decided by the marker ATUI_WINUI, and by the
 * marker alone -- see hardware.h, where the same mark switches off the console
 * bodies this compiler would otherwise inline.  It is a build-wide mark, not
 * this file's own, because the choice is written in a header every translation
 * unit reads: an image with one TU compiled without it would hold an inline
 * console call that no windowed driver is ever asked to satisfy.  Exactly one
 * hardware front goes into a link, so a windowed build leaves hardwrvr.cpp out
 * and a console build leaves this file out (tools/bcc/bcc-run.sh gui-build does
 * the pair for Windows, as tools/os2/build.cmd :pmlib does for OS/2).
 *
 * Which is also why this file is in tvision/source/winui rather than alongside
 * the front it replaces: every build of this layer globs tvision/source/tvision
 * and links what it finds, so a second front written into that directory is in
 * every image, including the console one, where it collides with hardwrvr.cpp
 * over the THardwareInfo statics.  Measured as a Linux configure picking it up
 * for a g++ target.  tvision/source/CMakeLists.txt removes it from that glob for
 * the same reason the OS/2 PM driver put itself in tools/os2.  What the two
 * fronts share -- the key tables -- stays in classic/hardwrvr.cpp's directory and
 * is read through keycvt.h with a -I, rather than the header moving for the sake
 * of one include line.
 *
 * What this file knows because it measured, rather than because a manual said
 * so.  The probe is tools/bcc/probe_winui.cpp, driven by gui-probe.
 *
 *   - A cell is whatever the platform's fixed font says it is, so geometry comes
 *     from GetTextMetrics and is never assumed.  Measured through this driver's
 *     own window, on both platforms: Wine answers Courier 8x13 and the Windows
 *     10 box answers Fixedsys 8x15, from the same binary and the same request,
 *     and the two grids differ accordingly.  A driver that hardcoded a cell or a
 *     grid would be wrong on one of them, which is the whole reason the number is
 *     asked for rather than known.
 *   - BC5's Win32 TEXTMETRIC is the Windows 3.1 structure, with no tmFaceName:
 *     ask GetTextFace for the name.
 *   - WM_KEYDOWN's wParam is the virtual key and the hardware scan code is in
 *     lParam bits 16..23 -- the same set-1 code the console reports in
 *     INPUT_RECORD.uKeyEvent.wVirtualScanCode, which is why this front converts
 *     with tvision's own tables (keycvt.h) and answers a keystroke exactly as
 *     hardwrvr.cpp does.
 *   - The character has to come from WM_CHAR and cannot be rebuilt from key
 *     events: the probe injected Unicode and it arrived as virtual key 0xE7 with
 *     scan code 0, so a driver deriving the character from keys would be
 *     inventing it.  WM_SYSCHAR is the Alt channel.  That is what the one-deep
 *     stash below is for -- WM_KEYDOWN says which key, the WM_CHAR that follows
 *     it in the same queue says what it typed, and neither alone is a key event.
 *   - MsgWaitForMultipleObjects is in this SDK and works (measured: 258 after
 *     47 ms of a 50 ms timeout).  A windowed front cannot block in a console
 *     read, so it is the primitive waitForEvents is built from -- and the queue
 *     has to be drained before it waits, because it wakes for messages that
 *     arrive while it waits, not for ones that were already there.
 *   - This header set carries ExtTextOutW but not CreateSolidCaret, and not
 *     WM_MOUSEWHEEL: CreateCaret with a null bitmap is the documented solid
 *     block, and the wheel's message number is one the driver has to supply
 *     because these headers are older than the hardware (both measured as
 *     "undefined symbol" from the compiler).  The things the status band needed
 *     are all here -- WM_CTLCOLORSTATIC, SS_ENDELLIPSIS, DEFAULT_GUI_FONT,
 *     COLOR_3DFACE -- and two facts about them are worth the same note: the
 *     parent answers WM_CTLCOLORSTATIC for a child static, so the band's colors
 *     are this file's to choose, and a child window takes the mouse messages
 *     over its own pixels, which is what keeps a click on the band from arriving
 *     in the grid as a click on the last row (both seen on the window rather
 *     than read off documentation).
 *
 * Honest gaps, each saying so in the code rather than being silently absent: a
 * video-mode request is answered by the grid the window already has, and the
 * cross-thread half of interruptEventWait is the API's claim, not a measured one.
 * A resize does reach the application -- see applyClientSize -- and so does the
 * clipboard, both measured on two hosts.
 */

#if defined( __FLAT__ ) && defined( ATUI_WINUI )

#define Uses_TKeys
#define Uses_TEvent
#define Uses_TScreen        // TDisplay: getScreenMode answers with its constants
#define Uses_THardwareInfo
#define Uses_TProgram       // tv.h takes this as the word that opens app.h, and
                            // app.h is where resizeScreen lives -- the application
                            // half of every size change (as in hardwspm.cpp)
#define Uses_TSystemError
#include <tvision/tv.h>     // and windows.h through compat's header, which is the
                            // include order every front in this tree uses

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

#include "keycvt.h"         // the four scan-code tables: one copy, every front
#include "tui/pmdialogs.h"  // the dialog kit: gPmDialogs, pmDialogsInstall()

enum
    {
    kDefCols        = 80,
    kDefRows        = 25,
    kDefaultAttr    = 0x07,     // light grey on black: the cell a screen starts with

    kMinCols        = 20,       // below this the status line and the prompt start
    kMinRows        = 6,        //   eating each other, so the grid stops here too
    kMaxCols        = 255,
    kMaxRows        = 150,

    kCellWMin       = 2,        // a font measurement outside these is not a cell
    kCellWMax       = 64,       //   and the window is not a screen
    kCellHMin       = 4,
    kCellHMax       = 64,

    /* The status band's sentence, in bytes: hardwspm.cpp's gStatusText is 256 and
     * the kit's status() hands over one composed line: provider, model, the
     * permission mode and the Ctrl-T hint, which fits with room.  Same number
     * on both fronts on
     * purpose: the same string arrives at either. */
    kStatusMax      = 256,

    kRunMax         = 240,      // cells in one ExtTextOut: a longer run is drawn
                                //   in pieces, which keeps the wide buffer small
    kKeyQueue       = 32,       // keystrokes held between the pump and the drain
    kMouseQueue     = 16,

    kQuitForceMs    = 5000,     // how long a closed window waits for the
                                //   application to obey the injected Alt-X
    kPumpMax        = 512,      // messages taken in one batch -- see pumpMessages
    kKeyLogMax      = 20,       // keystrokes described in the log

    /* The wheel.  BC5's Win32 winuser.h does not have WM_MOUSEWHEEL (measured:
     * the compiler calls it an undefined symbol), although another header in the
     * same installation does have the name -- the installation's 32-bit headers
     * are older than the hardware.  0x020A is Microsoft's value, and it is what
     * a Windows with a wheel driver delivers, so this is a name the driver has
     * to supply rather than a message that does not exist. */
    kWMMouseWheel   = 0x020A,
    };

/* Win32 state.
 *
 * None of it is a console's: what this front needs is a window, a font and a
 * device context.  What tvision asks about -- the grid, the caret, what is on
 * screen -- is kept here, because a window is a lossy place to read it back
 * from.  The shadow is therefore the truth and the window a rendering of it,
 * which is also what makes a paint idempotent: draw from the shadow, as often as
 * the window manager asks, without needing to remember why.
 */

static HINSTANCE          gInstance   = 0;
static HWND               gWin        = 0;
static HFONT              gFont       = 0;    // selected in every paint
static Boolean            gWinUp      = False;
static Boolean            gFocused    = False;

static int                gCellW      = 8;    // from the font, never from a table
static int                gCellH      = 15;
/* The grid this front answers with, and the only copy of that answer that
 * matters: getScreenCols and getScreenRows below return these, and the console
 * version of those inlines -- which read sbInfo -- is switched off by
 * ATUI_WINUI, so sbInfo is written here for the header's sake and never read.
 * Anything that changes the size changes these two, in one place. */
static ushort             gCols       = kDefCols;
static ushort             gRows       = kDefRows;

/* The status band: the kit's status() (src/tui/pmdialogs.h) along the floor of
 * the window.  hardwspm.cpp's shape -- a window of its own under the grid, not a
 * row inside it -- which is what gBandH is for: the band's pixels are taken off
 * the client area before the grid is counted, so a band never costs a row of
 * transcript and no part of the grid is ever hidden behind the band.  The text
 * lives here rather than only in the window's title store, following
 * hardwspm.cpp's reason: the paint and the kit both read this buffer, with no
 * window-manager semantics in between. */
static HWND               gStatusWnd  = 0;
static int                gBandH      = 0;    // px the band owns; 0 until measured
static HFONT              gUiFont     = 0;    // the band's font, not the cell's
static HBRUSH             gBandBrush  = 0;    // the frame's own color, see WM_CTLCOLORSTATIC
static char               gStatusText[ kStatusMax ] = "atui";

/* The shadow: what the application last drew.  Two byte arrays, as on the OS/2
 * front, because that is the shape of a cell in video memory and it keeps a
 * paint from unpacking a 16-bit cell per pixel. */
static uchar             *gShadowCh   = 0;
static uchar             *gShadowAttr  = 0;
static uchar             *gDirty       = 0;
static ushort             gShadowCols = 0;
static ushort             gShadowRows = 0;
static unsigned long      gDirtyCount = 0;

// The caret: as the application asked for it, and as the window has it.
static int                gCaretX     = 0;
static int                gCaretY     = 0;
static Boolean            gCaretOn    = False;
static Boolean            gCaretMade  = False;

// The queues: the window procedure fills them, the getters drain them.
static TEvent             gKeyQueue[ kKeyQueue ];
static int                gKeyHead    = 0;
static int                gKeyCount   = 0;
static MouseEventType     gMouseQueue[ kMouseQueue ];
static int                gMouseHead  = 0;
static int                gMouseCount = 0;
static uchar              gButtons    = 0;    // tvision's mb* bits, held between events

/* WM_KEYDOWN and its WM_CHAR are two messages for one key event, and they
 * arrive back to back in the queue.  One deep is enough to join them: the stash
 * holds the key until either its character or the end of the batch makes it an
 * event, so a key can never sit here unnoticed. */
static Boolean            gStashValid = False;
static ushort             gStashVk    = 0;
static uchar              gStashScan  = 0;
static ushort             gStashState = 0;

static Boolean            gClosed     = False;
static Boolean            gQuitSent   = False;
static unsigned long      gClosedMs   = 0;
static Boolean            gInterrupt  = False;

// Counters, because "it paints" is a claim and these are the evidence for it.
static unsigned long      gPaints     = 0;
static unsigned long      gRuns       = 0;
static unsigned long      gWaits      = 0;
static unsigned long      gKeysIn     = 0;
static int                gKeysLogged = 0;

static FILE              *gLog        = 0;

//
// The log.
//

/* A windowed image has no console to talk into -- the same situation atuipm is
 * in, and the same answer: a file beside the program.  Short name, for two
 * reasons.  It is the name a 16-bit build of this file would get anyway, since a
 * 16-bit program's file names are truncated to 8.3 (measured, WINDOWS_PORT.md);
 * and the first wrong conclusion in this port's history was a log written under
 * one name and looked for under another. */
static void openLog()
{
    if( gLog == 0 )
        gLog = fopen( "hardwwin.log", "w" );
}

/* The log, and the frame window: the two things the driver's other translation
 * unit is allowed to ask for.
 *
 * The dialog unit (dialogs.cpp) needs the frame to own its dialogs -- an owner
 * is what keeps a dialog above the screen it belongs to and disables the frame
 * behind it -- and needs to write into the one log, because a dialog's evidence
 * has to interleave with the driver's to be read at all: "the box was open when
 * this resize arrived" is a sentence about two files and belongs in one place.
 *
 * All of them are extern "C" with a winui prefix, which is how hardwspm.cpp and
 * pmdlg.cpp say the same thing to each other (pmFrameWindow, and one log file
 * between them); a C++ name would work here, where the two objects are always
 * linked together, and does not buy anything the C name does not.
 *
 * What is on offer, at the time of writing: the log, the frame, the message
 * trace, the two code-page conversions both ways, and winuiStatusKit -- the last
 * one running the other way, a kit entry point this file implements for
 * dialogs.cpp's table. */
extern "C" void winuiLog( const char *fmt, ... )
{
    va_list ap;

    if( gLog == 0 )
        return;
    va_start( ap, fmt );
    vfprintf( gLog, fmt, ap );
    va_end( ap );
    fflush( gLog );
}

extern "C" HWND winuiFrameWindow( void )
{
    return gWin;
}

/* A trace of the frame's own messages, on while a native dialog is up.  It
 * exists because a modal box that dismisses itself is the hardest thing in this
 * file to diagnose: the box's messages belong to the system's dialog procedure
 * and never come here, but the frame's do -- and an owner window that loses its
 * window loses the dialog with it.  With the flag set, every message the frame
 * is asked about goes in the log, which is how "who closed it" becomes a line
 * rather than a theory.  Gated by the dialog unit rather than always on, because
 * a driver that logs every paint is a driver whose log nobody reads. */
static int gTraceFrame = 0;

extern "C" void winuiTraceFrameMessages( int on )
{
    gTraceFrame = on;
}

/* A NUL-terminated string of the application's text into wide characters, for the
 * dialog unit.
 *
 * The reason is measured rather than stylistic: an A call reads bytes with the
 * machine's ANSI page, so a control filled with the application's text shows that
 * page's glyphs, while the grid the dialog is sitting in front of is painted from the
 * same bytes as CP437.  On the Windows 10 target -- ANSI 1252, OEM 437 -- a list row
 * containing byte 0x80 came back as U+20AC, a euro sign, where code page 437 answers
 * U+00C7, a C-cedilla, which is what the painting above it puts on the screen.
 * Painting avoids the mismatch by converting itself and calling the W function (see
 * cellsToWide), and a dialog has to do exactly the same to agree with the screen it
 * belongs to.
 *
 * The code page lives here, in the driver, because "what code page is this text in"
 * is a question the front answers and not each dialog: 437 is what the tvision buffer
 * holds, which is what the application's strings are handed to tvision as, so the
 * dialog and the menu bar are fed from the same source and get the same reading.
 * Should the application ever carry real UTF-8, that has to be settled where the grid
 * is fed too, and it will be one conversion rather than two here.
 *
 * Truncation is spoken for rather than silent.  CP437 is single-byte, so a byte count
 * is the width of the string it came from and "did not fit" is a comparison the code
 * can honestly make. */
extern "C" int winuiTextToWide( const char *text, WCHAR *wide, int maxWide )
{
    static int sWarned = 0;
    const int len = text != 0 ? (int) strlen( text ) : 0;
    int n;

    if( maxWide <= 0 )
        return 0;

    if( len == 0 )
        {
        wide[ 0 ] = 0;
        return 0;
        }

    n = MultiByteToWideChar( 437, 0, (LPCSTR) text, len, wide, maxWide - 1 );
    if( n == 0 )
        {
        if( sWarned < 3 )
            {
            ++sWarned;
            winuiLog( "text: code page 437 unavailable, error %lu: widening bytes as-is\n",
                      (unsigned long) GetLastError() );
            }
        for( n = 0; n < len && n < maxWide - 1; ++n )
            wide[ n ] = (WCHAR) (unsigned char) text[ n ];
        }
    wide[ n ] = 0;

    if( n < len )
        winuiLog( "text: %d of %d byte(s) did not fit in %d wide characters, truncated\n",
                  len - n, len, maxWide );
    return n;
}

/* Wide characters back into the application's text, the direction a dialog needs
 * when the user has just typed into one of its fields.
 *
 * Reading a field through an A call would hand back the ANSI page's reading of what
 * the user typed, which is the same mismatch on the way out that winuiTextToWide
 * prevents on the way in.  What is new in this direction is that the text can contain
 * a character CP437 has no byte for -- pasted from a document, or typed with a
 * keyboard the front has no business guessing -- and the grid this text is destined
 * for could not draw that either.
 *
 * So: convert with a question mark standing in for anything that cannot be
 * represented, and ask the system afterwards whether it had to.  The alternative,
 * dropping the whole field because one character of it is unrepresentable, turns a
 * paste into a lost setting; and a name that arrives as `mod?l` at least says where it
 * came from.
 *
 * The asking is the part that was assumed.  A first version treated a zero return as
 * "something did not map" and logged then -- and on the first run through, an
 * unrepresentable character arrived, came back as '?', and produced no log line at
 * all, because `WideCharToMultiByte` substitutes the default character and returns
 * success.  It fails only with WC_NO_BEST_FIT_CHARS, or on a bad argument.  So the
 * truth is in the last parameter, not the return value: pass a flag and read it, which
 * is what the code does now and what the harness's paste test measures (the é case
 * leaves it clear and the U+4E2D case sets it). */
extern "C" int winuiWideToText( const WCHAR *wide, char *text, int maxBytes )
{
    static int sWarned = 0;
    const int len = wide != 0 ? (int) wcslen( wide ) : 0;
    BOOL usedDefault = FALSE;
    const char question = '?';
    int n;

    if( maxBytes <= 0 )
        return 0;

    if( len == 0 )
        {
        text[ 0 ] = 0;
        return 0;
        }

    n = WideCharToMultiByte( 437, 0, wide, len, text, maxBytes - 1,
                             &question, &usedDefault );
    if( n == 0 )
        {
        if( sWarned < 3 )
            {
            ++sWarned;
            winuiLog( "text: code page 437 refused the string, error %lu:"
                      " widening characters as-is\n",
                      (unsigned long) GetLastError() );
            }
        for( n = 0; n < len && n < maxBytes - 1; ++n )
            text[ n ] = (char) (unsigned short) wide[ n ];
        }
    else if( usedDefault )
        {
        if( sWarned < 3 )
            {
            ++sWarned;
            winuiLog( "text: some character(s) of %d are not in code page 437:"
                      " wrote ? for them\n", len );
            }
        }
    text[ n ] = 0;

    if( n < len )
        winuiLog( "text: %d of %d character(s) did not fit in %d bytes, truncated\n",
                  len - n, len, maxBytes );
    return n;
}

//
// Colour.
//

/* The sixteen colours a text-mode cell means, indexed by the attribute's two
 * nibbles.  These are the values a Win32 console resolves the same attribute
 * bits to -- BACKGROUND_RED..INTENSITY and their foreground twins are the same
 * sixteen by construction -- so a cell painted here and the same cell painted by
 * the console front are the same colour.  That is the point of a second front:
 * the application's palette work is not redone per window system.
 *
 * 0x08..0x0F are the bright set rather than a copy of the first eight, because
 * that is what an adapter shows for INTENSITY. */
static const unsigned long kPalette[ 16 ] =
    {
    RGB( 0, 0, 0 ),     RGB( 0, 0, 170 ),   RGB( 0, 170, 0 ),     RGB( 0, 170, 170 ),
    RGB( 170, 0, 0 ),   RGB( 170, 0, 170 ), RGB( 170, 85, 0 ),    RGB( 170, 170, 170 ),
    RGB( 85, 85, 85 ),  RGB( 85, 85, 255 ), RGB( 85, 255, 85 ),   RGB( 85, 255, 255 ),
    RGB( 255, 85, 85 ), RGB( 255, 85, 255 ),RGB( 255, 255, 85 ),  RGB( 255, 255, 255 ),
    };

//
// The shadow.
//

static size_t shadowCells()
{
    return (size_t) gShadowCols * gShadowRows;
}

static void forgetScreen()
{
    memset( gShadowCh, ' ', shadowCells() );
    memset( gShadowAttr, kDefaultAttr, shadowCells() );
    memset( gDirty, 1, shadowCells() );
    gDirtyCount = shadowCells();
}

static Boolean ensureShadow()
{
    /* The size is computed before the shadow's own dimensions are updated, and
     * that order is not a style point: the first version of this function asked
     * shadowCells() for a size while the shadow still described the grid it did
     * not have yet, which on the first call is zero.  `new uchar[0]` succeeds,
     * the memset that follows writes a screen's worth of bytes past it, and the
     * crash shows up pages later inside somebody else's allocation -- measured,
     * as a write fault in tvision with nothing in the driver's log to point at. */
    const size_t cells = (size_t) gCols * gRows;

    if( gShadowCh != 0 && gShadowCols == gCols && gShadowRows == gRows )
        return True;

    delete[] gShadowCh;
    delete[] gShadowAttr;
    delete[] gDirty;
    gShadowCh = new uchar[ cells ];
    gShadowAttr = new uchar[ cells ];
    gDirty = new uchar[ cells ];
    gShadowCols = gCols;
    gShadowRows = gRows;
    if( gShadowCh == 0 || gShadowAttr == 0 || gDirty == 0 )
        return False;
    forgetScreen();
    return True;
}

static Boolean cellIsCurrent( ushort x, ushort y, const CHAR_INFO &cell )
{
    const size_t at = (size_t) y * gShadowCols + x;
    return (Boolean) (gShadowCh[ at ] == (uchar) cell.Char.AsciiChar
                      && gShadowAttr[ at ] == (uchar) ( cell.Attributes & 0xFF ));
}

static void rememberCell( ushort x, ushort y, const CHAR_INFO &cell )
{
    const size_t at = (size_t) y * gShadowCols + x;
    if( !gDirty[ at ] )
        {
        gDirty[ at ] = 1;
        ++gDirtyCount;
        }
    gShadowCh[ at ] = (uchar) cell.Char.AsciiChar;
    gShadowAttr[ at ] = (uchar) ( cell.Attributes & 0xFF );
}

//
// Painting.
//

/* The cell bytes are CP437, and the reason is the box-drawing range: 0xB0..0xDF
 * are the light and heavy lines every frame is built from, and they mean that
 * only in the OEM set.  A Win32 text call would read the same bytes as the
 * machine's ANSI code page and draw accented letters where a frame corner
 * belongs, so a run is converted to wide characters and drawn with ExtTextOutW.
 *
 * The conversion can fail, since it needs the code page available.  A visible
 * placeholder and one log line is the honest answer; silence and a guess at
 * another code page are not. */
static int cellsToWide( const uchar *ch, int len, WCHAR *wide )
{
    static int sWarned = 0;
    const int n = MultiByteToWideChar( 437, 0, (LPCSTR) ch, len, wide, len );
    int i;

    if( n > 0 )
        return n;
    if( sWarned < 3 )
        {
        ++sWarned;
        winuiLog( "paint: code page 437 unavailable, error %lu: drawing bytes as-is\n",
                (unsigned long) GetLastError() );
        }
    for( i = 0; i < len; ++i )
        wide[ i ] = (WCHAR) ch[ i ];
    return len;
}

static void paintWindow( HWND hWnd, HDC dc )
{
    RECT client;
    uchar runCh[ kRunMax ];
    WCHAR runWide[ kRunMax ];
    HFONT oldFont = 0;
    ushort y;

    GetClientRect( hWnd, &client );

    /* Every pixel of the client area is either a cell or the leftover strip
     * beside the last column and below the last row.  Filling first is what
     * stops that strip from showing whatever was behind the window, which reads
     * exactly like corruption -- the probe found that out in the useful order. */
    SetBkColor( dc, RGB( 0, 0, 0 ) );
    ExtTextOut( dc, 0, 0, ETO_OPAQUE, &client, 0, 0, 0 );

    if( gFont != 0 )
        oldFont = (HFONT) SelectObject( dc, gFont );

    /* The GDI caret is an inversion laid over the window, so text arriving under
     * it leaves inverted pixels behind when its own ink does not cover them: the
     * residue the OS/2 front documents for its caret (hardwspm.cpp's flushScreen,
     * with the box's screenshot behind it).  One pair of calls around the whole
     * paint serves the same end here. */
    if( gCaretOn && gFocused )
        HideCaret( hWnd );

    for( y = 0; y < gShadowRows; ++y )
        {
        const size_t line = (size_t) y * gShadowCols;
        ushort x = 0;

        while( x < gShadowCols )
            {
            const uchar attr = gShadowAttr[ line + x ];
            const ushort first = x;
            RECT rc;
            int len = 0;

            /* One call per run of equal attribute: the attribute decides both
             * colours, so a run is the smallest thing that can be drawn without
             * changing GDI state per glyph. */
            while( x < gShadowCols && len < kRunMax
                   && gShadowAttr[ line + x ] == attr )
                {
                runCh[ len++ ] = gShadowCh[ line + x ];
                ++x;
                }
            SetTextColor( dc, kPalette[ attr & 0x0F ] );
            SetBkColor( dc, kPalette[ (attr >> 4) & 0x0F ] );
            rc.left = (LONG) first * gCellW;
            rc.top = (LONG) y * gCellH;
            rc.right = (LONG) ( first + len ) * gCellW;
            rc.bottom = (LONG) ( y + 1 ) * gCellH;
            ExtTextOutW( dc, rc.left, rc.top, ETO_OPAQUE, &rc, runWide,
                         cellsToWide( runCh, len, runWide ), 0 );
            ++gRuns;
            }
        }

    if( gCaretOn && gFocused )
        ShowCaret( hWnd );
    if( oldFont != 0 )
        SelectObject( dc, oldFont );
    ++gPaints;
}

//
// The caret.
//

/* A text cell's caret is a block the size of a cell.  CreateCaret with a null
 * bitmap is the documented solid block; this header set has no CreateSolidCaret
 * macro (measured), so this is the API rather than its abbreviation. */
static void makeCaret()
{
    if( gWin == 0 || !gFocused )
        return;
    if( !gCaretMade )
        {
        if( CreateCaret( gWin, 0, gCellW, gCellH ) != 0 )
            gCaretMade = True;
        else
            winuiLog( "caret: CreateCaret failed, error %lu\n",
                    (unsigned long) GetLastError() );
        }
    SetCaretPos( gCaretX * gCellW, gCaretY * gCellH );
    if( gCaretOn && gCaretMade )
        ShowCaret( gWin );
}

static void dropCaret()
{
    if( gCaretMade )
        {
        HideCaret( gWin );
        DestroyCaret();
        gCaretMade = False;
        }
}

//
// The grid, and the window that holds it.
//

/* One font, measured.  SYSTEM_FIXED_FONT is what the probe measured -- Courier
 * 8x13 through Wine, Fixedsys 8x15 on the Windows 10 box -- and it is the family
 * that carries the OEM glyphs a CP437 cell needs.
 *
 * Measured into locals and believed only inside the limits, because a cell of
 * zero width is a division by zero two calls later and a cell of a thousand is
 * not a screen: a driver that trusts a font metric has to say what it did not
 * believe.  The face name is asked for rather than assumed because this
 * TEXTMETRIC is the Windows 3.1 structure and has no name in it. */
static void measureFont( HWND hWnd )
{
    HDC dc = GetDC( hWnd );
    TEXTMETRIC tm;
    char face[ LF_FACESIZE ];
    int w = gCellW, h = gCellH;

    gFont = (HFONT) GetStockObject( SYSTEM_FIXED_FONT );
    SelectObject( dc, gFont );
    face[ 0 ] = 0;
    GetTextFace( dc, sizeof face, face );
    if( GetTextMetrics( dc, &tm ) )
        {
        w = tm.tmAveCharWidth;
        h = tm.tmHeight;
        winuiLog( "font: %s %dx%d (ave %d, height %d, pitch 0x%02X, charset %d)\n",
                face, w, h, tm.tmAveCharWidth, tm.tmHeight, tm.tmPitchAndFamily,
                tm.tmCharSet );
        }
    else
        winuiLog( "font: GetTextMetrics failed, error %lu\n",
                (unsigned long) GetLastError() );
    ReleaseDC( hWnd, dc );

    if( w < kCellWMin || w > kCellWMax || h < kCellHMin || h > kCellHMax )
        {
        winuiLog( "font: %dx%d is not a cell; keeping %dx%d\n", w, h, gCellW, gCellH );
        return;
        }
    gCellW = w;
    gCellH = h;
}

/* The band's font, and how tall the band has to be to hold one line of it.
 *
 * DEFAULT_GUI_FONT rather than the cell font, because the band is not the grid:
 * it is the sentence the window wears, and hardwspm.cpp's band is drawn in its
 * toolkit's UI font at the height of its menu strip.  Measured rather than
 * borrowed from Microsoft's documentation, for the reason the cell font is:
 * 8x15 here and 8x13 under Wine was the whole lesson.  SM_CYMENU is logged
 * alongside and not used -- it is the height PM's band takes (SV_CYMENU), and on
 * the first run on a machine it is worth knowing whether the two agree.  The
 * measurement is believed only within the cell's own limits, because a band of
 * zero height is a status line nobody can read and one of a thousand pixels is
 * not a band. */
static void measureStatusBand( void )
{
    HDC dc = GetDC( 0 );
    TEXTMETRIC tm;
    HFONT old;
    int h = 0;        // the measurement, kept as measured even when it is refused
    int band;

    gUiFont = (HFONT) GetStockObject( DEFAULT_GUI_FONT );
    old = (HFONT) SelectObject( dc, gUiFont );
    if( GetTextMetrics( dc, &tm ) != 0 )
        h = tm.tmHeight;
    SelectObject( dc, old );
    ReleaseDC( 0, dc );

    if( h < kCellHMin || h > kCellHMax )
        {
        winuiLog( "status: UI font %d high is not a band; using the cell's %d\n",
                h, gCellH );
        band = gCellH;
        }
    else
        band = h;
    gBandH = band;
    winuiLog( "status: band %d px (UI font %d high, menu strip %d)\n",
            gBandH, h, (int) GetSystemMetrics( SM_CYMENU ) );
}

/* The band's text, from this front's code page into the window.  Everything the
 * band shows has been through winuiTextToWide for the reason in that function:
 * the application writes CP437 and a SetWindowTextA would have the window
 * manager read it as the ANSI page. */
static void showStatusText( void )
{
    WCHAR wide[ kStatusMax * 2 ];
    int n;

    if( gStatusWnd == 0 )
        return;
    n = winuiTextToWide( gStatusText, wide, (int) (sizeof wide / sizeof wide[0]) - 1 );
    if( n < 0 )
        return;
    wide[ n ] = 0;
    if( SetWindowTextW( gStatusWnd, wide ) == 0 )
        winuiLog( "status: SetWindowTextW failed, error %lu\n",
                (unsigned long) GetLastError() );
}

/* Where the band goes: the client's whole width, docked to its bottom edge.
 * hardwspm.cpp's shape: the frame gives the status strip its height and the
 * client area the rest, so the grid's leftover pixels -- the strip below the
 * last row when the height is not a whole number of cells -- fall between the
 * grid and the band rather than under the band, where they read as part of the
 * window's frame.  Measured the other way first, flush under the last row, and
 * the 2 px of a 760x418 client showed as a dark line under the strip. */
static void positionStatusBand( LONG clientW, LONG clientH )
{
    static LONG gBandY = -1;      // the last place it was put, for the log alone

    if( gStatusWnd == 0 )
        return;
    if( MoveWindow( gStatusWnd, 0, clientH - gBandH, clientW, (LONG) gBandH, True ) == 0 )
        {
        winuiLog( "status: MoveWindow failed, error %lu\n",
                (unsigned long) GetLastError() );
        return;
        }
    if( clientH - gBandH != gBandY )
        {
        gBandY = clientH - gBandH;
        winuiLog( "status: band docked at y=%ld, %d px, %ld wide\n",
                gBandY, gBandH, (long) clientW );
        }
}

/* The band itself: a static, a child of the frame, outside the grid.
 * SS_ENDELLIPSIS because the composed line is longer than a narrow window and
 * cutting it with an ellipsis is what a status bar does; the whole sentence is
 * in the log either way, which is where a measurement of it comes from. */
static void makeStatusBand( HWND parent )
{
    gStatusWnd = CreateWindowExW( 0, L"STATIC", 0,
                                  WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
                                  0, 0, 0, 0, parent, 0, gInstance, 0 );
    if( gStatusWnd == 0 )
        {
        winuiLog( "status: no band, error %lu: the kit's words go to the log only\n",
                (unsigned long) GetLastError() );
        return;
        }
    gBandBrush = CreateSolidBrush( GetSysColor( COLOR_3DFACE ) );
    SendMessageW( gStatusWnd, WM_SETFONT, (WPARAM) gUiFont, TRUE );
    showStatusText();
}

/* The kit's status(), declared for dialogs.cpp's table the way
 * hardwspm.cpp's pmStatusKit is declared for pmdlg.cpp's: replace the whole
 * line, and the band shows the new one.  Logged as well as shown, because the
 * band cuts what does not fit and a measurement of what the application said
 * cannot be taken from a cut-off string. */
extern "C" void winuiStatusKit( const char *text )
{
    if( text == 0 )
        return;
    strncpy( gStatusText, text, kStatusMax - 1 );
    gStatusText[ kStatusMax - 1 ] = 0;
    winuiLog( "status: [%s]\n", gStatusText );
    showStatusText();
}

/* How many whole cells a client area of w by h covers, with the limits applied.
 * Split out of measureGrid so a caller can ask what a size would mean before
 * deciding to commit to it -- which is what applyClientSize does before it moves
 * the grid, reallocates the shadow and tells the application.
 *
 * The band comes off the height first: the rows are what is left after it, so a
 * window that grows by the height of one row either gains a row of transcript or
 * stays the same, and never has its last row hidden. */
static void gridFor( int w, int h, ushort *cols, ushort *rows )
{
    int c = w / gCellW;
    int r = ( h - gBandH ) / gCellH;

    if( c < kMinCols )
        c = kMinCols;
    if( r < kMinRows )
        r = kMinRows;
    if( c > kMaxCols )
        c = kMaxCols;
    if( r > kMaxRows )
        r = kMaxRows;
    *cols = (ushort) c;
    *rows = (ushort) r;
}

/* How big the grid is: as much of the client area as whole cells cover.  The
 * leftover strip is not a cell, is not painted as one, and belongs to the
 * window. */
static void measureGrid( HWND hWnd )
{
    RECT rc;

    GetClientRect( hWnd, &rc );
    gridFor( rc.right - rc.left, rc.bottom - rc.top, &gCols, &gRows );
}

/* A size change the application can see.
 *
 * The order is the PM front's (hardwspm.cpp's resize), and each step is there
 * because something downstream reads the one before it: work out the grid the new
 * client area actually holds, retell the driver, reallocate the shadow to match,
 * and only then tell tvision -- resizeScreen allocates the application's screen
 * buffer from the hardware layer's numbers, so a grid that has not been retold
 * yet buys a buffer of the wrong size; and the redraw it does writes cells
 * through screenWrite, which must land in the new shadow rather than the freed
 * one.
 *
 * WM_SIZE also arrives during CreateWindow, before there is an application, so
 * the null test is the normal case for a window's first size rather than
 * defensive padding. */
static void applyClientSize( LONG clientW, LONG clientH )
{
    ushort cols, rows;

    gridFor( clientW, clientH, &cols, &rows );
    if( cols == gCols && rows == gRows )
        return;

    winuiLog( "resize: grid %dx%d -> %dx%d in a %ldx%ld client\n",
            (int) gCols, (int) gRows, (int) cols, (int) rows,
            (long) clientW, (long) clientH );

    gCols = cols;
    gRows = rows;
    ensureShadow();

    if( TProgram::application != 0 )
        TProgram::application->resizeScreen( gCols, gRows );

    /* The caret's cell may simply have stopped existing.  Clamping it keeps
     * SetCaretPos inside the client area, which a caret at a cell the window no
     * longer has would not. */
    if( gCaretX >= gCols )
        gCaretX = gCols - 1;
    if( gCaretY >= gRows )
        gCaretY = gRows - 1;
    if( gCaretX < 0 )
        gCaretX = 0;
    if( gCaretY < 0 )
        gCaretY = 0;
    if( gCaretMade )
        SetCaretPos( gCaretX * gCellW, gCaretY * gCellH );

    /* And every pixel of the window is out of date: a grow in particular exposes
     * a strip no cell covers, and asking for the whole client area is the honest
     * request.  The paint follows on the next pump, from the shadow, which now
     * holds what the application redrew. */
    if( gWin != 0 )
        InvalidateRect( gWin, 0, True );
}

/* ATUI_COLS and ATUI_ROWS override the grid, as on the PM front, so a fixed
 * grid can be asked for without changing the window's size policy.  They are
 * read before the window is built, so that the window can be sized to them:
 * sizing the window first and the grid afterwards leaves the two disagreeing
 * about how much screen there is. */
static void applyEnvGrid()
{
    const char *env = getenv( "ATUI_COLS" );

    if( env != 0 )
        {
        const int n = atoi( env );
        if( n >= kMinCols && n <= kMaxCols )
            gCols = (ushort) n;
        /* Refusing an explicit request out loud.  Silently keeping the default
         * is how "I set ATUI_COLS=250 and nothing happened" becomes an hour. */
        else
            winuiLog( "ATUI_COLS=%d is not between %d and %d: keeping %d\n",
                    n, kMinCols, kMaxCols, (int) gCols );
        }
    env = getenv( "ATUI_ROWS" );
    if( env != 0 )
        {
        const int n = atoi( env );
        if( n >= kMinRows && n <= kMaxRows )
            gRows = (ushort) n;
        else
            winuiLog( "ATUI_ROWS=%d is not between %d and %d: keeping %d\n",
                    n, kMinRows, kMaxRows, (int) gRows );
        }
}

//
// The event queues.
//

static void queueKey( const TEvent &event )
{
    if( gKeyCount == kKeyQueue )
        {
        /* Full queue: the oldest key goes.  Dropping a keystroke is bad, and
         * dropping one quietly is worse, so it says so a few times without
         * filling the log at typing speed. */
        static int sFull = 0;
        if( sFull < 3 )
            {
            ++sFull;
            winuiLog( "keys: queue full, oldest dropped\n" );
            }
        gKeyHead = (gKeyHead + 1) % kKeyQueue;
        --gKeyCount;
        }
    if( gKeysLogged < kKeyLogMax )
        {
        ++gKeysLogged;
        /* What the application is told, in the same breath as what the platform
         * sent: the three numbers each side of the translation, so a key that
         * means the wrong thing can be traced to the step that changed it. */
        winuiLog( "key %ld: vk=%u scan=%02X ch=%02X state=%04X -> keyCode=%04X\n",
                (long) (gKeysIn + 1), gStashVk, gStashScan,
                event.keyDown.charScan.charCode, event.keyDown.controlKeyState,
                event.keyDown.keyCode );
        }
    gKeyQueue[ (gKeyHead + gKeyCount) % kKeyQueue ] = event;
    ++gKeyCount;
    ++gKeysIn;
}

/* The one funnel every mouse event goes through, and so the one place the
 * grid's edge is enforced.  hardwspm.cpp clamps each event into the grid
 * before queuing it; this front did not, which showed in the harness as
 * "the wheel at row 26" on a 25-row window: the bottom strip of pixels below
 * the last row, and every pixel of the extra band or entry field once those
 * exist, are inside the client area and outside the grid, and a view can only
 * be sat on by a cell. */
static void queueMouse( int x, int y, uchar buttons, ushort flags, uchar wheel,
                        ushort state )
{
    if( x < 0 )
        x = 0;
    if( y < 0 )
        y = 0;
    if( gCols != 0 && x >= (int) gCols )
        x = (int) gCols - 1;
    if( gRows != 0 && y >= (int) gRows )
        y = (int) gRows - 1;

    if( gMouseCount == kMouseQueue )
        {
        /* A plain move is the least interesting thing in the queue, so a full
         * queue loses the oldest without a word: the position in the newest
         * event is the one the application acts on.  A press is not that. */
        if( flags != 0 )
            return;
        gMouseHead = (gMouseHead + 1) % kMouseQueue;
        --gMouseCount;
        }
    MouseEventType &m = gMouseQueue[ (gMouseHead + gMouseCount) % kMouseQueue ];
    m.where.x = (short) x;
    m.where.y = (short) y;
    m.buttons = buttons;
    m.eventFlags = flags;
    m.wheel = wheel;
    m.controlKeyState = state;
    ++gMouseCount;
}

/* The control-key state, in the values tkeys.h uses: under __FLAT__ those are
 * the console's SHIFT_PRESSED, LEFT_CTRL_PRESSED and their twins -- tkeys.h says
 * so by defining itself from those names, which is what lets hardwrvr.cpp copy
 * INPUT_RECORD.dwControlKeyState straight into an event.  A window is not sent
 * the state, so it is read from the keyboard state the window procedure owns.
 *
 * The left/right split comes from the scan code and the extended bit, because
 * WM_KEYDOWN's virtual key is VK_SHIFT for either shift and only bit 24 of the
 * same lParam says which side of the keyboard it was on. */
static ushort keyStateFromMessage( uchar scan, LONG lParam )
{
    ushort state = 0;
    const Boolean extended = (Boolean) ((lParam & 0x01000000L) != 0);

    if( (GetKeyState( VK_SHIFT ) & 0x8000) != 0 )
        state |= (scan == 0x36) ? kbRightShift : kbLeftShift;
    if( (GetKeyState( VK_CONTROL ) & 0x8000) != 0 )
        state |= extended ? kbRightCtrl : kbLeftCtrl;
    if( (GetKeyState( VK_MENU ) & 0x8000) != 0 )
        state |= extended ? kbRightAlt : kbLeftAlt;
    if( (GetKeyState( VK_CAPITAL ) & 0x0001) != 0 )
        state |= kbCapsState;
    if( (GetKeyState( VK_NUMLOCK ) & 0x0001) != 0 )
        state |= kbNumState;
    if( (GetKeyState( VK_SCROLL ) & 0x0001) != 0 )
        state |= kbScrollState;
    if( extended )
        state |= kbEnhanced;
    return state;
}

/* A stashed key plus the character it typed, turned into the event an
 * application matches against tkeys.h.
 *
 * This is hardwrvr.cpp's conversion -- the same standalone-modifier discards,
 * the same AltGr reasoning, the same four tables -- because two fronts of one
 * application must not mean two things by the same keystroke.  The reasoning for
 * each case is written there; only the shape of the input differs, and that is
 * what the stash is for.  Insert is not toggled here: getKeyEvent is, which is
 * where the class's own state can be touched. */
static void makeKeyEvent( TEvent &event, uchar ascii, uchar scan, ushort state )
{
    event.what = evKeyDown;
    event.keyDown.charScan.scanCode = scan;
    event.keyDown.charScan.charCode = ascii;
    event.keyDown.controlKeyState = state;

    if( event.keyDown.keyCode == 0x2A00 || event.keyDown.keyCode == 0x1D00 ||
        event.keyDown.keyCode == 0x3600 || event.keyDown.keyCode == 0x3800 ||
        event.keyDown.keyCode == 0x3A00 || event.keyDown.keyCode == 0x5B00 ||
        event.keyDown.keyCode == 0x5C00 )
        // Discard standalone Shift, Ctrl, Alt, Caps Lock, Windows keys.
        event.keyDown.keyCode = kbNoKey;
    else if( (state & kbRightCtrl) && (state & kbRightAlt) && ascii == '\0' )
        // AltGr sets the left Ctrl flag on the layouts that have it.  With no
        // character there is nothing for the application to act on, and treating
        // it as Ctrl+Alt is a bug waiting for the next Alt shortcut.
        event.keyDown.keyCode = kbNoKey;
    else if( (state & kbCtrlShift) && (state & kbAltShift) && ascii != '\0' )
        // AltGr producing text: drop the modifiers it did not mean to press.
        event.keyDown.controlKeyState &= ~(kbCtrlShift | kbAltShift);
    else if( scan < 89 )
        {
        if( (state & kbAltShift) && THardwareInfo::AltCvt[ scan ] != 0 )
            event.keyDown.keyCode = THardwareInfo::AltCvt[ scan ];
        else if( (state & kbCtrlShift) && THardwareInfo::CtrlCvt[ scan ] != 0 )
            event.keyDown.keyCode = THardwareInfo::CtrlCvt[ scan ];
        else if( (state & kbShift) && THardwareInfo::ShiftCvt[ scan ] != 0 )
            event.keyDown.keyCode = THardwareInfo::ShiftCvt[ scan ];
        else if( !(state & (kbShift | kbCtrlShift | kbAltShift))
                 && THardwareInfo::NormalCvt[ scan ] != 0 )
            event.keyDown.keyCode = THardwareInfo::NormalCvt[ scan ];
        }
}

static void stashFlush( uchar ascii )
{
    TEvent event;

    if( !gStashValid )
        return;
    gStashValid = False;
    makeKeyEvent( event, ascii, gStashScan, gStashState );
    if( event.keyDown.keyCode != kbNoKey )
        queueKey( event );
}

/* The character channel.  WM_CHAR carries what the keyboard layout produced;
 * what a classic application expects in keyDown.charScan.charCode is the byte the
 * console would have delivered for the same key on the same layout, which is the
 * OEM byte.  Converting is one call, and it is the difference between Ctrl-P
 * being Ctrl-P on every front and on this one alone. */
static uchar oemByteFor( WCHAR ch )
{
    char oem = '?';
    int used = 0;

    if( ch < 0x80 )
        return (uchar) ch;
    if( WideCharToMultiByte( 437, 0, &ch, 1, &oem, 1, 0, &used ) == 1 && used != 0 )
        return (uchar) oem;
    return (uchar) ( ch & 0xFF );
}

//
// The window procedure.
//

static LRESULT CALLBACK winProc( HWND hWnd, UINT msg, WPARAM wParam, LONG lParam )
{
    /* See winuiTraceFrameMessages: only spoken while a native dialog is up. */
    if( gTraceFrame )
        winuiLog( "frame msg %04X wParam %lX\n", msg, (unsigned long) wParam );

    switch( msg )
        {
    case WM_PAINT:
        {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint( hWnd, &ps );
        const unsigned long before = GetTickCount();

        paintWindow( hWnd, dc );
        if( gPaints <= 3 || gPaints % 256 == 0 )
            winuiLog( "paint #%lu in %lu ms (%lu runs total)\n", gPaints,
                    (unsigned long) (GetTickCount() - before), gRuns );
        EndPaint( hWnd, &ps );
        return 0;
        }

    case WM_GETMINMAXINFO:
        /* Dragging the window smaller than the smallest grid this driver will
         * draw is something the window manager allows and the driver answers by
         * drawing a grid that hangs off the client area; asking the window
         * manager not to allow it is one structure, and it keeps the two
         * definitions of "too small" the same.  The frame allowance is measured
         * rather than assumed -- AdjustWindowRect on an empty rect is the frame's
         * own size, which on the Windows 10 box is 16x39 and on Wine 8x34. */
        {
        MINMAXINFO *mmi = (MINMAXINFO *) lParam;
        RECT frame;
        LONG frameW, frameH;

        SetRectEmpty( &frame );
        AdjustWindowRect( &frame, (DWORD) GetWindowLong( hWnd, GWL_STYLE ), FALSE );
        frameW = frame.right - frame.left;
        frameH = frame.bottom - frame.top;
        mmi->ptMinTrackSize.x = (LONG) kMinCols * gCellW + frameW;
        /* The band is part of "too small" for the same reason it is part of the
         * grid's height: the client area has to hold kMinRows rows *and* the
         * sentence under them.  Leaving it out would let the window manager
         * resize to a client area where gridFor clamps the rows up and the band
         * covers the last row -- two definitions of the minimum again. */
        mmi->ptMinTrackSize.y = (LONG) kMinRows * gCellH + gBandH + frameH;
        mmi->ptMaxTrackSize.x = (LONG) kMaxCols * gCellW + frameW;
        mmi->ptMaxTrackSize.y = (LONG) kMaxRows * gCellH + frameH;
        return 0;
        }

    case WM_SIZE:
        /* A size change goes all the way through -- grid, shadow, tvision's
         * buffer and layout -- in applyClientSize.  Minimising is not a size
         * change worth acting on: the client area of a minimised window is the
         * icon's size, and rebuilding the screen at the minimum grid for the
         * duration of a minimise would throw away what the user was looking at
         * in order to prepare a screen nobody can see.  The window comes back at
         * its own size, and that resize arrives normally. */
        if( wParam != SIZE_MINIMIZED )
            {
            RECT rc;

            GetClientRect( hWnd, &rc );
            applyClientSize( rc.right - rc.left, rc.bottom - rc.top );
            /* Outside applyClientSize, because that one returns early when the
             * grid has not changed -- and a window that gets wider without
             * gaining a row still has a band to stretch. */
            positionStatusBand( rc.right - rc.left, rc.bottom - rc.top );
            }
        return 0;

    case WM_CTLCOLORSTATIC:
        /* The band wears the frame's colors: an OS/2 status strip wears
         * SYSCLR_MENU with black text, and hardwspm.cpp's paint records why the
         * theme's own background next to the frame "visibly fails to match".
         * COLOR_3DFACE is that color's Windows name. */
        if( gStatusWnd != 0 && gBandBrush != 0 && (HWND) lParam == gStatusWnd )
            {
            SetTextColor( (HDC) wParam, RGB( 0, 0, 0 ) );
            SetBkColor( (HDC) wParam, GetSysColor( COLOR_3DFACE ) );
            return (LRESULT) gBandBrush;
            }
        return DefWindowProc( hWnd, msg, wParam, lParam );

    case WM_SETFOCUS:
        gFocused = True;
        makeCaret();
        return 0;

    case WM_KILLFOCUS:
        gFocused = False;
        dropCaret();
        return 0;

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        /* Keep the key and wait one message for its character.  The batch flush
         * in pumpMessages is what guarantees the wait ends. */
        gStashValid = True;
        gStashVk = (ushort) wParam;
        gStashScan = (uchar) ((lParam >> 16) & 0xFF);
        gStashState = keyStateFromMessage( gStashScan, lParam );
        return 0;

    case WM_CHAR:
    case WM_SYSCHAR:
        stashFlush( oemByteFor( (WCHAR) wParam ) );
        return 0;

    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MOUSEMOVE:
        {
        const int x = (int) (short) LOWORD( lParam ) / gCellW;
        const int y = (int) (short) HIWORD( lParam ) / gCellH;
        uchar buttons = gButtons;
        ushort flags = 0;

        switch( msg )
            {
        case WM_LBUTTONDOWN:   buttons |= mbLeftButton;            break;
        case WM_LBUTTONUP:     buttons &= ~mbLeftButton;           break;
        case WM_RBUTTONDOWN:   buttons |= mbRightButton;           break;
        case WM_RBUTTONUP:     buttons &= ~mbRightButton;          break;
        case WM_MBUTTONDOWN:   buttons |= mbMiddleButton;          break;
        case WM_MBUTTONUP:     buttons &= ~mbMiddleButton;         break;
        case WM_LBUTTONDBLCLK: buttons |= mbLeftButton;
                               flags = meDoubleClick;              break;
        case WM_RBUTTONDBLCLK: buttons |= mbRightButton;
                               flags = meDoubleClick;              break;
        default:               flags = meMouseMoved;               break;
            }
        gButtons = buttons;
        if( msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN
            || msg == WM_MBUTTONDOWN )
            SetCapture( hWnd );
        else if( msg == WM_LBUTTONUP || msg == WM_RBUTTONUP
                 || msg == WM_MBUTTONUP )
            ReleaseCapture();
        queueMouse( x, y, buttons, flags, 0, keyStateFromMessage( 0, lParam ) );
        return 0;
        }

    case kWMMouseWheel:
        /* The wheel is not a button and tvision says so: the direction goes in
         * MouseEventType::wheel while the button state rides along unchanged.
         * Its coordinates are the only ones in this switch delivered in screen
         * space, so they are the only ones that need converting. */
        {
        POINT pt;
        int delta;

        pt.x = (INT) (short) LOWORD( lParam );
        pt.y = (INT) (short) HIWORD( lParam );
        ScreenToClient( hWnd, &pt );
        delta = (int) (short) HIWORD( wParam );
        queueMouse( pt.x / gCellW, pt.y / gCellH, gButtons, 0,
                    delta > 0 ? mwUp : mwDown, keyStateFromMessage( 0, lParam ) );
        return 0;
        }

    case WM_CLOSE:
        DestroyWindow( hWnd );
        return 0;

    case WM_DESTROY:
        gClosed = True;
        gClosedMs = GetTickCount();
        gCaretMade = False;      // the caret died with the window
        gStatusWnd = 0;          // and the band with it: it was a child
        if( gWin == hWnd )
            gWin = 0;
        gWinUp = False;
        winuiLog( "destroy: the window is gone\n" );
        PostQuitMessage( 0 );
        return 0;
        }
    return DefWindowProc( hWnd, msg, wParam, lParam );
}

//
// The pump.
//

/* Everything the window has been sent, taken and dispatched, until the queue
 * says no more.  This is where ReadConsoleInput used to be: the same job of
 * turning an external event stream into tvision's events, done between waits
 * rather than inside one. */
static void pumpMessages()
{
    MSG m;
    int taken = 0;

    while( PeekMessage( &m, 0, 0, 0, PM_REMOVE ) )
        {
        if( m.message == WM_QUIT )
            {
            gClosed = True;
            if( gClosedMs == 0 )
                gClosedMs = GetTickCount();
            break;
            }
        TranslateMessage( &m );
        DispatchMessage( &m );
        /* A queue that never empties is a livelock of the window's own messages,
         * and a paint storm is exactly what an early build of the OS/2 front
         * produced.  The cap is a stop-loss rather than a design: past this many
         * messages the wait is over and the application gets what it has. */
        if( ++taken > kPumpMax )
            break;
        }
    /* End of the batch.  A key that produced no character -- an arrow, a
     * function key, a bare modifier that the translation then discards -- is
     * answered with no character rather than waiting for one that is not coming. */
    stashFlush( 0 );
}

static Boolean anyInput()
{
    return (Boolean) (gKeyCount > 0 || gMouseCount > 0 || gClosed != False);
}

//
// THardwareInfo.
//

THardwareInfo::THardwareInfo() noexcept
{
    WNDCLASS wc;
    RECT want;
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME
                        | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;

    openLog();
    winuiLog( "hardwwin: the windowed front starts\n" );

    /* Not the DPMI32 path hardwrvr.cpp takes: plWinNT is the name this header
       gives to a real Win32 process.  getPlatform has one reader, getScreenMode,
       and this front has no video mode to poke at. */
    platform = plWinNT;

    gInstance = GetModuleHandle( 0 );

    /* Font first, grid second, window third -- and that order is load bearing.
     * The first version asked for the grid and then measured the font, which
     * meant the size handed to CreateWindow was cols*0 by rows*0: the window
     * came up at whatever the window manager defaults an empty request to, and
     * the log's "grid 80x25" was the window manager's answer rather than the
     * driver's, on both platforms, differing between them, with nothing wrong
     * looking anywhere.  measureFont takes a DC for the screen when given no
     * window, and SYSTEM_FIXED_FONT is a stock object, so its metrics do not
     * depend on which DC it is read from. */
    measureFont( 0 );
    applyEnvGrid();
    /* The band's height is known before the window exists, so that the client
     * area asked for is the grid *plus* the band: a band created after the
     * window would either steal the last row or hang off the bottom, and the
     * first thing the application would see is a screen one row short. */
    measureStatusBand();

    memset( &wc, 0, sizeof wc );
    /* CS_HREDRAW | CS_VREDRAW: until a resize changes the grid, every pixel of
     * the client area is out of date when the window changes shape, and asking
     * for the whole thing is the honest request.  CS_KEYCVTWINDOW -- the name
     * this header gives the Win16 CS_KBTABLES -- is deliberately not set: that
     * style is for a keyboard-layout window, and this front needs the ordinary
     * WM_CHAR translation it would take away. */
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = winProc;
    wc.hInstance = gInstance;
    wc.hCursor = LoadCursor( 0, IDC_ARROW );
    /* The console's colour 0.  A window dragged larger than its grid exposes a
     * strip that is not a cell, and with no brush those pixels are whatever the
     * window manager left behind -- visible on every drag, because CS_HREDRAW
     * invalidates the whole client area.  Cells still come from the shadow, and
     * every cell of the grid paints over this erase. */
    wc.hbrBackground = (HBRUSH) GetStockObject( BLACK_BRUSH );
    wc.lpszClassName = "atui";
    if( !RegisterClass( &wc ) )
        {
        winuiLog( "RegisterClass failed, error %lu\n",
                (unsigned long) GetLastError() );
        return;
        }

    /* A title bar, a border and a close box, sized so that the client area is
     * the grid the environment asked for plus the strip under it. */
    want.left = 0;
    want.top = 0;
    want.right = (LONG) gCols * gCellW;
    want.bottom = (LONG) gRows * gCellH + gBandH;
    AdjustWindowRect( &want, style, FALSE );
    winuiLog( "asking for %ldx%ld client (%ldx%ld window) for a %dx%d grid and a %d px band\n",
            (long) (gCols * gCellW), (long) (gRows * gCellH + gBandH),
            (long) (want.right - want.left), (long) (want.bottom - want.top),
            (int) gCols, (int) gRows, gBandH );

    gWin = CreateWindow( "atui", "atui", style,
                         CW_USEDEFAULT, CW_USEDEFAULT,
                         want.right - want.left, want.bottom - want.top,
                         0, 0, gInstance, 0 );
    if( gWin == 0 )
        {
        winuiLog( "CreateWindow failed, error %lu\n", (unsigned long) GetLastError() );
        return;
        }

    /* The client area decides the grid, and only now is there a client area to
     * measure: the window manager may answer a size other than the one asked
     * for, and the honest grid is the one that fits what exists.  The log line
     * says both, because "it is 80x25" is only worth anything next to the
     * request it is or is not the answer to. */
    /* The band first, then the grid it sits under: gBandH is what gridFor takes
     * off the client area, so creating the band here is what makes the grid below
     * the same grid the window is wearing.  A failure is not fatal -- the kit's
     * status() then has nowhere to go but the log, which is what a front without
     * a status area has always done. */
    makeStatusBand( gWin );
    measureGrid( gWin );
    if( !ensureShadow() )
        winuiLog( "no shadow for a %dx%d grid: nothing can be drawn\n",
                (int) gCols, (int) gRows );

    sbInfo.dwSize.X = (SHORT) gCols;
    sbInfo.dwSize.Y = (SHORT) gRows;
    sbInfo.dwCursorPosition.X = 0;
    sbInfo.dwCursorPosition.Y = 0;
    crInfo.dwSize = 1;
    crInfo.bVisible = True;
    consoleHandle[ cnInput ] = (HANDLE) 0;
    consoleHandle[ cnOutput ] = (HANDLE) 1;

    ShowWindow( gWin, SW_SHOWNORMAL );
    UpdateWindow( gWin );    // the first paint, before the first wait
    gWinUp = True;

    /* The native dialogs become available with the window, and not before: every
     * one of them is owned by that window, and a kit installed without a frame
     * would be a kit whose dialogs have no screen to sit on.  The application is
     * not constructed yet at this point -- the driver's constructor runs inside
     * TApplication's -- which is exactly how the PM front does it and exactly
     * what the kit's null-until-installed rule is for: an application that is
     * built without this front reads a null pointer forever and draws its own
     * tvision dialogs. */
    if( gWinUp )
        pmDialogsInstall();
    GetClientRect( gWin, &want );
    positionStatusBand( want.right - want.left, want.bottom - want.top );
    winuiLog( "window: grid %dx%d cells of %dx%d, client %ldx%ld\n",
            (int) gCols, (int) gRows, gCellW, gCellH,
            (long) (want.right - want.left), (long) (want.bottom - want.top) );
}

THardwareInfo::~THardwareInfo()
{
    winuiLog( "done: %lu paints, %lu runs, %lu keys, %lu waits\n",
            gPaints, gRuns, gKeysIn, gWaits );
    restoreConsole();
    if( gWin != 0 )
        {
        DestroyWindow( gWin );
        gWin = 0;
        }
    UnregisterClass( "atui", gInstance );
    if( gBandBrush != 0 )
        {
        DeleteObject( gBandBrush );     // the band's color, not a stock object
        gBandBrush = 0;
        }
    if( gLog != 0 )
        {
        fclose( gLog );
        gLog = 0;
        }
}

//
// Caret functions.
//

void THardwareInfo::setCaretSize( ushort size ) noexcept
{
    crInfo.dwSize = size;
    crInfo.bVisible = (size != 0) ? True : False;
    if( (size != 0) == (gCaretOn != False) )
        return;
    gCaretOn = (size != 0) ? True : False;
    if( gCaretOn )
        makeCaret();
    else
        dropCaret();
}

void THardwareInfo::setCaretPosition( ushort x, ushort y ) noexcept
{
    if( gCaretX == x && gCaretY == y )
        return;
    gCaretX = x;
    gCaretY = y;
    sbInfo.dwCursorPosition.X = (SHORT) x;
    sbInfo.dwCursorPosition.Y = (SHORT) y;
    if( gCaretMade )
        SetCaretPos( gCaretX * gCellW, gCaretY * gCellH );
}

/* hardware.h would answer the next ten with a console call: the caret's two
   readings, the grid's two, the screen's clear, flush and two buffers, and the
   mouse cursor's two.  They are here because the front is. */

ushort THardwareInfo::getCaretSize() noexcept
{
    return (ushort) crInfo.dwSize;
}

BOOL THardwareInfo::isCaretVisible() noexcept
{
    return crInfo.bVisible;
}

//
// Screen functions.
//

ushort THardwareInfo::getScreenRows() noexcept
{
    return gRows;
}

ushort THardwareInfo::getScreenCols() noexcept
{
    return gCols;
}

/* True: the screen is a window of a desktop, so the frame, the title and the
   keys the window manager keeps are the platform's, and the menu-bar row is the
   application's to use or leave empty.  See hardware.h, and initMenuBar_ in the
   application, which stops drawing a second one. */
Boolean THardwareInfo::windowed() noexcept
{
    return True;
}

ushort THardwareInfo::getScreenMode() noexcept
{
    ushort mode = TDisplay::smCO80;

    if( gRows > 25 )
        mode |= TDisplay::smFont8x8;
    return mode;
}

/* A window has no video mode to change, and asking for one is answered by the
   grid there is.  The alternative -- pretending to change it, and moving the
   window to match -- would leave the application believing in a screen that does
   not exist, which is the one answer worse than this.  The log line says so
   without changing anything. */
void THardwareInfo::setScreenMode( ushort mode ) noexcept
{
    static int sAsked = 0;

    if( sAsked < 3 )
        {
        ++sAsked;
        winuiLog( "setScreenMode(0x%04X): the grid stays %dx%d\n", mode,
                (int) gCols, (int) gRows );
        }
}

void THardwareInfo::clearScreen( ushort, ushort ) noexcept
{
    if( !ensureShadow() )
        return;
    forgetScreen();
    if( gWinUp )
        InvalidateRect( gWin, 0, True );
}

/* The one writing moment of a frame, in the shape the OS/2 front established:
   what the application drew since the last call goes out as one batch, and the
   dirty map clears when the truth leaves the shadow rather than when some later
   paint happens to arrive.  "Goes out" here is a request to repaint the bounding
   box of what changed: the window paints from the shadow, so the request can be
   answered late and still be about the right cells. */
void THardwareInfo::flushScreen() noexcept
{
    int x, y, x0, x1, y0, y1;
    RECT rc;

    if( gDirtyCount == 0 || !gWinUp )
        return;
    if( gShadowCols != gCols || gShadowRows != gRows )
        {
        /* Silence here is what a frozen screen looks like from the inside, so the
         * two sizes that disagree are the log line (hardwspm.cpp's flushScreen
         * reaches the same conclusion for the same reason). */
        static int sRefuse = 0;
        if( sRefuse < 4 )
            {
            ++sRefuse;
            winuiLog( "flush refuse shadow %ux%u grid %ux%u\n",
                    (unsigned) gShadowCols, (unsigned) gShadowRows,
                    (unsigned) gCols, (unsigned) gRows );
            }
        return;
        }

    x0 = gShadowCols;  x1 = 0;  y0 = gShadowRows;  y1 = 0;
    for( y = 0; y < gShadowRows; ++y )
        for( x = 0; x < gShadowCols; ++x )
            if( gDirty[ (size_t) y * gShadowCols + x ] )
                {
                if( x < x0 ) x0 = x;
                if( x > x1 ) x1 = x;
                if( y < y0 ) y0 = y;
                if( y > y1 ) y1 = y;
                }
    if( x1 < x0 || y1 < y0 )
        {
        gDirtyCount = 0;
        return;
        }
    rc.left = (LONG) x0 * gCellW;
    rc.top = (LONG) y0 * gCellH;
    rc.right = (LONG) ( x1 + 1 ) * gCellW;
    rc.bottom = (LONG) ( y1 + 1 ) * gCellH;
    InvalidateRect( gWin, &rc, False );   // no erase: every cell of it gets drawn

    memset( gDirty, 0, shadowCells() );
    gDirtyCount = 0;
}

/* "Write the whole screen again, whether or not anything changed" -- hardware.h.
   The shadow holds what the application last drew, which is what this is defined
   to put back, so the answer is a whole-window repaint. */
void THardwareInfo::redrawScreen() noexcept
{
    if( gWinUp )
        InvalidateRect( gWin, 0, True );
}

void THardwareInfo::screenWrite( ushort x, ushort y, CHAR_INFO *buf, DWORD len ) noexcept
{
    DWORD i;

    if( len == 0 )
        return;
    if( !ensureShadow() )
        return;
    if( x >= gCols || y >= gRows )
        return;
    if( (DWORD) ( gCols - x ) < len )
        len = (DWORD) ( gCols - x );
    for( i = 0; i < len; ++i )
        if( !cellIsCurrent( (ushort) ( x + i ), y, buf[ i ] ) )
            rememberCell( (ushort) ( x + i ), y, buf[ i ] );
}

/* A grid of cells for tvision to draw into: CHAR_INFO's size, indexed as
   CHAR_INFO by the classic writer whatever this build calls a cell, and zeroed.
   Zeroed for the reason the OS/2 front learned the hard way -- the FLAT
   TDisplay::clearScreen reaches only the hardware and never writes this array,
   so what it holds between the allocation and the first draw is what a resize
   pushes at the shadow, and a recycled allocation is last session's text. */
TScreenCell *THardwareInfo::allocateScreenBuffer() noexcept
{
    CHAR_INFO *cells = new CHAR_INFO[ (size_t) gCols * gRows ];

    if( cells != 0 )
        memset( cells, 0, (size_t) gCols * gRows * sizeof( CHAR_INFO ) );
    return (TScreenCell *) cells;
}

void THardwareInfo::freeScreenBuffer( TScreenCell *buffer ) noexcept
{
    delete[] (CHAR_INFO *) buffer;
}

void THardwareInfo::setUpConsole() noexcept
{
    if( gWin != 0 && !gWinUp )
        {
        ShowWindow( gWin, SW_SHOWNORMAL );
        gWinUp = True;
        }
    ensureShadow();
    if( gWinUp )
        {
        /* The window paints from the shadow, and the shadow holds nothing the
         * window does not already need: a full invalidate is the honest repair. */
        InvalidateRect( gWin, 0, True );
        }
    winuiLog( "setUpConsole: grid %dx%d, window %s\n", (int) gCols, (int) gRows,
            gWinUp ? "up" : "absent" );
}

void THardwareInfo::restoreConsole() noexcept
{
    delete[] gShadowCh;
    delete[] gShadowAttr;
    delete[] gDirty;
    gShadowCh = 0;
    gShadowAttr = 0;
    gDirty = 0;
    gDirtyCount = 0;
    gShadowCols = 0;
    gShadowRows = 0;
}

//
// Mouse functions.
//

/* Three buttons: what a Windows mouse has had since before this header was
   written, and unlike the console front there is no API to ask.  The console
   front has to resolve GetNumberOfConsoleMouseButtons at run time because that
   call is Windows 2000, and answering 0 there would be wrong in a specific way
   (hardwrvr.cpp: THWMouse::present() is buttonCount != 0, so a front that cannot
   ask would look mouse-less).  A window is told which button it is being sent. */
DWORD THardwareInfo::getButtonCount() noexcept
{
    return 3;
}

/* On the console front these two switch the console's mouse reporting on and
 * off.  A window is sent mouse messages because it is a window: there is nothing
 * to switch, and the pair is empty rather than pretending otherwise.
 * THWMouse::present() reads getButtonCount(), which is answered above. */
void THardwareInfo::cursorOn() noexcept
{
}

void THardwareInfo::cursorOff() noexcept
{
}

//
// Event functions.
//

BOOL THardwareInfo::getMouseEvent( MouseEventType& event ) noexcept
{
    if( gMouseCount == 0 )
        return False;
    event = gMouseQueue[ gMouseHead ];
    gMouseHead = (gMouseHead + 1) % kMouseQueue;
    --gMouseCount;
    return True;
}

BOOL THardwareInfo::getKeyEvent( TEvent& event ) noexcept
{
    if( gKeyCount == 0 )
        return False;
    event = gKeyQueue[ gKeyHead ];
    gKeyHead = (gKeyHead + 1) % kKeyQueue;
    --gKeyCount;

    /* Insert is a state the application reports through the event, and this is
     * the place that sees every keystroke on its way out -- in the order the
     * window received them, which is the only order that matters. */
    if( event.keyDown.keyCode == kbIns )
        insertState = !insertState;
    if( insertState )
        event.keyDown.controlKeyState |= kbInsState;

    return True;
}

/* The wait: flush what was drawn, take what the window has been sent, and only
   then wait for something new.
   MsgWaitForMultipleObjects is the primitive, because a windowed front cannot
   block in a console read -- and the queue has to be drained before it waits,
   since it wakes for messages that arrive while it waits and not for ones that
   were already there.  Draining first, then waiting, is the pair. */
void THardwareInfo::waitForEvents( int timeoutMs ) noexcept
{
    Boolean flushed = False;
    unsigned long deadline = 0;

    ++gWaits;
    if( gWaits <= 5 || gWaits % 512 == 0 )
        winuiLog( "wait #%ld t=%d dirty=%lu keys=%d mouse=%d\n", gWaits, timeoutMs,
                gDirtyCount, gKeyCount, gMouseCount );

    /* A closed window ends the application, the way the PM front does it and for
     * the same reason: the user pressed the close box and the only language the
     * application speaks is keys.  Alt-X is what atui's hotkey table already
     * answers, and if the application is deaf to it, the window must not go on
     * standing there with nobody in the message loop. */
    if( gClosed && !gQuitSent )
        {
        TEvent event;

        gQuitSent = True;
        makeKeyEvent( event, 0, 0x2D, kbAltShift );
        if( event.keyDown.keyCode != kbNoKey )
            queueKey( event );
        winuiLog( "quit key sent\n" );
        }
    if( gClosed && GetTickCount() - gClosedMs >= (unsigned long) kQuitForceMs )
        {
        /* Measured on the target with a harness told to be deaf (tvhello's
         * ATUI_IGNORE_QUIT): destroy, quit key sent, then this line, and the
         * process ends.  Nothing after this runs -- ExitProcess skips the C++
         * destructors, so the destructor's closing "done:" line never appears
         * when this path is taken.  That is why winuiLog flushes every line: the
         * log is the only record this exit leaves, and it has to be complete up
         * to the moment of the decision rather than complete at exit. */
        winuiLog( "force exit\n" );
        ExitProcess( 0 );
        }

    for( ;; )
        {
        pumpMessages();
        if( !flushed )
            {
            /* The flush goes once: a frame is one batch, and this wait may go
             * round twice when a wake-up brings nothing to act on. */
            flushScreen();
            flushed = True;
            }
        if( anyInput() || gInterrupt )
            break;
        if( timeoutMs == 0 )
            break;              // a poll: the queue said no, and no more

        unsigned long wait = INFINITE;
        if( timeoutMs > 0 )
            {
            if( deadline == 0 )
                deadline = GetTickCount() + (unsigned long) timeoutMs;
            else if( (long) (deadline - GetTickCount()) <= 0 )
                break;          // the whole timeout is spent; nothing more to wait
            wait = deadline - GetTickCount();
            }
        if( gClosed )
            {
            /* A thread that has had PostQuitMessage called in it does not go back
             * to waiting: MsgWaitForMultipleObjects answers immediately, every
             * time, for as long as the thread lives.  While the window is up that
             * costs nothing, because the loop has messages to act on; once the
             * window is destroyed it is a core-burning spin with nothing to do,
             * measured as 6000 round trips of this loop in under a second after
             * the close box.  On a 486 that is not an inefficiency but a frozen
             * machine, and it is happening precisely while the grace period below
             * counts down.  There is no input to wait for with no window, so the
             * wait becomes a real one, short enough that the force exit is still
             * checked at its own pace. */
            Sleep( wait == INFINITE || wait > 20 ? 20 : wait );
            continue;
            }
        MsgWaitForMultipleObjects( 0, 0, False, wait, QS_ALLINPUT );
        }
    gInterrupt = False;
}

/* Wake the waiting thread from another.
 *
 * PostMessage is the documented way: it is legal from another thread, it lands
 * in the waiting thread's queue, and MsgWaitForMultipleObjects with QS_ALLINPUT
 * is awake for it.  The OS/2 front had to fall back on a timer because that
 * toolkit's blocked fetch had no such door; this one does.
 *
 * Not measured across threads yet -- the harness so far drives this front from
 * one thread, so what follows is the API's promise and not this port's.  What is
 * measured is the other half: that the wait does end when a message arrives. */
void THardwareInfo::interruptEventWait() noexcept
{
    gInterrupt = True;
    if( gWin != 0 )
        PostMessage( gWin, WM_NULL, 0, 0 );
}

/* The clipboard: CF_OEMTEXT, the format the console front uses, because what this
 * front can offer is the byte its grid holds and those bytes are the OEM code page
 * they were drawn from.
 *
 * The console front reaches these through pointers resolved at run time
 * (getModuleProc("USER32", "OpenClipboard") and friends).  This one calls them
 * directly, and that difference has a reason rather than being a slip: that driver
 * exists to survive console configurations where an export may be missing and the
 * image has to start anyway, while a windowed image has already bound itself to
 * USER32 in order to have a window at all, and these five entry points are older
 * than that library's name.  What is copied from the console front is the
 * discipline instead: memory handed to SetClipboardData is GMEM_MOVEABLE and
 * belongs to the system from that call onwards, the block read back is locked only
 * for as long as the accept callback runs, and the clipboard is closed on every
 * path out.
 *
 * A Win16 front will not inherit this shape: a 3.1 clipboard has no CF_OEMTEXT, so
 * the format question has to be asked again there rather than recompiled. */
BOOL THardwareInfo::setClipboardText( TStringView text ) noexcept
{
    if( text.empty() )
        return False;

    if( !OpenClipboard( gWin ) )
        {
        winuiLog( "clipboard: OpenClipboard failed, error %lu\n",
                (unsigned long) GetLastError() );
        return False;
        }

    BOOL result = False;
    HGLOBAL data = GlobalAlloc( GMEM_MOVEABLE, text.size() + 1 );
    char *bytes = data != 0 ? (char *) GlobalLock( data ) : 0;

    if( bytes != 0 )
        {
        memcpy( bytes, text.data(), text.size() );
        bytes[ text.size() ] = '\0';
        GlobalUnlock( data );
        if( EmptyClipboard() )
            {
            result = SetClipboardData( CF_OEMTEXT, data ) != 0;
            if( result )
                data = 0;       // the system owns it from the call, not the caller
            }
        }
    CloseClipboard();
    if( data != 0 )
        GlobalFree( data );
    winuiLog( "clipboard: wrote %lu bytes, %d\n",
            (unsigned long) text.size(), (int) result );
    return result;
}

BOOL THardwareInfo::requestClipboardText( void (&accept)( TStringView ) ) noexcept
{
    if( !OpenClipboard( gWin ) )
        {
        winuiLog( "clipboard: OpenClipboard failed, error %lu\n",
                (unsigned long) GetLastError() );
        return False;
        }

    BOOL result = False;
    HGLOBAL data = GetClipboardData( CF_OEMTEXT );

    if( data != 0 )
        {
        char *bytes = (char *) GlobalLock( data );
        if( bytes != 0 )
            {
            accept( TStringView( bytes, strlen( bytes ) ) );
            GlobalUnlock( data );
            result = True;
            }
        }
    CloseClipboard();
    winuiLog( "clipboard: read %d\n", (int) result );
    return result;
}

//
// Clock.
//

/* GetTickCount is 32-bit and wraps after 49.7 days -- which is why this compiler
   is offered uint32_t (hardware.h: the Borland spelling, with no wider type
   declared).  The same wrap the console front has; the arithmetic that uses it is
   duration arithmetic, which survives a wrap when it is a subtraction. */
uint32_t THardwareInfo::getTickCountMs()
{
    return GetTickCount();
}

uint32_t THardwareInfo::getTickCount() noexcept
{
    // To change units from ms to clock ticks: X ms * 1s/1000ms * 18.2ticks/s.
    return getTickCountMs() / 55;
}

/* A windowed image has no console control events: Ctrl-C does not reach a
   handler, and the close box is a WM_CLOSE the window procedure answers.  This
   exists because the header's inline setCtrlBrkHandler installs it, and it
   reports nothing, which is what there is to report. */
BOOL __stdcall THardwareInfo::ctrlBreakHandler( DWORD dwCtrlType ) noexcept
{
    (void) dwCtrlType;
    return FALSE;
}

//
// The statics every front owns: hardware.h declares them once and the linker
// wants them once.  The console-shaped ones are kept and maintained, because
// tvision reads the grid through the accessors above; the console's own handles
// are inert here, and nothing in this file uses them to talk to a console.
//

BOOL THardwareInfo::insertState = True;
THardwareInfo::PlatformType THardwareInfo::platform = THardwareInfo::plWinNT;
HANDLE THardwareInfo::consoleHandle[ 3 ];
DWORD THardwareInfo::consoleMode;
DWORD THardwareInfo::pendingEvent;
INPUT_RECORD THardwareInfo::irBuffer;
CONSOLE_CURSOR_INFO THardwareInfo::crInfo;
CONSOLE_SCREEN_BUFFER_INFO THardwareInfo::sbInfo;

#endif // __FLAT__ && ATUI_WINUI
