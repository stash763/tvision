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

    /* The entry field's text, in bytes.  PM states the same ceiling for the
     * same field (hardwspm.cpp:376, "the control is memory-bound, so the
     * limit is one we state") and the two fronts keep it equal on purpose:
     * how much may be pasted is one question with one answer. */
    kEntryMaxChars  = 4096,

    /* The tallest the strip may get however the setting reads, in lines:
     * PM's last-mile clamp (hardwspm.cpp:1651, "taller than any screen this
     * ships to").  The setting itself comes from the application; this one
     * is what the number is spent as pixels, so it is checked here. */
    kEntryCapMax    = 40,

    /* The entry field's control id.  Not in dlgres.h, which is for the
     * controls a resource template builds, but in that range because the
     * range is this front's own and keeps the number clear of IDOK,
     * IDCANCEL and the 100s an application header carries. */
    kEntryCtl       = 1401,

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

/* The message `entrydrive grid' posts when it wants to know what the window is
 * showing, and the number it was registered under.  0 until registered.
 *
 * Why the front needs to be asked at all: nothing outside this process can read
 * the transcript on the Windows target.  PrintWindow answered TRUE for the frame
 * and painted a bitmap of one distinct colour, measured -- the grid is
 * ExtTextOut'd from the shadow, so no part of it lives in an object the system
 * can draw on request -- and BC5 has no oleacc.h to ask MSAA instead.  The band
 * is a static and its text is readable, which is how the pass logs have been
 * quoting `band bytes'; the grid is not, so its only reader is the process that
 * holds it.  A registered message is the smallest door: the string is the same
 * in both programs, and to any window that never heard of it the message is
 * simply unknown and falls through to DefWindowProc. */
static UINT               gDumpMsg    = 0;

/* The entry field, the strip between the grid and the band, and the owner of
 * the keyboard on the main screen.
 *
 * The three heights are the ones the grid's arithmetic reads: gEntryH is what
 * the strip owns right now, taken off the client area beside gBandH before the
 * rows are counted, so a prompt that grows costs wrapped lines of transcript
 * and nothing else; gEntryH1 is what one line costs, the height an empty field
 * returns to; gEntryLineH is what each further wrapped line costs.  PM's
 * numbers, its names, its shapes (hardwspm.cpp:324 and 373).
 *
 * gEntryOld is the EDIT's own window procedure, kept so the four meanings this
 * driver takes out of the stream can hand everything else back to the control
 * unchanged. */
static HWND               gEntryWnd   = 0;
static WNDPROC            gEntryOld   = 0;
static int                gEntryH     = 0;    // px the strip owns; 0 until it exists
static int                gEntryH1    = 0;    // one line of it, measured
static int                gEntryLineH = 0;    // px per wrapped line, measured

/* The kit's keysToPage counter: how many tvision modals are running over the
 * page right now.  A count rather than a flag because a dialog that opens a
 * dialog must hand the keys back exactly once -- the nesting is the
 * application's (src/tui/app.cpp:execDialog_) and the transitions are here. */
static int                gKeysOnPage = 0;

/* Two buffers, because the hand-over and the measurement must not share one.
 * Clearing the field to submit fires EN_CHANGE, and this front's notification
 * reads the field again; PM's reason and its fingerprint are written at
 * hardwspm.cpp:381, where one buffer made every submit arrive empty.  Static
 * rather than local: 4 KB of stack is not something to bet on a 1997 linker's
 * default stack reservation, and the submit is not reentrant. */
static WCHAR              gEntryWide[ kEntryMaxChars + 2 ];
static char               gEntryHand[ kEntryMaxChars + 2 ];
static int                gEntryGrowLogs  = 0;
static int                gEntryCountLogs = 0;    // the count's own log budget
static int                gEntryCounting  = 0;    // the recount's own re-entry guard
static int                gEntryRefusals  = 0;

/* The transcript's vertical bar, the window's third child.
 *
 * hardwspm.cpp's shape (its gSbar, gSbW and gVsbLogs, lines 306-308), in Win32
 * spellings: a scroll bar along the right edge of the page, the window asked for
 * wider by the bar's width so the grid keeps every column it was promised, and
 * gSbW is the number gridFor takes off the width so the bar's column is never
 * counted as half a character.  The bar belongs to the application's transcript,
 * not to the window: what it shows is pulled across pmTranscriptExtent and what
 * it does goes out through pmTranscriptJump and the two doors the entry field
 * already uses for PgUp and the wheel.  The driver keeps no line count of its
 * own -- a second idea of where the page is would be the thing that drifts. */
static HWND               gSbar       = 0;
static int                gSbW        = 0;        // px the bar owns; 0 until asked
static int                gSbSyncs    = 0;        // the sync log's budget
static int                gSbVsbLogs  = 0;        // ... and the bar's own voice
/* How deep this driver is inside its own WM_VSCROLL handling.  The handler
 * answers by calling into the application -- a page step, a jump -- and if the
 * application ever pumps a message on the way, that message can be another
 * WM_VSCROLL and this handler becomes recursive without anyone deciding it
 * should.  A bar held down sends its code twenty times a second, which is how
 * that would be found in the wild; the counter is how it is found here. */
static int                gSbDepth    = 0;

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
/* The vk the key log prints, captured when the stash is consumed.  The event
 * itself has no vk -- it speaks the BIOS language of scan codes -- and the log
 * line used to read gStashVk at the moment the event was queued, which was a
 * true number for a key typed a minute earlier whenever the caller was the
 * injected Alt-X.  Keeping vk is worth the extra variable: the tool that sent
 * F1 instead of P was caught because vk and scan disagreed, and a field that is
 * either exact or absent is worth more than one that is merely present. */
static ushort             gLogVk      = 0;
static uchar              gStashScan  = 0;
static ushort             gStashState = 0;

static Boolean            gClosed     = False;
static Boolean            gQuitSent   = False;
static unsigned long      gClosedMs   = 0;
static Boolean            gInterrupt  = False;

// Counters, because "it paints" is a claim and these are the evidence for it.
static unsigned long      gPaints     = 0;
static unsigned long      gRuns       = 0;
static unsigned long      gWindowDraws = 0;  // draws that reach the window itself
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

/* Lays the whole shadow out on a device context: the pre-fill that keeps the
 * strip beside the grid from showing what is behind the window, then one call
 * per run of equal attribute.  It is given the memory surface when one exists
 * and the window's own context when it does not, which is why it takes a DC. */
static int paintCells( HDC dc, const RECT *client )
{
    uchar runCh[ kRunMax ];
    WCHAR runWide[ kRunMax ];
    HFONT oldFont = 0;
    int draws = 0;                    // text calls issued; the fill is not one
    ushort y;

    /* Every pixel of the client area is either a cell or the leftover strip
     * beside the last column and below the last row.  Filling first is what
     * stops that strip from showing whatever was behind the window, which reads
     * exactly like corruption -- the probe found that out in the useful order. */
    SetBkColor( dc, RGB( 0, 0, 0 ) );
    ExtTextOut( dc, 0, 0, ETO_OPAQUE, client, 0, 0, 0 );

    if( gFont != 0 )
        oldFont = (HFONT) SelectObject( dc, gFont );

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
            ++draws;
            }
        }

    if( oldFont != 0 )
        SelectObject( dc, oldFont );
    return draws;
}

/* The surface the grid is composed on before the window sees it.
 *
 * The flicker this exists for is arithmetic rather than opinion.  A paint fills
 * the client area and then lays the ink over that fill, and a paint is woken
 * once per flushed frame, so while an answer is streaming the window spends
 * every frame in a state nobody chose: the cells the frame touches go to the
 * background colour, and their text arrives some milliseconds later.  One frame
 * of that is invisible; ten a second of it is a flicker over the part of the
 * screen that is changing, which is the part being read.
 *
 * Composing the same drawing on a memory bitmap and copying it over in one
 * BitBlt leaves no in-between state for a person to see, because the only thing
 * the window is asked to do per frame is the copy.  The copy is clipped to the
 * update region like everything else from BeginPaint, so an invalidation of
 * three cells costs three cells of blit and not the window.
 *
 * BitBlt, CreateCompatibleDC and CreateCompatibleBitmap are all in the NT
 * headers this file is built against and all of them are 3.1 vintage, so
 * buffering costs the load floor nothing -- tools/pe_imports.py keeps it that
 * way.  A surface that cannot be allocated is not a reason to show nothing:
 * paintCells then draws to the window as it did before, and the log says which
 * of the two is happening. */
static HDC                  gMemDC      = 0;
static HBITMAP              gMemBmp     = 0;
static HBITMAP              gMemOld     = 0;   // the stock bitmap ours replaced
static int                  gMemW       = 0;
static int                  gMemH       = 0;

static void releasePaintSurface()
{
    if( gMemDC != 0 )
        {
        if( gMemOld != 0 )
            SelectObject( gMemDC, gMemOld );  // let the DC go before its bitmap does
        DeleteDC( gMemDC );
        }
    if( gMemBmp != 0 )
        DeleteObject( gMemBmp );
    gMemDC = 0;
    gMemBmp = 0;
    gMemOld = 0;
    gMemW = gMemH = 0;
}

/* Builds the surface for a client area this size, throwing away the one built
 * for the last size.  Returns whether there is somewhere to compose into. */
static Boolean ensurePaintSurface( HDC dc, int w, int h )
{
    static int sSaid = 0;

    if( gMemDC != 0 && gMemW == w && gMemH == h )
        return True;
    releasePaintSurface();

    gMemDC = CreateCompatibleDC( dc );
    if( gMemDC == 0 )
        {
        if( sSaid < 3 )
            {
            ++sSaid;
            winuiLog( "paint: CreateCompatibleDC failed, error %lu: drawing to the "
                    "window directly\n", (unsigned long) GetLastError() );
            }
        return False;
        }
    gMemBmp = CreateCompatibleBitmap( dc, w, h );
    if( gMemBmp == 0 )
        {
        if( sSaid < 3 )
            {
            ++sSaid;
            winuiLog( "paint: a %dx%d bitmap could not be made, error %lu: drawing "
                    "to the window directly\n", (unsigned long) w, (unsigned long) h,
                    (unsigned long) GetLastError() );
            }
        DeleteDC( gMemDC );
        gMemDC = 0;
        return False;
        }
    gMemOld = (HBITMAP) SelectObject( gMemDC, gMemBmp );
    gMemW = w;
    gMemH = h;
    winuiLog( "paint: composing on a %dx%d bitmap\n", (unsigned long) w,
            (unsigned long) h );
    return True;
}

static void paintWindow( HWND hWnd, HDC dc )
{
    RECT client;
    int w, h;

    GetClientRect( hWnd, &client );
    w = client.right - client.left;
    h = client.bottom - client.top;

    /* The GDI caret is an inversion laid over the window, so text arriving under
     * it leaves inverted pixels behind when its own ink does not cover them: the
     * residue the OS/2 front documents for its caret (hardwspm.cpp's flushScreen,
     * with the box's screenshot behind it).  One pair of calls around everything
     * that can move pixels serves the same end here, and the copy is one of
     * those, which is the whole reason the pair moved out here from the cell
     * loop. */
    if( gCaretOn && gFocused )
        HideCaret( hWnd );

    if( w > 0 && h > 0 && ensurePaintSurface( dc, w, h ) )
        {
        paintCells( gMemDC, &client );
        BitBlt( dc, 0, 0, gMemW, gMemH, gMemDC, 0, 0, SRCCOPY );
        gWindowDraws += 1;
        }
    else
        {
        gWindowDraws += paintCells( dc, &client ) + 1;   // + the whole-client fill
        }

    if( gCaretOn && gFocused )
        ShowCaret( hWnd );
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
 * Both strips come off the height first -- the band's pixels and the entry
 * field's, at the same end of the client area -- so the rows are what is left
 * after them, and a window that grows by the height of one row either gains a
 * row of transcript or stays the same, and never has its last row hidden
 * behind the chrome.  The same arithmetic as PM's, read at its line 1204:
 * `rows = (ch - gEntryH - gStatusH) / gCellPxH`.
 *
 * The width loses the bar's column, which is PM's line 1203 (`cols = (cw -
 * gSbW) / gCellPxW`) and the reason the window is created wider than the grid:
 * the page keeps its 80 columns and the bar sits in pixels that were never a
 * character's.  Taking the width off without widening the window would make a
 * scrollbar cost a column of text, which is the mistake in the other direction
 * and just as visible. */
static void gridFor( int w, int h, ushort *cols, ushort *rows )
{
    int c = ( w - gSbW ) / gCellW;
    int r = ( h - gBandH - gEntryH ) / gCellH;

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
         * sent: the numbers each side of the translation, so a key that means the
         * wrong thing can be traced to the step that changed it.
         *
         * Both halves come out of the event.  The vk and scan used to be read
         * from the stash, and an injected key -- the Alt-X that a closed window
         * sends -- never went through the stash, so the line printed the last
         * real keystroke's vk and scan beside the injected chord's keyCode: the
         * first reading of a close logged "vk=80 scan=19" for what was Alt-X,
         * two numbers that were true about a key pressed a minute earlier and
         * one that was true about the event being queued.  A diagnostic that
         * mixes an event with whatever was last in a variable is how a wrong
         * idea survives a measurement. */
        winuiLog( "key %ld: vk=%u scan=%02X ch=%02X state=%04X -> keyCode=%04X\n",
                (long) (gKeysIn + 1), gLogVk,
                event.keyDown.charScan.scanCode,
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
static ushort keyStateFromMessage( uchar scan, LONG lParam, Boolean sysKey = False )
{
    ushort state = 0;
    const Boolean extended = (Boolean) ((lParam & 0x01000000L) != 0);
    /* Alt is a fact the message carries, not only a key state to look up.
     * WM_SYSKEYDOWN is delivered because the system key was down when the key
     * was pressed, and WM_SYSCHAR can only be a SYS message while it is held --
     * bit 29 of lParam says the same thing for the keydown.  So a chord's Alt
     * comes from the message when the message says it, and from the keyboard
     * when the message is an ordinary key that happens to have been typed while
     * Alt was held for some other reason.
     *
     * Reading GetKeyState alone is right most of the time and wrong exactly
     * when it costs something: messages are queued, and an application that is
     * busy comes to a chord after the hand has left Alt.  The chord then loses
     * its modifier and arrives as the bare letter it was typed with, so Alt-P
     * in the prompt is a 'p' in the prompt -- a command silently turned into
     * text, which is the worse direction for a mistake to go in.  Nothing here
     * can measure that race on purpose; what can be measured is that the flag
     * comes from the message, which is the case the race would otherwise hit. */
    const Boolean altDown = sysKey
                            || (GetKeyState( VK_MENU ) & 0x8000) != 0;

    if( (GetKeyState( VK_SHIFT ) & 0x8000) != 0 )
        state |= (scan == 0x36) ? kbRightShift : kbLeftShift;
    if( (GetKeyState( VK_CONTROL ) & 0x8000) != 0 )
        state |= extended ? kbRightCtrl : kbLeftCtrl;
    if( altDown )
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
        {
        gLogVk = gStashVk;    // this event's own platform key, taken now
        queueKey( event );
        }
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
// The entry field.
//

/* The application's cap on the strip's height, read the way hardwspm.cpp reads
 * it (its line 420): a plain C question across the library boundary, answered
 * from the settings, and clamped again here because it is about to be spent as
 * pixels of window. */
extern "C" int pmKitPromptLines( void );

/* What one line of the strip's font costs, measured on the control's own
 * device context with the control's own font.  PM insists on the same
 * precision for a reason it wrote down (hardwspm.cpp:349: "the font's PITCH
 * measured on the control's own PS -- budgeting the baseline extent alone
 * clipped every line"): the number that wraps text is the number the control
 * lays it out with, not a metric read off another window.
 *
 * The font is the cell's, not the band's.  PM sets a fixed-pitch face on the
 * entry (its pmSetFixedFont_, line 1459) and this front has one already for the
 * same reason -- it is the family that carries the CP437 glyphs the application
 * writes, and what the user types should read like the text it becomes.  It has
 * the additional use that the number comes out equal to gCellH, so the height
 * the constructor plans before the control exists is the height it measures. */
static void measureEntryFont( void )
{
    HDC dc = GetDC( gEntryWnd != 0 ? gEntryWnd : gWin );
    TEXTMETRIC tm;
    HFONT old = 0;
    int h = 0;

    if( gFont != 0 )
        old = (HFONT) SelectObject( dc, gFont );
    if( GetTextMetrics( dc, &tm ) != 0 )
        h = tm.tmHeight;
    if( old != 0 )
        SelectObject( dc, old );
    ReleaseDC( gEntryWnd != 0 ? gEntryWnd : gWin, dc );

    if( h < kCellHMin || h > kCellHMax )
        {
        winuiLog( "entry: line %d px is not a line; using the cell's %d\n",
                h, gCellH );
        h = gCellH;
        }
    gEntryLineH = h;
    winuiLog( "entry: one text line is %d px on the control's own DC (the cell's %d)\n",
            gEntryLineH, gCellH );
}

/* How many display lines the strip's text occupies.

   PM asks this question of its own arithmetic (hardwspm.cpp:1560: measure every
   word with GpiQueryTabbedTextExtent, wrap at the width, count the lines) because
   its MLE will not answer it -- the control keeps its layout to itself and the
   front has to form an opinion about it from font metrics.  That arithmetic is
   PM's most delicate piece of measuring and it carries two postmortems about a
   ruler that reported zero and folded an eight-line prompt to one line.

   An EDIT answers the question itself, in EM_GETLINECOUNT, and its answer is by
   construction the layout it is drawing: wrapped lines counted at the width it
   has, in the font it was given, with a trailing hard break counting the empty
   line after it and a word too long for the line broken across lines.  All of
   that was measured here rather than believed from documentation
   (tools/bcc/probe_entry_rect.cpp): the paragraph PM's ruler would have counted
   came out 4 lines at 380 pixels wide and the same text 8 at the narrower width
   the control had; "a newline b" counted 2 and "a newline b newline" counted 3;
   a 34-character word in a 60-pixel field counted 11.

   Two things this buys that are worth naming.  A count the control cannot
   contradict means the height and the text cannot drift apart, which is the
   failure PM's triple-witness polling exists to catch.  And EM_GETLINECOUNT
   carries no pointer, so it can be read from another process: the entry field's
   line count is measurable by tools/bcc/entrydrive.exe without the driver's
   cooperation, which is how a claim about growth gets checked by something other
   than the code that made it.

   Answers 0 for "no answer", and the caller treats that as silence and keeps the
   strip the shape it has -- PM's convention, and its reason (its 1572 and 1582). */
static int entryLineCount_( void )
{
    const LONG n = SendMessage( gEntryWnd, EM_GETLINECOUNT, 0, 0 );

    return n > 0 ? (int) n : 0;
}

/* The rectangle the control lays its text out in, when it can be believed.

   EM_GETRECT is the documented source and the measured one, and the measuring
   turned up a difference between the two hosts that is the whole reason the test
   is shaped like this.  Under Wine the call fills in a correct rectangle at every
   size tried and returns FALSE doing it, on every call the probe made
   (tools/bcc/probe_entry_rect.cpp: "EM_GETRECT -> 0 error 0; rect 1,1-375,40").
   On the Windows 10 box it was the other way round: the first target run of this
   field logged "no credible formatting rectangle" there, because that build asked
   whether the call had *failed* and real Windows answered that it had not.  A
   return code that is FALSE while the rectangle is right on one host and TRUE
   while it is right on the other carries no information this can use, so the
   rectangle is what is examined and the return code is not looked at: non-empty,
   and inside the client area.

   That test also gives the documented single-line answer its correct meaning,
   because a single-line EDIT hands back an empty rectangle, and an empty
   rectangle is not one to lay text out in. */
static Boolean credibleRect_( RECT *fr )
{
    RECT cr;

    fr->left = fr->top = fr->right = fr->bottom = 0;
    if( gEntryWnd == 0 )
        return False;
    SendMessage( gEntryWnd, EM_GETRECT, 0, (LPARAM) fr );
    if( GetClientRect( gEntryWnd, &cr ) == 0 )
        return False;
    if( fr->left < 0 || fr->top < 0 || fr->right <= fr->left
        || fr->bottom <= fr->top )
        return False;
    if( fr->right > cr.right || fr->bottom > cr.bottom )
        return False;
    return True;
}

/* The bar beside the page and nowhere else: from the top of the window down to
 * where the entry field starts.  The width is the client's right edge because
 * gridFor already took gSbW out of the columns, so the last column of cells and
 * the bar cannot overlap -- the same two facts PM holds at its 2592, where the
 * bar is moved to `gClientW - ...` beside a page of `cols * gCellPxW`. */
static void positionScrollBar( LONG clientW, LONG clientH )
{
    static Boolean sPlaced = False;
    LONG h;

    if( gSbar == 0 )
        return;
    h = clientH - gBandH - gEntryH;
    if( h < 0 )
        h = 0;
    if( MoveWindow( gSbar, clientW - gSbW, 0, gSbW, h, True ) == 0 )
        {
        winuiLog( "scrollbar: MoveWindow failed, error %lu\n",
                (unsigned long) GetLastError() );
        return;
        }
    if( !sPlaced )
        {
        sPlaced = True;
        winuiLog( "scrollbar: %d px wide (SM_CXVSCROLL), docked at x=%ld, %ld px high, right of the grid\n",
                gSbW, (long) ( clientW - gSbW ), (long) h );
        }
}

/* Where the strip goes: the client's whole width, immediately above the band,
 * which is the stack PM tiles (hardwspm.cpp:3350: the status on the floor and
 * the entry above it, the page over both). */
static void positionEntry( LONG clientW, LONG clientH )
{
    if( gEntryWnd == 0 )
        return;
    if( MoveWindow( gEntryWnd, 0, clientH - gBandH - gEntryH, clientW,
                    (LONG) gEntryH, True ) == 0 )
        {
        if( gEntryRefusals < 4 )
            {
            ++gEntryRefusals;
            winuiLog( "entry: MoveWindow failed, error %lu\n",
                    (unsigned long) GetLastError() );
            }
        }
}

/* The strip's height for a text of `lines` wrapped lines, and the reason the
 * window's grid may change with it.  PM's formula, its clamp and its floor
 * (hardwspm.cpp:1659): one line's height, one more per wrapped line, never so
 * tall that the page loses its minimum, and never shorter than one line.
 * Above the cap the height stops and the control scrolls -- the promised
 * "stays visible to N lines, then begins scrolling". */
static void entryGrowTo_( int lines )
{
    LONG maxH, want;
    RECT rc;
    int cap;

    if( gEntryWnd == 0 || gEntryH1 == 0 || gWin == 0 )
        return;
    cap = pmKitPromptLines();
    if( cap < 1 )
        cap = 1;
    if( cap > kEntryCapMax )
        cap = kEntryCapMax;
    if( lines > cap )
        lines = cap;

    GetClientRect( gWin, &rc );
    maxH = ( rc.bottom - rc.top ) - gBandH - (LONG) kMinRows * (LONG) gCellH;
    want = (LONG) gEntryH1 + (LONG) ( lines - 1 ) * (LONG) gEntryLineH;
    if( want > maxH )
        want = maxH;
    if( want < gEntryH1 )
        want = gEntryH1;
    if( want == gEntryH )
        return;

    gEntryH = (int) want;
    if( gEntryGrowLogs < 16 )
        {
        ++gEntryGrowLogs;
        winuiLog( "entry grow lines %d h %d cap %d\n", lines, gEntryH, cap );
        }
    positionEntry( rc.right - rc.left, rc.bottom - rc.top );
    /* The bar too, and by name rather than by hope.  Its dock height is
     * `clientH - gBandH - gEntryH`, so a strip that just grew has already made the
     * number the bar was built with wrong; and the bar is a sibling of the entry,
     * created after it, so wherever the two disagree the bar wins and draws over
     * the text at the right edge -- which is what this looked like from the front.
     *
     * It cannot be left to applyClientSize() below, for two reasons that are both
     * true.  That function returns as soon as it decides the *grid* has not
     * changed, and a strip grow that does not cross a cell boundary changes
     * nothing up there while still moving the bottom of the page down here.  And
     * it does not know about the bar at all: the bar is not a cell, and on the
     * console fronts there is no bar to know (src/tui/app.cpp creates a TScrollBar
     * only when THardwareInfo::windowed() is False, and this front answers True).
     *
     * PM does not have this hole because growth there is a WM_SIZE to the group
     * (hardwspm.cpp:1677 `WinSendMsg( gGroup, WM_SIZE, ... )`), whose handler
     * retiles the page -- and the bar there is a child *of the page*, so it is
     * re-docked by the page's own WM_SIZE.  Here the bar is a child of the frame
     * and docked by hand, so the hand has to move on this path too, and this is
     * the third place that hand moves: the constructor, WM_SIZE, and here. */
    positionScrollBar( rc.right - rc.left, rc.bottom - rc.top );
    /* The grid has just lost or regained the strip's pixels, and everything
     * that follows from a size change follows here too: the shadow, tvision's
     * buffer, the layout. */
    applyClientSize( rc.right - rc.left, rc.bottom - rc.top );
}

/* EN_CHANGE: the control says its text is different, which is the only moment
 * the height is worth asking about.  PM cannot afford this conversation -- its
 * MLE answers nothing on its own initiative, so that front polls an eighth of its
 * beats and distrusts a single reading (hardwspm.cpp:336 and 360).  An EDIT
 * answers when asked and answers on its own initiative when its text changes, so
 * the growth engine here is this function and the control's count.  That
 * difference belongs to the control; it is not a place where this front got to be
 * simpler than the other one.
 *
 * The same function answers a width change: WM_SIZE calls it too, because a
 * narrower window wraps the same text over more lines and the height has to
 * follow a width that moved even though the text did not. */
static void entryChanged_( void )
{
    int lines;

    /* "Not while I am counting": entryGrowTo_ ends in a client-size change and a
     * relayout, and a relayout is the sort of thing that can ask this function a
     * question.  It is less likely to matter than it was when the count was
     * arithmetic over the strip's own width -- that loop used to be a scroll bar
     * showing and hiding itself, and this front's bar neither shows nor hides
     * itself any more (it is docked by hand in entryGrowTo_ and WM_SIZE, and a
     * MoveWindow on a child window comes back as that child's WM_SIZE and not as
     * anything this file listens for) -- and a flag held across a count is cheaper
     * than re-deriving, every time it is read, that nothing on the far side of
     * that relayout can re-enter. */
    if( gEntryWnd == 0 || gEntryCounting != 0 )
        return;
    ++gEntryCounting;

    lines = entryLineCount_();
    /* The count and the shape it was taken in, while a run is short enough for
     * the lines to mean something.  Growth logs itself only when the height
     * actually moves, and "the control said three and the strip stayed one" is
     * the finding a measurement of this strip is most likely to need. */
    if( gEntryCountLogs < 24 )
        {
        ++gEntryCountLogs;
        winuiLog( "entry change chars %d lines %d h %d\n",
                (int) SendMessage( gEntryWnd, WM_GETTEXTLENGTH, 0, 0 ),
                lines, gEntryH );
        }
    if( lines <= 0 )
        {
        /* No answer from the control: keep the shape the strip has.  Silence is
         * the reading PM chose for the same silence (its 1572), for the same
         * reason -- guessing "one" folds a prompt that is three lines of text
         * into a window that shows one of them. */
        --gEntryCounting;
        return;
        }
    entryGrowTo_( lines );
    --gEntryCounting;
}

/* CR/LF pairs down to bare LFs, in place: what the control stores is the
 * platform's line ending and what submitMessage_ expects is the application's,
 * which is the same compaction pmUnCrlf_ does on the way to PM's hand
 * (hardwspm.cpp:1871).  Returns the new length. */
static int entryUnCrlf_( char *p, int n )
{
    int w = 0, i;

    for( i = 0; i < n; ++i )
        {
        if( p[ i ] == '\r' )
            {
            if( i + 1 < n && p[ i + 1 ] == '\n' )
                continue;
            p[ w++ ] = '\n';
            }
        else
            p[ w++ ] = p[ i ];
        }
    p[ w ] = 0;
    return w;
}

/* The submit.  Read the field into its own buffer, clear the control, shrink
 * the strip, and only then hand the copy over: pmPromptSubmit runs the
 * application's whole Enter path -- submitMessage_, and the "submit refused"
 * that path arrives at when a turn is already in flight -- and it must not be
 * looking at a field it can still change, nor at a buffer the clear has just
 * rewritten. */
static void entrySubmit_( void )
{
    int n, len;

    if( gEntryWnd == 0 )
        return;
    n = (int) GetWindowTextW( gEntryWnd, gEntryWide,
                              (int) (sizeof gEntryWide / sizeof gEntryWide[ 0 ]) - 1 );
    if( n < 0 )
        n = 0;
    gEntryWide[ n ] = 0;
    len = winuiWideToText( gEntryWide, gEntryHand,
                           (int) sizeof gEntryHand - 1 );
    if( len < 0 )
        len = 0;
    gEntryHand[ len ] = 0;
    len = entryUnCrlf_( gEntryHand, len );

    winuiLog( "entry: submit %d byte(s)\n", len );
    /* Clear, then ask for the one-line height by name.  The asking is not
     * caution: WM_SETTEXT does not send EN_CHANGE (measured, and it does not send
     * it for an empty string either), so a strip that three lines of text had
     * grown to would have stayed there through the submit and only come down on
     * the next keystroke or resize.  Everything a user does to this field
     * notifies; clearing it from here is the one thing that does not. */
    SetWindowTextW( gEntryWnd, L"" );
    entryGrowTo_( 1 );
    pmPromptSubmit( gEntryHand );
}

/* The control's procedure, with four meanings taken out of the stream.
 *
 * Everything the four are not goes back to the EDIT unchanged, which is the
 * point of subclassing rather than drawing a prompt: the editing, selection,
 * clipboard, undo and insertion point in this field are the platform's and
 * have been tested longer than this port has existed.
 *
 * It sits after the frame's key helpers because it reads the modifier state the
 * same way the frame does -- GetKeyState through keyStateFromMessage, since a
 * WM_CHAR says what was typed rather than who was holding it down. */
static LRESULT CALLBACK entryProc( HWND hWnd, UINT msg, WPARAM wParam, LONG lParam )
{
    switch( msg )
        {
    case WM_SYSKEYDOWN:
    case WM_SYSCHAR:
        /* The Alt channel belongs to the frame: that is where this front turns
         * an Alt chord into the tvision event the command table matches.  The
         * chord arrives here because the entry has the focus, and the stash in
         * winProc joins the keydown to its character exactly as it does when
         * the frame is the focused window. */
        if( gWin != 0 )
            return SendMessage( gWin, msg, wParam, lParam );
        break;

    case WM_CHAR:
        {
        const ushort state = keyStateFromMessage(
                                 (uchar) ((lParam >> 16) & 0xFF), lParam );
        switch( (int) wParam )
            {
        case 0x0D:
            /* Enter.  Shift asks for a newline, which is the one thing a
             * multiline EDIT already knows how to insert -- PM has to insert
             * it by hand with MLM_INSERT because its MLE gives Enter to the
             * dialog table instead (hardwspm.cpp:2103).  A bare Enter is the
             * application's submit and never reaches the control, which is the
             * same split PM makes on the same flag bit. */
            if( (state & kbShift) != 0 )
                break;
            entrySubmit_();
            return 0;
        case 0x14:
            /* Ctrl-T: the thinking blocks, folded or unfolded. */
            if( (state & kbCtrlShift) != 0 )
                {
                pmToggleThinking();
                return 0;
                }
            break;
        default:
            break;
            }
        break;
        }

    case WM_KEYDOWN:
        /* The page keys, taken before the control can spend them on itself.
         * PM takes them the same way (hardwspm.cpp:2145), and for the same
         * reason: with the entry holding the keyboard, PgUp belongs to the
         * transcript -- a user paging the conversation does not mean to scroll
         * a prompt that is showing one line of it.  The strip's own text is
         * reachable by the wheel and the arrows.
         *
         * Enter is deliberately not taken here.  WM_CHAR is the authoritative
         * message about what was typed, and taking the same Enter at both
         * layers is how one keystroke becomes two turns. */
        if( wParam == VK_PRIOR )
            {
            pmTranscriptPage( -1 );
            return 0;
            }
        if( wParam == VK_NEXT )
            {
            pmTranscriptPage( 1 );
            return 0;
            }
        break;

    case kWMMouseWheel:
        /* The wheel over the field belongs to the transcript.  PM's entry has no
         * scroll bar and its wheel rolls the conversation (the wheel-lines
         * setting), and the same hand here means the same gesture in the same
         * place on both fronts: the message comes to the child because the child
         * is what is under the pointer, and the frame is where this front's wheel
         * handler lives.  lParam is screen space on both, which is the one thing
         * that makes forwarding it intact correct. */
        if( gWin != 0 )
            return SendMessage( gWin, msg, wParam, lParam );
        break;

    default:
        break;
        }
    /* No procedure to call back means the subclass never landed, in which case
     * this is an ordinary EDIT and the control's own default is the right
     * answer.  CallWindowProc with a null address is not.  The cast is the
     * SDK's: this winuser.h declares lpPrevWndFunc as a bare `int (CALLBACK *)()`
     * rather than as the window procedure it names (measured: "Cannot convert
     * ... to 'int (__stdcall *)()'" from the compiler), and FARPROC is that
     * bare type under its usual name. */
    if( gEntryOld == 0 )
        return DefWindowProc( hWnd, msg, wParam, lParam );
#if defined( __WATCOMC__ )
    /* Watcom's winuser.h declares the first parameter as WNDPROC, not as the
     * bare FARPROC that BC5's header uses, so gEntryOld needs no cast there and
     * the SDK cast becomes an argument mismatch (E473, measured 2026-12-13).
     * Same address, same call; only the header's spelling differs. */
    return CallWindowProc( gEntryOld, hWnd, msg, wParam, lParam );
#else
    return CallWindowProc( (FARPROC) gEntryOld, hWnd, msg, wParam, lParam );
#endif
}

/* One line of the strip, in window pixels: the text line, the margin the control
 * keeps around it, and the edge the window wears.
 *
 * Asked rather than looked up.  PM had to fall back on a toolkit sample because
 * Watcom's headers carry no SV_CYENTERFIELD (hardwspm.cpp:3324); the Windows
 * answer is the control's own geometry, with one judgement in it.
 *
 * The edge is arithmetic on two rectangles and cannot be wrong: window height
 * minus client height, 4 px for the sunken edge this control wears (SM_CYEDGE is 2
 * and it is drawn twice).  The margin inside the client area is where the
 * judgement is: EM_GETRECT's vertical answer at a client height of 48 reported a
 * rectangle ending at 40, and that 8 px at the bottom is not padding the control
 * needs -- it is room it has and is not using, at that height.  Its horizontal
 * answer is a requirement: 1 px at each side, the gap it leaves between the text
 * and what it draws in.  A line of text wants the same gap above and below for
 * the same reason, so the margin is taken from the horizontal answer, which is
 * why the control is given a real width before it is asked anything. */
static void measureEntryHeight( void )
{
    RECT wr, cr, fr;
    LONG border;
    int margin, h;

    gEntryH1 = gEntryLineH;           // the floor: a line, whatever else fails
    if( GetWindowRect( gEntryWnd, &wr ) == 0
        || GetClientRect( gEntryWnd, &cr ) == 0 )
        {
        winuiLog( "entry: no geometry, error %lu: one line is %d px\n",
                (unsigned long) GetLastError(), gEntryH1 );
        return;
        }
    border = ( wr.bottom - wr.top ) - ( cr.bottom - cr.top );
    if( border < 0 )
        border = 0;
    if( credibleRect_( &fr ) )
        margin = (int) fr.left;
    else
        {
        margin = 1;
        winuiLog( "entry: no credible formatting rectangle, error %lu: assuming a %d px margin\n",
                (unsigned long) GetLastError(), margin );
        }
    if( margin < 0 || margin > 8 )
        {
        winuiLog( "entry: a %d px margin is not a margin: using 1\n", margin );
        margin = 1;
        }
    h = gEntryLineH + 2 * margin + (int) border;
    winuiLog( "entry: one line is %d px (text %d, margin %d each side, edge %ld)\n",
            h, gEntryLineH, margin, (long) border );
    if( h < gEntryLineH || h > kCellHMax * 4 )
        {
        winuiLog( "entry: %d px is not a line's height; keeping %d\n", h,
                gEntryH1 );
        return;
        }
    gEntryH1 = h;
}

/* The field itself: a multiline EDIT, a child of the frame, outside the grid.
 *
 * The style list is PM's (hardwspm.cpp:1444: MLS_WORDWRAP | MLS_BORDER over a
 * WS_TABSTOP, and no scroll bar).  ES_MULTILINE is the EDIT's word for the
 * wrapping control; ES_WANTRETURN is what lets Shift+Enter put a newline in the
 * text rather than ending up as a default-button click; WS_EX_CLIENTEDGE is the
 * sunken edge MLS_BORDER asks for.
 *
 * No WS_VSCROLL, which is worth a line because it is the style a Windows
 * programmer would reach for first: that style is not "may scroll" but "wears a
 * scroll bar", and a bar is what PM's field does not have -- one line tall, it
 * would be a bar taller than the text it scrolls, taking 17 pixels of the width
 * the message is typed in.  ES_AUTOVSCROLL alone is the pattern PM has: the
 * control keeps the caret in what is showing, and growth is what the strip does
 * with its own height instead.
 *
 * EM_LIMITTEXT is the control's own word for PM's MLM_SETTEXTLIMIT; dialogs.cpp
 * has been using this spelling of it against this SDK since the settings box. */
static void makeEntryField( HWND parent )
{
    RECT pr;

    /* A real width at birth, because the height measurement below asks the
     * control for the rectangle its text lives in, and a control one pixel wide
     * answers about a layout it is not going to have. */
    pr.left = pr.top = pr.right = pr.bottom = 0;
    GetClientRect( parent, &pr );
    gEntryWnd = CreateWindowExW( WS_EX_CLIENTEDGE, L"EDIT", 0,
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP
                                   | ES_MULTILINE | ES_WANTRETURN
                                   | ES_AUTOVSCROLL,
                                 0, 0, pr.right - pr.left,
                                 (LONG) ( 4 * gEntryLineH ),
                                 parent, (HMENU) (long) kEntryCtl,
                                 gInstance, 0 );
    if( gEntryWnd == 0 )
        {
        winuiLog( "entry: no field, error %lu: this window cannot be typed into\n",
                (unsigned long) GetLastError() );
        gEntryH = 0;
        gEntryH1 = 0;
        return;
        }
    /* The cell's font, which is what makes one line of this field the same
     * height as one row of the page above it. */
    SendMessageW( gEntryWnd, WM_SETFONT, (WPARAM) gFont, TRUE );
    SendMessageW( gEntryWnd, EM_LIMITTEXT, (WPARAM) kEntryMaxChars, 0 );
    measureEntryFont();
    measureEntryHeight();

    /* The order matters and is the whole of a subclass: keep the procedure the
     * control had, then take its place.  SetWindowLong answers with the
     * previous value, so a zero from it is the failure, not the swap. */
    gEntryOld = (WNDPROC) GetWindowLong( gEntryWnd, GWL_WNDPROC );
    if( gEntryOld == 0 )
        winuiLog( "entry: no window procedure to keep, error %lu: the field is "
                "unsubclassed and Enter belongs to the control\n",
                (unsigned long) GetLastError() );
    else if( SetWindowLong( gEntryWnd, GWL_WNDPROC, (LONG) entryProc ) == 0 )
        {
        winuiLog( "entry: subclassing failed, error %lu: Enter belongs to the "
                "control\n", (unsigned long) GetLastError() );
        gEntryOld = 0;
        }
}

//
// The transcript's bar.
//

/* The two questions the application answers about its transcript, named again
 * here the way hardwspm.cpp names them (its line 414) -- the kit's header
 * declares the entry field's asks and not these, and a driver that re-declares
 * a C symbol has to get the signature right in both trees, which is why the
 * pair sits in one extern block in each driver next to the only code that uses
 * it.  total is how many lines there are, view how many of them the page shows,
 * pos which one is at the top; pmTranscriptJump puts a line at the top and, as
 * the app's own comment says (src/tui/app.cpp:940), keeps "follow the bottom"
 * honest: the thumb at the end is the stream's end. */
extern "C" {
void pmTranscriptExtent( int *total, int *view, int *pos );
void pmTranscriptJump( int line );
}

/* The bar's width, asked of the system the way PM asks SV_CXVSCROLL
 * (hardwspm.cpp:3364, with the same `< 0 means nothing to reserve'').  Zero is
 * a possible answer and it means the bar is not made at all: a bar with no
 * pixels reserved for it is a bar drawn on top of the last column of text, and
 * the grid would lose a column without any line of the log saying where it went. */
static void measureBarWidth( void )
{
    const int w = GetSystemMetrics( SM_CXVSCROLL );

    gSbW = w > 0 ? w : 0;
}

static void makeScrollBar( HWND parent )
{
    if( gSbW == 0 )
        {
        winuiLog( "scrollbar: the system has no bar width: the transcript has no bar\n" );
        return;
        }
    /* A child of the frame, docked by hand, rather than the frame's own
     * WS_VSCROLL.  The style is the shorter way to ask for a bar and it is the
     * wrong shape here twice over: it gives the bar the whole client height --
     * including the pixels the entry field and the band own -- and it takes the
     * width off the client area by itself, which would make the bar cost a
     * column of transcript instead of the window paying for it.
     *
     * SBS_VERT is the only style it wears, and that absence is worth as much as
     * the presence: hardwspm.cpp creates its bar `WS_VISIBLE | SBS_VERT |
     * SBS_AUTOTRACK` (its line 3367), and there is no Win32 name for the last
     * of those three.  Not because BC5's headers are behind -- they are, they
     * have no WM_MOUSEWHEEL either -- but because a Win32 scroll bar control
     * sends SB_THUMBTRACK repeatedly during a drag with nothing to enable: the
     * behaviour PM asks a style bit for is the behaviour Win32 gives by default,
     * which is why the style is in no Win32 header at all (measured here: BC5's
     * winuser.h and mingw-w64's, both without it, and WM_VSCROLL's own
     * documentation says "sent repeatedly until the user releases the mouse
     * button").  Inventing a number for it would have set WS_CLIPCHILDREN and
     * been a story nobody could check.  What a drag really says is measured
     * instead: tools/bcc/entrydrive.cpp's `bardown/barmove/barup` drive the
     * thumb with the bar's own mouse messages, and the driver logs every code it
     * is sent in reply. */
    gSbar = CreateWindowExW( 0, L"SCROLLBAR", 0,
                             WS_CHILD | WS_VISIBLE | SBS_VERT,
                             0, 0, 0, 0, parent, 0, gInstance, 0 );
    if( gSbar == 0 )
        {
        winuiLog( "scrollbar: none, error %lu: the wheel still works, the bar does not\n",
                (unsigned long) GetLastError() );
        /* The width that was reserved for a bar that does not exist goes back
         * the way it came: the window was made gSbW wider than the grid at the
         * request above, and leaving it would hand the grid two columns of
         * pixels it was never planned for -- 82 columns in a window sized for 80
         * and a bar, with the last half a cell wide. */
        if( gSbW > 0 && parent != 0 )
            {
            RECT wr;

            if( GetWindowRect( parent, &wr ) != 0 )
                SetWindowPos( parent, 0, 0, 0, ( wr.right - wr.left ) - gSbW,
                              wr.bottom - wr.top,
                              SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE );
            }
        gSbW = 0;    // gridFor stops reserving pixels for a bar that does not exist
        }
}

/* positionScrollBar(), which docks the window made just above, is up by
 * positionEntry() rather than here: this file declares nothing ahead of use, and
 * entryGrowTo_() has to reach the dock -- a prompt that grows moves the bottom of
 * the page, and a bar left at its old length is a sibling of the entry that wins
 * every argument about the right edge. */

/* Tell the bar what the transcript is.
 *
 * PM's pmSyncScrollBar (its line 795) is the pattern and the guard is PM's
 * reason: a bar told the same thing twenty times a second is a bar redrawing
 * twenty times, so the triple is compared before anything is sent.
 *
 * Win32 needs none of the arithmetic PM does for the same job.  Its
 * SBM_SETSCROLLBAR takes shorts, which is why PM scales everything above 32767
 * lines and shifts the position into a 1-based range (its 815-831);
 * SBM_SETSCROLLINFO takes ints and is 0-based, so the whole scaling branch is
 * absent here and the numbers below are the transcript's own.  That is the one
 * place the two fronts' bars are knowingly not the same code, and it is a
 * difference the platform makes, not a decision to keep.
 *
 * When everything fits, PM sets the thumb to (0,0) over an empty range; here the
 * range is 0..0 with no page and SIF_DISABLENOSCROLL, because a child scroll bar
 * with a range smaller than its page is what a Win32 bar calls "nothing to do",
 * and whether it draws grey or draws a thumb full-height is asked of the host,
 * not settled here.  What matters to the user is that the bar cannot move when
 * there is nowhere to move, which is the range saying so. */
static void syncScrollBar( void )
{
    static int sLastTotal = -1, sLastView = -1, sLastPos = -1;
    SCROLLINFO si;
    int total = 0, view = 1, pos = 0;

    if( gSbar == 0 )
        return;
    pmTranscriptExtent( &total, &view, &pos );
    if( total < 0 )
        total = 0;
    if( view < 1 )
        view = 1;
    if( pos < 0 )
        pos = 0;
    if( total == sLastTotal && view == sLastView && pos == sLastPos )
        return;
    sLastTotal = total;
    sLastView  = view;
    sLastPos   = pos;
    if( gSbSyncs < 200 )
        {
        /* Two hundred rather than a dozen: a bar's whole job is a sequence of
         * these numbers, and the interesting failures are drift and lag, which
         * take more than a dozen samples to see.  The guard above, not the cap,
         * is what keeps the log from growing at repaint speed. */
        ++gSbSyncs;
        /* The three numbers the application gave and the four the bar is being
         * told, in one line: a bar that lies about the page is the failure this
         * increment can have, and the only way to see it is to have both sides
         * of the translation in the same breath. */
        winuiLog( "scrollbar: total %d view %d pos %d -> range 0..%d page %d pos %d%s\n",
                total, view, pos,
                total > view ? total - 1 : 0,
                total > view ? view : 0,
                total > view ? pos : 0,
                total > view ? "" : " (fits)" );
        }

    memset( &si, 0, sizeof si );
    si.cbSize = sizeof( SCROLLINFO );
    si.fMask  = SIF_RANGE | SIF_PAGE | SIF_POS;
    if( total > view )
        {
        si.nMin = 0;
        si.nMax = total - 1;
        si.nPage = (UINT) view;
        si.nPos = pos;
        }
    else
        {
        si.fMask |= SIF_DISABLENOSCROLL;
        si.nMin = 0;
        si.nMax = 0;
        si.nPage = 0;
        si.nPos = 0;
        }
    SendMessageW( gSbar, SBM_SETSCROLLINFO, TRUE, (LPARAM) &si );
}

/* One arrow-click of the bar, asked the way the wheel asks it.
 *
 * PM's mapping (hardwspm.cpp:2796: "line steps are wheel notches") is the whole
 * reason: the arrow sends what a notch of the wheel sends, so the application's
 * wheelLines setting scales it, and the wheel, the arrow and a page of the
 * trough cannot grow into three different step sizes.
 *
 * The coordinates are the grid's first cell, and that is a fact about this
 * front rather than a guess: with the windowed front the transcript is the whole
 * desktop (src/tui/app.cpp's initDeskTop_, the `win` branch reserves no column
 * and no bottom row), so every cell of the grid delivers a wheel to the
 * transcript.  The direction is the only part of the event carrying a decision,
 * and the bar belongs to the page it stands next to. */
static void queueWheelStep( uchar direction )
{
    queueMouse( 0, 0, gButtons, 0, direction, 0 );
}

/* The kit's keysToPage, in the shape PM's answers (hardwspm.cpp:2962): the
 * entry field owns the keys on the main screen; while a tvision dialog runs,
 * its keys belong to the window the frame's own procedure answers for, or the
 * dialog starves.  The focus moves only at the transitions, so nothing yanks
 * the caret out from under a user mid-dialog.
 *
 * On this front "the page window" is the frame: the grid is not a child, it is
 * the client area, and winProc is what turns its WM_CHAR into a tvision event. */
extern "C" void winuiKeysToPageKit( int on )
{
    if( gWin == 0 )
        return;
    if( on )
        {
        if( ++gKeysOnPage == 1 )
            {
            winuiLog( "keys: to the page (dialog 1)\n" );
            SetFocus( gWin );
            }
        }
    else
        {
        if( gKeysOnPage > 0 )
            --gKeysOnPage;
        if( gKeysOnPage == 0 )
            {
            winuiLog( "keys: back to the entry\n" );
            if( gEntryWnd != 0 )
                SetFocus( gEntryWnd );
            }
        }
}

// ---------------------------------------------------------------------------
// The frame's menu: PM's chrome, built with calls rather than from a resource
// ---------------------------------------------------------------------------
//
/* The item ids are PM's, unchanged: 1101..1110 for the commands, 1201 for the
 * about box, and 1140 up for the conversation rows -- sixteen seats, which is
 * the store's own cap (src/tui/sessions.h:85) and PM's row range (its WM_COMMAND
 * answers 1140..1155, its line 2368).  They are a contract in three places on
 * the PM side (tools/os2/atuipm.rc, pmTakeCommand at its 1020, and that
 * WM_COMMAND) and in two here, and keeping the numbers the same is what lets a
 * pick mean the same thing on both fronts.
 *
 * One part of PM's menu does not cross, and it is not a choice: atuipm.rc gives
 * its three submenus ids of their own (File 1100, Sessions 1300, About 1200),
 * and a Win32 popup has none -- measured, the driver's own dump of the live menu
 * reports id=-1 for all three.  Nothing reads those numbers on either front: PM
 * needs them because its menu is a window table, and the driver here holds the
 * Sessions popup by handle.
 *
 * What is deliberately not PM's is the way the menu gets built.  PM declares it
 * in a resource and loads it, because a PM frame with no resource segment does
 * not come up at all and its RC/2 was the only compiler in reach; here the
 * labels, their mnemonics and the keystroke each one stands for sit in the one
 * table below that `takeCommand` reads, where a mismatch between an item and its
 * chord is a line of code rather than a round trip to a machine.  A resource
 * would split the contract across a language the driver cannot check, for no
 * gain: nothing in this menu is data. */
enum
{
    kCmdHelp      = 1101,
    kCmdUndo      = 1102,
    kCmdProviders = 1103,
    kCmdSettings  = 1104,
    kCmdTheme     = 1105,
    kCmdSwitch    = 1106,
    kCmdPrompts   = 1107,
    kCmdSessions  = 1108,   // "Manage...": the dialog, and PM's Alt-N
    kCmdQuit      = 1110,
    kCmdAbout     = 1201,
    kSessRows     = 1140,   // the conversations, sixteen seats
    kSessRowMax   = 16
};

static HMENU                gMenu     = 0;    // the frame's bar
static HMENU                gSessMenu = 0;    // its Sessions popup, kept by handle
static int                  gSessPos  = -1;   // ... and where it sits in the bar
static int                  gMenuH    = 0;    // px the menu took from the client
static int                  gSessLogs = 0;    // the row sync's log budget

/* A menu pick is a keystroke the application already answers.  This is PM's
 * arrangement in full (its pmTakeCommand, 1020-1056, and the WM_COMMAND that
 * calls it at 2373): the menu is chrome, the application's hot-key table is the
 * truth, and the driver's job is to translate one into the other and log the
 * translation.  The scans are the BIOS ones -- the same numbers PM's table
 * carries, and the same ones the close box has always been answered with here
 * (0x2D, Alt-X) -- and the state is kbAltShift, the state the quit injection
 * uses, because a chord synthesised from a menu pick has no keyboard in it and
 * must not depend on GetKeyState. */
static void takeCommand( int id )
{
    struct CommandKey
        {
        int         id;
        uchar       scan;
        const char *name;
        };
    static const CommandKey kCommands[] =
        {
        { kCmdHelp,      0x23, "Alt-H help"         },
        { kCmdUndo,      0x16, "Alt-U undo"         },
        { kCmdSessions,  0x31, "Alt-N sessions"     },
        { kCmdProviders, 0x19, "Alt-P providers"    },
        { kCmdSettings,  0x17, "Alt-I settings"     },
        { kCmdPrompts,   0x13, "Alt-R prompts"      },
        { kCmdTheme,     0x14, "Alt-T theme"        },
        { kCmdSwitch,    0x1F, "Alt-S switch model" },
        { kCmdQuit,      0x2D, "Alt-X quit"         },
        { kCmdAbout,     0x1E, "Alt-A about"        }
        };

    for( unsigned i = 0; i < sizeof( kCommands ) / sizeof( kCommands[ 0 ] ); ++i )
        {
        if( kCommands[ i ].id != id )
            continue;
        TEvent event;

        makeKeyEvent( event, 0, kCommands[ i ].scan, kbAltShift );
        winuiLog( "command %d -> %s\n", id, kCommands[ i ].name );
        if( event.keyDown.keyCode != kbNoKey )
            {
            gLogVk = 0;    // no platform key behind this one; the log says so
            queueKey( event );
            }
        else
            winuiLog( "command %d: the chord made no key\n", id );
        return;
        }
    /* Unmatched, and said so: an id that reaches here is a control's
     * notification the driver has not been told about, and swallowing it in
     * silence is how a child stops answering and nobody notices. */
    winuiLog( "command %d: no chord for it\n", id );
}

/* The menu, read back off the menu object and written to the log.
 *
 * Why the driver reads its own menu, when the tool that measures everything else
 * asks the window from outside, and what an outside reader gets differs by
 * host.  On the Windows 10 target `entrydrive menu` read the three top items and
 * `menupop` opened a popup -- a window 171x209 at 138,180, with these very item
 * texts in the capture.  Under wine the same GetMenu handed back a non-null
 * handle (0x2005e) whose item count read 0 with no error set, and neither
 * SC_KEYMENU nor a posted WM_NCLBUTTONDOWN with HTMENU made a popup appear.  A
 * menu's handles and its modal loop belong to the system that made them, so an
 * outside reader is a per-host thing; this log line is not, which is why both
 * records are kept.
 *
 * One thing is the same on both, and it is a consequence of this driver rather
 * than of the system: the keyboard cannot open the menu here, because the window
 * procedure translates every key message for the grid instead of passing it to
 * DefWindowProc, which is the only thing that enters menu mode.  The bar is
 * therefore a mouse affordance -- its mouse is the owed real-pointer pass -- and
 * the keyboard path into the same commands is the chord table above, measured.
 *
 * `only` selects one popup by its position, or -1 for the bar itself. */
static void logMenu( const char *why, int only, int budget )
{
    HMENU tops[ 8 ];
    int nTops = 0;

    if( gMenu == 0 || budget <= 0 )
        return;

    if( only < 0 )
        {
        tops[ 0 ] = gMenu;
        nTops = 1;
        }
    else if( only < GetMenuItemCount( gMenu ) )
        {
        tops[ 0 ] = GetSubMenu( gMenu, only );
        nTops = tops[ 0 ] != 0 ? 1 : 0;
        }

    for( int t = 0; t < nTops; ++t )
        {
        const int n = GetMenuItemCount( tops[ t ] );
        char text[ 128 ];

        for( int i = 0; i < n && budget > 0; ++i, --budget )
            {
            const UINT st = GetMenuState( tops[ t ], (UINT) i, MF_BYPOSITION );
            const int len = GetMenuStringA( tops[ t ], (UINT) i, text,
                                            (int) sizeof text - 1, MF_BYPOSITION );

            text[ len > 0 ? len : 0 ] = 0;
            winuiLog( "menu %s: %s[%d] id=%ld %s%s%s%s\"%s\"\n", why,
                    only < 0 ? "" : "  ", i, (long) GetMenuItemID( tops[ t ], i ),
                    ( st & MF_POPUP )     ? "popup "     : "",
                    ( st & MF_SEPARATOR ) ? "separator " : "",
                    ( st & MF_CHECKED )   ? "CHECKED "   : "",
                    ( st & MF_GRAYED )    ? "grayed "    : "",
                    text );
            }
        }
}

/* The bar itself, item by item, in PM's order and PM's words
 * (tools/os2/atuipm.rc's MENU 256): one File popup carrying the dialogs, the
 * divider, Switch model, the divider, Exit; then Sessions, whose rows are the
 * store's; then About.  PM's words means its labels with its mnemonic letters
 * too -- the resource's `~' is this platform's `&', and the letter PM underlines
 * is the letter underlined here, because two fronts whose menus disagree about
 * which key answers an item is worse than either menu on its own.
 *
 * Attached with SetMenu rather than as CreateWindow's
 * hMenu argument, for one measurable reason: the menu takes a strip off the top
 * of the client area, and the honest number for what it takes is the one
 * measured around the call rather than the one SM_CYMENU quotes. */
static void makeFrameMenu( HWND parent )
{
    RECT rc0, rc1;
    HMENU file = 0, sess = 0, about = 0;

    gMenu = CreateMenu();
    if( gMenu == 0 )
        {
        winuiLog( "menu: none, error %lu: the chords still work, the bar does not\n",
                (unsigned long) GetLastError() );
        return;
        }
    file = CreatePopupMenu();
    /* The popup's handle goes through `unsigned long`, not the SDK's own
     * `UINT_PTR`: BC5's winuser.h predates that typedef -- it declares
     * AppendMenu's third parameter as plain UINT -- and a driver that names a
     * type its own SDK has never heard of does not compile on the machine the
     * port is for.  Same 32 bits, one cast that says what it is doing, and the
     * same reason this file spells WM_MOUSEWHEEL by hand. */
    AppendMenuA( file, MF_STRING, kCmdHelp,      "&Help..." );
    AppendMenuA( file, MF_STRING, kCmdUndo,      "&Undo file..." );
    AppendMenuA( file, MF_SEPARATOR, 0, 0 );
    AppendMenuA( file, MF_STRING, kCmdProviders, "&Providers..." );
    AppendMenuA( file, MF_STRING, kCmdSettings,  "&Settings..." );
    AppendMenuA( file, MF_STRING, kCmdPrompts,   "P&rompts..." );
    AppendMenuA( file, MF_STRING, kCmdTheme,     "&Theme..." );
    AppendMenuA( file, MF_SEPARATOR, 0, 0 );
    AppendMenuA( file, MF_STRING, kCmdSwitch,    "Switch &model..." );
    AppendMenuA( file, MF_SEPARATOR, 0, 0 );
    AppendMenuA( file, MF_STRING, kCmdQuit,      "E&xit" );
    AppendMenuA( gMenu, MF_POPUP, (unsigned long) file, "&File" );

    /* The door and the divider are the menu's; the rows under the divider are
     * the store's, put there by winuiSessionsMenuChangedKit.  Empty at birth is
     * PM's state too: nothing calls the seam until the first change to the
     * conversations (src/tui/app.cpp:2827-2894), so the rows arrive with the
     * first message rather than with the window. */
    sess = CreatePopupMenu();
    AppendMenuA( sess, MF_STRING, kCmdSessions, "&Manage..." );
    AppendMenuA( sess, MF_SEPARATOR, 0, 0 );
    gSessMenu = sess;
    gSessPos  = GetMenuItemCount( gMenu );
    AppendMenuA( gMenu, MF_POPUP, (unsigned long) sess, "Sessio&ns" );

    about = CreatePopupMenu();
    AppendMenuA( about, MF_STRING, kCmdAbout, "&about..." );
    AppendMenuA( gMenu, MF_POPUP, (unsigned long) about, "&About" );

    GetClientRect( parent, &rc0 );
    SetMenu( parent, gMenu );
    DrawMenuBar( parent );
    GetClientRect( parent, &rc1 );

    gMenuH = ( rc0.bottom - rc0.top ) - ( rc1.bottom - rc1.top );
    winuiLog( "menu: %d items, %ldx%ld client before, %ldx%ld after: it costs %d px\n",
            GetMenuItemCount( gMenu ),
            (long) ( rc0.right - rc0.left ), (long) ( rc0.bottom - rc0.top ),
            (long) ( rc1.right - rc1.left ), (long) ( rc1.bottom - rc1.top ),
            gMenuH );

    /* The page pays nothing for the chrome: the client area the grid was sized
     * for is put back by growing the window, which is the same decision the
     * entry field's height is (see the "planned/grown" line above) and PM's
     * reason for the row it does not spend.  Before ShowWindow, so nobody
     * watches the window resize itself. */
    if( gMenuH > 0 )
        {
        RECT wr;

        if( GetWindowRect( parent, &wr ) != 0 )
            SetWindowPos( parent, 0, 0, 0, wr.right - wr.left,
                          ( wr.bottom - wr.top ) + gMenuH,
                          SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE );
        }
    logMenu( "built", -1, 40 );
    for( int p = 0; p < GetMenuItemCount( gMenu ); ++p )
        logMenu( "built", p, 24 );
}

/* The kit's sessionsMenuChanged (src/tui/pmdialogs.h): the conversations under
 * the divider, kept in step with the store.  PM's version
 * (hardwspm.cpp:3648-3690) walks sixteen ids asking MM_ISITEMVALID and inserts,
 * checks and deletes as the counts say; here the same three calls in Windows'
 * spelling, and the same shape -- Manage and the divider stay, the rows after
 * them are rebuilt.
 *
 * Rebuilt rather than patched: the store's order is the menu's order, and a row
 * that moved would need its text, its position and its check mark all corrected.
 * Deleting by id and appending in order is three calls per row and cannot leave
 * a row in the wrong place, which is the failure that would be visible. */
extern "C" void winuiSessionsMenuChangedKit( void )
{
    if( gSessMenu == 0 )
        {
        if( gSessLogs < 2 )
            {
            ++gSessLogs;
            winuiLog( "menu rows: no Sessions menu on this window\n" );
            }
        return;
        }

    const int count  = pmSessionsCount();
    const int active = pmSessionsActive();
    const int n = count > kSessRowMax ? kSessRowMax : count;
    int shown = 0;

    for( int i = 0; i < kSessRowMax; ++i )
        DeleteMenu( gSessMenu, (UINT) ( kSessRows + i ), MF_BYCOMMAND );
    for( int i = 0; i < n; ++i )
        {
        if( AppendMenuA( gSessMenu, MF_STRING, (UINT) ( kSessRows + i ),
                         pmSessionsMenuLabel( i ) ) )
            ++shown;
        }
    if( active >= 0 && active < n )
        CheckMenuItem( gSessMenu, (UINT) ( kSessRows + active ),
                       MF_BYCOMMAND | MF_CHECKED );

    if( gSessLogs < 16 )
        {
        ++gSessLogs;
        winuiLog( "menu rows: shown %d of %d, active %d%s\n", shown, count, active,
                count > kSessRowMax ? " (the store holds more than the menu has seats)"
                                    : "" );
        logMenu( "rows", gSessPos, 24 );
        }
}

/* The grid as the shadow holds it, written to the log a row at a time.
 *
 * What the window is showing, in the only place anything can read it from
 * outside: see gDumpMsg for why the front has to be asked, PrintWindow's empty
 * success on the target, and the absence of MSAA in this SDK.
 *
 * Trailing blanks are cut and every non-printing byte becomes a dot, because the
 * point of the line is to be read by a person comparing two hosts, and the
 * attributes are already measurable where they are set: this prints what the
 * application believes it said, not a dump of memory.  Nothing here takes a
 * lock or reenters the application: the message arrives on the application's own
 * thread, between its own pumps, which is also why the shadow cannot be half
 * written while it is being read. */
static void dumpGrid( const char *why )
{
    char line[ 160 ];
    size_t r;

    winuiLog( "grid %s: %ux%u shadow, %u of it dirty\n", why,
            (unsigned) gShadowCols, (unsigned) gShadowRows, gDirtyCount );
    if( gShadowCh == 0 || gShadowCols == 0 || gShadowRows == 0 )
        return;

    for( r = 0; r < gShadowRows; ++r )
        {
        const size_t base = r * gShadowCols;
        size_t end = gShadowCols;
        size_t i;

        while( end > 0 && gShadowCh[ base + end - 1 ] == ' ' )
            --end;
        if( end == 0 )
            continue;
        for( i = 0; i < end && i < sizeof line - 1; ++i )
            {
            const uchar c = gShadowCh[ base + i ];
            line[ i ] = ( c >= 32 && c < 127 ) ? (char) c : '.';
            }
        line[ i ] = 0;
        winuiLog( "grid row %2d |%s|\n", (int) r, line );
        }
}

//
// The window procedure.
//

static LRESULT CALLBACK winProc( HWND hWnd, UINT msg, WPARAM wParam, LONG lParam )
{
    /* See winuiTraceFrameMessages: only spoken while a native dialog is up. */
    if( gTraceFrame )
        winuiLog( "frame msg %04X wParam %lX\n", msg, (unsigned long) wParam );

    /* `entrydrive grid': the one request from outside that this front answers by
     * saying what it holds.  Not a `case': a registered message is a number
     * learned at run time and C++ will not put one in a label.  Anything this
     * does not recognise still falls through to DefWindowProc at the bottom,
     * including any other window's idea of what that number might mean. */
    if( gDumpMsg != 0 && msg == gDumpMsg )
        {
        dumpGrid( "asked" );
        return 0;
        }

    switch( msg )
        {
    case WM_PAINT:
        {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint( hWnd, &ps );
        const unsigned long before = GetTickCount();

        paintWindow( hWnd, dc );
        if( gPaints <= 3 || gPaints % 256 == 0 )
            winuiLog( "paint #%lu in %lu ms (%lu runs total, %lu draws reached the "
                    "window)\n", gPaints,
                    (unsigned long) (GetTickCount() - before), gRuns, gWindowDraws );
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
        /* The third argument is "does this window have a menu bar", and it is
         * asked rather than assumed because the answer changes what the system
         * adds to the height: a menu bar is chrome the client area does not have,
         * so a minimum computed with FALSE is a minimum that cannot hold its
         * rows once the menu exists.  The driver knows whether it made one. */
        AdjustWindowRect( &frame, (DWORD) GetWindowLong( hWnd, GWL_STYLE ),
                          gMenu != 0 ? TRUE : FALSE );
        frameW = frame.right - frame.left;
        frameH = frame.bottom - frame.top;
        mmi->ptMinTrackSize.x = (LONG) kMinCols * gCellW + gSbW + frameW;
        /* Both strips are part of "too small" for the same reason they are part
         * of the grid's height: the client area has to hold kMinRows rows *and*
         * the sentence under them *and* the field to type the next message in.
         * Leaving either out would let the window manager resize to a client
         * area where gridFor clamps the rows up and the chrome covers the last
         * row -- two definitions of the minimum again.  The bar's column belongs
         * to the width for the same reason: kMinCols is a number of columns the
         * client area has to hold, and a minimum with no room for the bar is a
         * minimum gridFor cannot reach, since the bar's pixels come off first. */
        mmi->ptMinTrackSize.y = (LONG) kMinRows * gCellH + gBandH + gEntryH
                                + frameH;
        mmi->ptMaxTrackSize.x = (LONG) kMaxCols * gCellW + gSbW + frameW;
        /* The strip rides the maximum too: at the tallest the window goes, the
         * entry field must still be able to reach its cap, or "grow to N lines"
         * stops meaning anything for a user who maximises. */
        mmi->ptMaxTrackSize.y = (LONG) kMaxRows * gCellH + gBandH + gEntryH
                                + frameH;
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
            positionEntry( rc.right - rc.left, rc.bottom - rc.top );
            positionScrollBar( rc.right - rc.left, rc.bottom - rc.top );
            /* The page's height is the bar's `view`, so a resize that gained or
             * lost a row is a change of extent even when the transcript did not
             * move.  The wait loop's sync would catch it a beat later; a dragged
             * window paints between beats, and a thumb sized for the old row
             * count is what the drag shows. */
            syncScrollBar();
            /* A narrower window wraps the same text over more lines, so the
             * strip asks the question again -- the width the last count was
             * taken over is the number that changed, not the text.  It costs a
             * handful of GetTextExtentPoint32 calls per resize step, and the
             * strip is never left one line short of its own text. */
            entryChanged_();
            }
        return 0;

    case WM_VSCROLL:
        /* The bar moving, in the four directions it can.
         *
         * The mapping is hardwspm.cpp's (its 2784-2816) because it is the one
         * this application's behaviour was built around: an arrow is a wheel
         * notch, the trough is the same page step PgUp and the wheel already
         * page with, and the thumb tells the transcript directly -- the view
         * jumps while the button is held -- the behaviour PM asks a style bit
         * for, and Win32 gives without being asked (see makeScrollBar for what
         * that cost to find out).
         * ENDSCROLL and friends answer nothing: the view is already where the
         * last track said to put it.
         *
         * The thumb's number goes to pmTranscriptJump as it stands, one-based
         * arithmetic nowhere in sight: PM adds and subtracts 1 because its
         * SBM_SETSCROLLBAR range starts at 1 (its 837-839) and this front set a
         * range that starts at 0, so `pos` here is already the line the app
         * counts.  Two hosts and two SDKs; the arithmetic belongs to whoever
         * numbered the range.
         *
         * Both candidate positions are logged.  The documentation says HIWORD of
         * wParam carries the thumb's place, and that HIWORD of lParam does
         * instead when the scroll info was set with SIF_TRACKPOS -- which it is
         * not.  A bar that jumped to the wrong line would be argued from those
         * two numbers, so they are both in the log rather than one in the code
         * and an assumption in the comment.  Two hundred of them, for the same
         * reason as the sync log's budget: an arrow held for a second is twenty
         * events, and the sequence is what is under test.
         *
         * One thing the burst itself taught, because it showed up as a hang
         * first: a scroll bar takes the mouse when its button goes down and runs
         * a message loop of its own until the button comes up.  The application
         * is not in its event loop while that lasts.  The measurement is the
         * driver's own beat counter, printed every 64th wait: beats arrive one
         * per 1.3 s through the run-up (#320, #384, #448, #512, #576, #640), then
         * a held trough gives 39 page-downs and ENDSCROLL with no wait line at
         * all, and #704 follows the release.  Two seconds of nothing after that
         * is one line, which is what two seconds of nothing looks like.  So a
         * page step here goes straight from the control into the transcript, past
         * the application's own turn at the keyboard, and a wheel event queued by
         * an arrow waits in the queue until the hand lets go.  Wine, holding the
         * button with posted messages; on the box a posted press repeats not at
         * all, which is a limit of the tool rather than of the platform.  That is
         * the platform's arrangement, not this driver's; writing it down because
         * the alternative is reading it as a frozen application the next time it
         * shows up, and because the first version of this claim rested on a
         * 512-beat log period that could not have distinguished a stall from an
         * idle application at all. */
        {
        const int code = (int) LOWORD( wParam );
        const int posW = (int) (short) HIWORD( wParam );
        const int posL = (int) (short) HIWORD( lParam );

        ++gSbDepth;
        if( gSbDepth > 1 && gSbVsbLogs < 200 )
            {
            ++gSbVsbLogs;
            winuiLog( "vsb RE-entered, depth %d, code=%d\n", gSbDepth, code );
            }
        if( gSbVsbLogs < 200 )
            {
            ++gSbVsbLogs;
            winuiLog( "vsb code=%d pos w=%d l=%d\n", code, posW, posL );
            }
        switch( code )
            {
        case SB_LINEUP:
            queueWheelStep( mwUp );
            break;
        case SB_LINEDOWN:
            queueWheelStep( mwDown );
            break;
        case SB_PAGEUP:
            pmTranscriptPage( -1 );
            break;
        case SB_PAGEDOWN:
            pmTranscriptPage( 1 );
            break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            pmTranscriptJump( posW );
            break;
        default:
            break;
            }
        --gSbDepth;
        return 0;
        }

    case WM_COMMAND:
        /* A menu pick first, before the child notifications below: for a menu
         * the source is the frame and `HIWORD(wParam)` is 0, while a control's
         * notification code is never 0, so the two never ask for the same
         * branch.  PM's order is the same (its 2348: the entry's MLN_* first
         * because PM delivers those through this same door, the rows next, the
         * table last); here the field's EN_CHANGE is the only control
         * notification, and it is the branch below.
         *
         * The conversation rows are not a chord -- the payload is an index, and
         * the application's own switch verb is what the row means.  This runs on
         * the window procedure's stack, which is the shape pmPromptSubmit has
         * always had, and the range is the same contract PM's resource and
         * driver share (1140..1155). */
        if( HIWORD( wParam ) == 0 )
            {
            const int id = (int) LOWORD( wParam );

            if( id >= kSessRows && id < kSessRows + kSessRowMax )
                {
                winuiLog( "menu: session row %d\n", id - kSessRows );
                pmMenuSessionChosen( (unsigned) ( id - kSessRows ) );
                return 0;
                }
            takeCommand( id );
            return 0;
            }
        /* One notification from one child: the field's text is different, and
         * its height may be the thing that has to follow.
         *
         * Which ways of changing the text produce that notification is measured,
         * not assumed (tools/bcc/probe_entry_rect.cpp): typed characters do, and
         * EM_REPLACESEL does -- which is what a Ctrl-V inside the control uses --
         * and WM_SETTEXT does not, in either direction, not even when the string
         * it is given is different.  Every path a user takes to change this field
         * is one of the first two, so the fast path covers the front.  What it
         * does not cover is a program setting the text with WM_SETTEXT or
         * SetWindowText from inside this process, and the rule that follows is
         * stated where the only such caller lives (entrySubmit_, which clears the
         * field and asks for the recount itself rather than waiting for a
         * notification that was measured not to come).
         *
         * The id is accepted alongside the handle: the handle is what this SDK
         * sends and what the documentation says, and a listener that insists on
         * one of two ways of being addressed is a listener that misses messages. */
        if( gEntryWnd != 0 && HIWORD( wParam ) == EN_CHANGE
            && ( (HWND) lParam == gEntryWnd || LOWORD( wParam ) == kEntryCtl ) )
            {
            entryChanged_();
            return 0;
            }
        return DefWindowProc( hWnd, msg, wParam, lParam );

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
        /* The keyboard belongs to the entry field whenever a tvision modal is
         * not holding it over the page.  That includes the case this window
         * gets most: a click anywhere on the grid activates the frame, and the
         * answer to "where do my keys go" is the field the message is typed in,
         * not a window that draws cells.  It is also what puts the keys back
         * when a native dialog closes and the dialog manager hands focus to the
         * owner window rather than to the owner window's child. */
        if( gEntryWnd != 0 && gKeysOnPage == 0 )
            {
            SetFocus( gEntryWnd );
            return 0;
            }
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
         * in pumpMessages is what guarantees the wait ends.  A SYS keydown is
         * the Alt chord, and the message number is what says so: see
         * keyStateFromMessage for why the flag is not looked up alone. */
        gStashValid = True;
        gStashVk = (ushort) wParam;
        gStashScan = (uchar) ((lParam >> 16) & 0xFF);
        gStashState = keyStateFromMessage( gStashScan, lParam,
                                           msg == WM_SYSKEYDOWN );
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
        gEntryWnd = 0;           // the same for the field, and for the
        gEntryOld = 0;           //   procedure kept to answer for it
        gSbar = 0;               // and for the bar, which was a child too
        /* The menu goes with the window -- the system destroys a menu attached
         * with SetMenu when the window dies -- so these are not freed here; they
         * are forgotten, which matters because the kit can still be asked to
         * refresh rows by an application finishing its exit, and a stale HMENU is
         * a handle into somebody else's object.  Null says what is true. */
        gMenu = 0;
        gSessMenu = 0;
        gSessPos = -1;
        gKeysOnPage = 0;         // nothing is holding the keyboard any more
        releasePaintSurface();   // the surface was a child of this window's DC
        /* Totals here rather than only in the destructor: a windowed front that
         * is closing does not always reach it, and a count that prints only on
         * the path that finished is a count of that path. */
        winuiLog( "destroy: %lu paints, %lu run draws, %lu draws reached the window "
                "-- %s\n", gPaints, gRuns, gWindowDraws,
                gPaints != 0 && gWindowDraws == gPaints
                    ? "composing on a bitmap, one copy per paint"
                    : "drawing on the window directly" );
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

    /* The name `entrydrive grid' posts, learned here rather than guessed by both
     * sides.  RegisterWindowMessageA is the name this SDK has: BC5's winuser.h
     * declares RegisterWindowMessageA/W and nothing else of the kind (grep of the
     * whole INCLUDE tree for RegisterClipboardMessage finds the name nowhere),
     * and that matters because in later SDKs RegisterClipboardMessage is not a
     * call at all but the fixed constant WM_USER+501 -- 0x05F5, printed by
     * msgprobe.c -- so a program using the old name and a program using the new
     * one would be speaking two different messages while both looked correct.
     * Registered numbers are allocated per session, and the same string is the
     * same number: measured on wine, two calls answered 0xC02D and a string one
     * character longer answered 0xC02E, with WM_USER at 0x0400 to show the range.
     * A failure is not fatal: the verb says so and the front never sees it. */
    gDumpMsg = RegisterWindowMessageA( "atui.dumpgrid" );
    winuiLog( "grid: the reader answers message 0x%04X%s\n",
            (unsigned) gDumpMsg, gDumpMsg == 0 ? " (registration failed: no grid dump)" : "" );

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
    /* The entry field's plan is the same argument one strip up: the height it
     * will take has to be known before the client area is asked for, or the
     * field either steals the last row of the grid or hangs off the bottom.
     *
     * One number is not knowable yet -- the room the control keeps around its
     * text, which is only answerable with the control existing.  Everything else
     * is: the field is given the cell's own font, so one line of it is gCellH by
     * construction rather than by hope.  So the plan is one text line plus the
     * two edges a sunken control wears, and the window is corrected to the
     * measured height below before it is ever shown.  The plan can err by the
     * control's internal padding, one or two pixels at most, and the correction
     * pays for it; what it cannot do is leave the client area holding fewer rows
     * than the grid was computed with, because the rows asked for are rows the
     * client area holds and the strip's pixels come on top of them. */
    gEntryLineH = gCellH;
    gEntryH = gEntryLineH + 2 * (int) GetSystemMetrics( SM_CYEDGE );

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
    /* The bar's column is paid for by the window, not by the grid: PM's width
     * is `gCols * gCellPxW + gSbW` (its line 3391) for exactly the reason
     * gridFor now subtracts gSbW -- the two halves of one decision, asked and
     * spent in the same units.  Asked here, before the window exists, because
     * gSbW is also what the first gridFor call reads. */
    measureBarWidth();
    want.right = (LONG) gCols * gCellW + gSbW;
    want.bottom = (LONG) gRows * gCellH + gBandH + gEntryH;
    AdjustWindowRect( &want, style, FALSE );
    winuiLog( "asking for %ldx%ld client (%ldx%ld window) for a %dx%d grid, a %d px band, a %d px entry and a %d px bar\n",
            (long) (gCols * gCellW + gSbW),
            (long) (gRows * gCellH + gBandH + gEntryH),
            (long) (want.right - want.left), (long) (want.bottom - want.top),
            (int) gCols, (int) gRows, gBandH, gEntryH, gSbW );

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
    /* The field next, for the same reason the band comes before the grid: its
     * height is what gridFor takes off the client area, so the grid the rest of
     * this constructor computes is the grid the window is wearing. */
    makeEntryField( gWin );
    if( gEntryWnd != 0 && gEntryH1 != gEntryH )
        {
        /* The plan was wrong by a couple of pixels, and the window says so and
         * pays for it -- before ShowWindow, so nobody watches it happen.  A
         * client area that is the grid plus the chrome is the one definition of
         * the window's size this driver has; leaving the difference behind
         * would put it in the gap between the transcript and the strip, where
         * it reads as a line nobody drew. */
        const LONG d = (LONG) gEntryH1 - (LONG) gEntryH;
        RECT wr;

        winuiLog( "entry: planned %d px, the control says %d: the window is %s %ld px\n",
                gEntryH, gEntryH1, d > 0 ? "grown" : "shrunk",
                (long) ( d > 0 ? d : -d ) );
        gEntryH = gEntryH1;
        if( GetWindowRect( gWin, &wr ) != 0 )
            SetWindowPos( gWin, 0, 0, 0, wr.right - wr.left,
                          ( wr.bottom - wr.top ) + d,
                          SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE );
        }
    /* The bar last of the three children, and it is the only one of them whose
     * pixels are asked for twice -- once from the window, in the width computed
     * above, and once from itself, in positionScrollBar below.  Creating it here
     * rather than before the entry means the strip's height is settled when the
     * bar is asked how tall the page is. */
    /* The menu before the bar, so the bar is asked how tall the page is after
     * the chrome has taken its strip and the window has paid it back: the two
     * corrections this constructor makes -- the entry's 2 px and the menu's --
     * both land before a single pixel is laid out. */
    makeFrameMenu( gWin );
    makeScrollBar( gWin );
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
    positionEntry( want.right - want.left, want.bottom - want.top );
    positionScrollBar( want.right - want.left, want.bottom - want.top );
    syncScrollBar();
    /* The keyboard starts in the field.  WM_SETFOCUS would put it there as
     * much as a click anywhere on the window does, and does not on this path:
     * the frame had the focus since CreateWindow and nothing has taken it away,
     * so a window that waits for the message is a window you have to click
     * before you can type in. */
    if( gEntryWnd != 0 )
        SetFocus( gEntryWnd );
    winuiLog( "window: grid %dx%d cells of %dx%d, client %ldx%ld, entry %d px (line %d), band %d px, bar %d px, keys %s\n",
            (int) gCols, (int) gRows, gCellW, gCellH,
            (long) (want.right - want.left), (long) (want.bottom - want.top),
            gEntryH, gEntryLineH, gBandH, gSbW,
            gEntryWnd != 0 ? "in the field" : "on the frame" );
}

THardwareInfo::~THardwareInfo()
{
    winuiLog( "done: %lu paints, %lu runs, %lu keys, %lu waits\n",
            gPaints, gRuns, gKeysIn, gWaits );
    /* What the window itself was asked to do, which is the number the double
     * buffer exists to make small: with a surface it is exactly one copy per
     * paint, and the fill and every run of text land on the bitmap instead. */
    winuiLog( "done: %lu draws reached the window in %lu paints -- %s\n",
            gWindowDraws, gPaints,
            gPaints != 0 && gWindowDraws == gPaints
                ? "composing on a bitmap, one copy per paint"
                : "drawing on the window directly" );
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
    /* The first five and then every 64th beat.  Sixty-four because of what this
     * line has to be able to answer: a scroll bar whose button is held runs a
     * message loop of its own, and the only way to see that the application is
     * not in *its* loop during a hold is to be able to count beats inside the
     * hold.  A hold is about a second, a beat is the poll timeout (20 ms
     * measured), so a stall is fifty-odd beats -- and at a period of 512 the
     * absence of a line said nothing at all, which is how a claim about a stall
     * got written here on weaker evidence than it looked like it had. */
    if( gWaits <= 5 || gWaits % 64 == 0 )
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
            {
            gLogVk = 0;    // no platform key behind this one; the log says so
            queueKey( event );
            }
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
        /* The bar is told what the page is once a beat, which is where
         * hardwspm.cpp calls pmSyncScrollBar and for its reason: a transcript
         * grows while the application is busy streaming, with no window message
         * and no repaint that the bar would otherwise hear about.  The cost is
         * two pointer reads and three comparisons on the way to a return, which
         * is what the unchanged guard in syncScrollBar is for. */
        syncScrollBar();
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
   duration arithmetic, which survives a wrap when it is a subtraction.

   The spelling is behind the same #if as the header's, because the header's
   `#else` branch (uint64_t noexcept) is what Watcom sees -- v2 does not define
   __BORLANDC__, and defining the Borland shape next to that declaration is
   E385, an overload with a different return type (measured 2026-12-13).  Same
   GetTickCount under both; the /55 in getTickCount() is 32 bits either way. */
#if defined( __BORLANDC__ )
uint32_t THardwareInfo::getTickCountMs()
{
    return GetTickCount();
}
#else
uint64_t THardwareInfo::getTickCountMs() noexcept
{
    return GetTickCount();
}
#endif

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
