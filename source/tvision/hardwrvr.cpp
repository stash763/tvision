/*------------------------------------------------------------*/
/* filename -       hardwrvr.cpp                              */
/*                                                            */
/* function(s)                                                */
/*                  Member variables for THardwareInfo class  */
/*                                                            */
/*------------------------------------------------------------*/
/*
 *      Turbo Vision - Version 2.0
 *
 *      Copyright (c) 1994 by Borland International
 *      All Rights Reserved.
 *
 */

#define Uses_TKeys
#define Uses_TEvent
#define Uses_TScreen
#define Uses_THardwareInfo
#define Uses_TSystemError
#include <tvision/tv.h>
#include <dos.h>
#include <iostream.h>

#if defined( __FLAT__ )

BOOL THardwareInfo::insertState = True;
THardwareInfo::PlatformType THardwareInfo::platform = THardwareInfo::plDPMI32;
HANDLE THardwareInfo::consoleHandle[3];
DWORD THardwareInfo::consoleMode;
DWORD THardwareInfo::pendingEvent;
INPUT_RECORD THardwareInfo::irBuffer;
CONSOLE_CURSOR_INFO THardwareInfo::crInfo;
CONSOLE_SCREEN_BUFFER_INFO THardwareInfo::sbInfo;

#include "keycvt.h"   // the four tables: one copy, every front
#else

Boolean THardwareInfo::dpmiFlag;
ushort THardwareInfo::colorSel;
ushort THardwareInfo::monoSel;
ushort THardwareInfo::biosSel;

#endif

#if defined( __FLAT__ )

/* Two compilers build this front, and the guard says so because the bodies are
   shared rather than duplicated: Borland's, which had it from the start, and Open
   Watcom, which links the same Win32 console API from a different compiler.  Only
   three places in here are Borland's own -- INT 10 and the BIOS registers, the
   DOS-extender test in the constructor, and the width of getTickCountMs()'s
   return type, which hardware.h splits by compiler -- and each is marked where it
   stands.  Everything else is one front with two compilers.

   What this replaces for Watcom: source/platform/win32con.cpp, the modern layer's
   console adapter.  That file cannot be compiled by either of these compilers --
   it is C++11 (`using` aliases, constexpr) and both stop at C++98 -- so a legacy
   Windows console image has always had exactly one possible driver, this one.  It
   is also the driver the Windows GUI image does not use: that one is
   source/winui/hardwwin.cpp, and ATUI_WINUI is what keeps the two apart.

   `__NT__` on the Watcom half is not decoration, and it is this file's own trap
   rather than hardware.h's.  __FLAT__ -- the guard one level up -- is defined for
   BOTH Watcom targets (macro dump: -bt=nt gives __NT__ _WIN32 __FLAT__, -bt=os2
   gives __OS2__ __FLAT__), so a guard that named the compiler alone compiled this
   Win32 front into the OS/2 build as well, where the OS/2 headers declare none of
   it: 21 errors, starting `symbol 'GetModuleHandle' has not been declared` and
   `STD_INPUT_HANDLE has not been declared`, measured on the file in the tree.  The
   Borland half stays unqualified because BC5 builds this for Win32 and defines no
   __NT__ -- testing it there would switch BC5's own console front off. */
#if defined( __BORLANDC__ ) || \
    ( defined( __WATCOMC__ ) && defined( __NT__ ) )

#ifdef __BORLANDC__
#define INT10   { __emit__( 0xCD ); __emit__( 0x10 ); }
#endif

static void *getModuleProc(const char *modName, const char *procName)
{
    HMODULE mod = GetModuleHandle(modName);
    return mod != 0 ? GetProcAddress(mod, procName) : 0;
};

// These methods are not available on DPMI32 and cannot be linked statically.
// GetNumberOfConsoleMouseButtons joins the list for a second reason: it is Windows
// 2000, and Borland's own import library has a stub for it, so calling it directly
// links cleanly here and stops the program in the loader on Windows 98 and NT 4.

static BOOL (WINAPI * pSetConsoleActiveScreenBuffer)(HANDLE);
static BOOL (WINAPI * pOpenClipboard)(HWND);
static BOOL (WINAPI * pCloseClipboard)();
static HANDLE (WINAPI * pSetClipboardData)(UINT, HANDLE);
static HANDLE (WINAPI * pGetClipboardData)(UINT);
static BOOL (WINAPI * pEmptyClipboard)();
static BOOL (WINAPI * pGetNumberOfConsoleMouseButtons)(DWORD *);

/* The shadow of the console buffer, and the frame's worth of cells waiting to be
   told to it.

   Why this exists is a property of the classic writer rather than of this front:
   it does not diff.  A view is drawn by filling it with background and writing the
   text over it -- TView::drawView() -> the view's draw() -> writeChar(' ',...),
   then writeStr() -- and TVWrite::L50 calls screenWrite() for the run whether or
   not the cell changed.  A driver that forwards whatever it is handed therefore
   puts *two* states on the screen for every repaint, the second of which is blank.
   Streaming an answer is a repaint per character, which is a flicker over the
   whole response area; and a repaint that changes nothing still costs the screen.
   Both were measured on the Windows console image with tools/pty's stream case
   (2026-12-14, `MODEL_REPEAT=6 MODEL_CHUNK_MS=60`): 42,220 bytes a second at the
   terminal while an answer arrived and 2,499 bytes a second sitting idle, against
   10,124 and 139 for the Linux front, whose driver does diff.  Nearly 4,000
   separate writes in four seconds is the same number read the other way.

   Remembering what the console holds makes a repaint cost what changed instead of
   what was drawn, and holding the writes until the application goes looking for an
   event collapses fill-and-text back into one state -- what reaches the screen is
   the difference between the last frame and this one.  `hardwvos2.cpp` does exactly
   this for OS/2, for exactly these reasons and with the same numbers quoted; and
   `source/platform/hardware.cpp` does it for every platform with a modern driver,
   which is why this was never visible on Linux.  This file is the last front in the
   tree that forwarded straight through.

   What is *not* guessed: a cell whose attribute is 0xFF and whose character is 0
   means "nothing that matches this has ever been written here", and no real cell
   collides with it because the writer never sends a NUL.  An unknown cell is sent
   rather than suppressed, so the one direction this can be wrong in costs bytes
   rather than pixels.  The shadow starts unknown, and every path that lets the
   console change underneath it -- a clear, a mode change, a buffer swap -- makes it
   unknown again.

   The caret waits with the cells, for the same reason and with the same argument:
   the frame that moved it may not be the frame that is looked at. */
static CHAR_INFO      *gShadow      = 0;    // what the console was last told
static uchar          *gDirty       = 0;    // 1 where the shadow is ahead of it
static ushort          gShadowCols  = 0;
static ushort          gShadowRows  = 0;
static unsigned long   gDirtyCount  = 0;
static short           gCaretX      = -1;   // <0: nothing waiting
static short           gCaretY      = 0;

static size_t shadowCells()
{
    return (size_t) gShadowCols * gShadowRows;
}

/* Nothing outstanding: the console holds what the shadow says, either because it
   always did or because whatever it held has just been painted over. */
static void forgetPending()
{
    if( gDirty != 0 )
        memset( gDirty, 0, shadowCells() );
    gDirtyCount = 0;
    /* The caret waits with the cells, so "nothing is waiting" has to mean the caret
       too.  Both callers are followed by a redraw that asks for a caret again -- a
       clear is followed by the frame that clears and repaints, and a shadow that
       changed size has no room for a position computed against the old one. */
    gCaretX = -1;
}

/* Drop the shadow, so that the next write of any cell goes out whatever the screen
   is believed to hold.  Used by every path that makes the console change by
   something other than a cell this driver wrote. */
static void forgetScreen()
{
    if( gShadow == 0 )
        return;
    for( size_t i = 0; i < shadowCells(); ++i )
        {
        gShadow[i].Char.AsciiChar = 0;
        gShadow[i].Attributes = 0xFF;
        }
    forgetPending();
}

/* A clear by FillConsoleOutput* really does leave the buffer holding spaces in the
   default attribute, and that is what this front's clearScreen() just wrote, so
   recording it is not a guess.  When the caller's width is not the width of the
   buffer the fill's linear w*h cells do not map onto rows the way the shadow is
   indexed, and then the honest answer is to forget rather than to model it. */
static void rememberScreenCleared( ushort w )
{
    if( gShadow == 0 )
        return;
    if( w != gShadowCols )
        {
        forgetScreen();
        return;
        }
    for( size_t i = 0; i < shadowCells(); ++i )
        {
        gShadow[i].Char.AsciiChar = ' ';
        gShadow[i].Attributes = 0x07;
        }
    forgetPending();                // the clear covers whatever was waiting
}

/* The shadow is as big as the screen, and the screen is not known at load time:
   the constructor reads it, setScreenMode can change it, and a resize event makes
   the application ask again.  So this is called before every write rather than
   once, and changing size means dropping what was remembered -- a cell that moved
   is not the cell that was written. */
static Boolean ensureShadow()
{
    const ushort cols = THardwareInfo::getScreenCols();
    const ushort rows = THardwareInfo::getScreenRows();

    if( gShadow != 0 && gShadowCols == cols && gShadowRows == rows )
        return True;

    delete[] gShadow;
    delete[] gDirty;
    gShadow = new CHAR_INFO[(size_t) cols * rows];
    gDirty = new uchar[(size_t) cols * rows];
    gShadowCols = cols;
    gShadowRows = rows;
    if( gShadow == 0 || gDirty == 0 )
        {
        gShadow = 0;
        gDirty = 0;
        gShadowCols = gShadowRows = 0;
        gDirtyCount = 0;
        return False;
        }
    forgetScreen();
    return True;
}

/* Put one run of cells on the screen.  The run comes out of the shadow, which is
   the reason a flush can be a handful of WriteConsoleOutput calls instead of one
   per cell the application drew.  The handle is a parameter rather than a reach into
   the class: `consoleHandle` is private to THardwareInfo, and a driver's file-static
   helper has no business widening that for the sake of three lines -- the member
   functions that end this frame pass it in. */
static void writeRun( HANDLE out, ushort x, ushort y, ushort len )
{
    COORD size;
    COORD from = { 0, 0 };
    SMALL_RECT to;

    if( len == 0 )
        return;
    size.X = len;
    size.Y = 1;
    to.Left = x;    to.Top = y;
    to.Right = x + len - 1;  to.Bottom = y;
    WriteConsoleOutput( out, gShadow + (size_t) y * gShadowCols + x,
                        size, from, &to );
}

/* Send what has been drawn and not yet sent, in as few writes as the screen will
   take: one per run of changed cells, which for a line of text is one for the line
   and one for what used to be there past its end.  This is the only place cells
   reach the console, which is what makes a repaint that changed nothing cost
   nothing at all.

   The caret is *not* gated on there being dirty cells, and the loop is written with
   the test in its condition rather than as an early return above the whole function
   for that reason.  A frame that moves the caret and changes no cell is ordinary --
   a dialog coming up hides the caret, a prompt moves it without redrawing anything
   -- and a flush that returned for want of dirty cells would drop that request on
   the floor, leaving the console cursor where the last written run ended.  Measured
   the hard way: with the early return in place the pty harness reported the cursor
   at the end of a row where the pre-shadow driver reported it inside the box.

   It goes last for the same reason.  Cells move the console cursor as a side effect
   of being written, so the order that leaves the screen showing what the frame meant
   is cells first, caret second, whatever order the frame asked for. */
static void flushCells( HANDLE out )
{
    if( gShadow == 0 )
        return;
    if( gShadowCols != THardwareInfo::getScreenCols()
        || gShadowRows != THardwareInfo::getScreenRows() )
        {
        // A screen that changed size under a frame drawn for the old one: nothing
        // may be written on the strength of where the old one's cells went.
        forgetScreen();
        return;
        }

    for( ushort y = 0; gDirtyCount != 0 && y < gShadowRows; ++y )
        {
        const size_t row = (size_t) y * gShadowCols;
        ushort x = 0;

        while( x < gShadowCols )
            {
            if( !gDirty[row + x] )
                {
                ++x;
                continue;
                }
            const ushort start = x;

            while( x < gShadowCols && gDirty[row + x] )
                {
                gDirty[row + x] = 0;
                --gDirtyCount;
                ++x;
                }
            writeRun( out, start, y, (ushort) ( x - start ) );
            }
        }
    gDirtyCount = 0;                    // whatever the counting did, the screen is current

    if( gCaretX >= 0 )
        {
        COORD pos;

        pos.X = gCaretX;
        pos.Y = gCaretY;
        SetConsoleCursorPosition( out, pos );
        gCaretX = -1;
        }
}

// Constructor for 16-bit version is in HARDWARE.ASM

THardwareInfo::THardwareInfo()
{
#ifdef __BORLANDC__
    if( getModuleProc("KERNEL32", "Borland32") != 0 )
        platform = plDPMI32;
    else
        platform = plWinNT;
#else
    /* A Watcom `-bt=nt` image is a PE32 process: the loader put it there, there is
       no DOS extender underneath it, and so nothing to ask.  Every
       `platform != plDPMI32` test below takes its NT branch, which is why the
       INT 10 query in getScreenMode() is the only thing in this file that Borland
       has and Watcom does not. */
    platform = plWinNT;
#endif

    consoleHandle[cnInput] = GetStdHandle( STD_INPUT_HANDLE );
    consoleHandle[cnOutput] = GetStdHandle( STD_OUTPUT_HANDLE );
    if (!GetConsoleMode( consoleHandle[cnInput], &consoleMode ))
        {
        cerr << "Error: standard input is being redirected or is not a "
                "Win32 console." << endl;
        ExitProcess(1);
        }
    GetConsoleCursorInfo( consoleHandle[cnOutput], &crInfo );
    GetConsoleScreenBufferInfo( consoleHandle[cnOutput], &sbInfo );

    if( platform == plWinNT )
        {
        consoleHandle[cnStartup] = consoleHandle[cnOutput];
        consoleHandle[cnOutput] = CreateConsoleScreenBuffer(
            GENERIC_READ | GENERIC_WRITE,
            0,
            0,
            CONSOLE_TEXTMODE_BUFFER,
            0);
        // Force the screen buffer size to match the window size.
        // The Console API guarantees this, but some implementations
        // are not compliant (e.g. Wine).
        sbInfo.dwSize.X = sbInfo.srWindow.Right - sbInfo.srWindow.Left + 1;
        sbInfo.dwSize.Y = sbInfo.srWindow.Bottom - sbInfo.srWindow.Top + 1;
        SetConsoleScreenBufferSize(consoleHandle[cnOutput], sbInfo.dwSize);
        }

    consoleMode |= ENABLE_WINDOW_INPUT; // Report changes in buffer size
    consoleMode &= ~ENABLE_PROCESSED_INPUT; // Report CTRL+C and SHIFT+Arrow events.
    consoleMode &= ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT); // Report Ctrl+S.
    SetConsoleMode( consoleHandle[cnInput], consoleMode );
    // The following flags were introduced in later Windows versions, so use a
    // separate call to SetConsoleMode, just in case it fails.
    consoleMode |= ENABLE_EXTENDED_FLAGS;   /* Disable the Quick Edit mode, */
    consoleMode &= ~ENABLE_QUICK_EDIT_MODE; /* which inhibits the mouse.    */
    SetConsoleMode( consoleHandle[cnInput], consoleMode );

    pSetConsoleActiveScreenBuffer =
        (BOOL (WINAPI *)(HANDLE)) getModuleProc("KERNEL32", "SetConsoleActiveScreenBuffer");
    pOpenClipboard =
        (BOOL (WINAPI *)(HWND)) getModuleProc("USER32", "OpenClipboard");
    pCloseClipboard =
        (BOOL (WINAPI *)()) getModuleProc("USER32", "CloseClipboard");
    pSetClipboardData =
        (HANDLE (WINAPI *)(UINT, HANDLE)) getModuleProc("USER32", "SetClipboardData");
    pGetClipboardData =
        (HANDLE (WINAPI *)(UINT)) getModuleProc("USER32", "GetClipboardData");
    pEmptyClipboard =
        (BOOL (WINAPI *)()) getModuleProc("USER32", "EmptyClipboard");
    pGetNumberOfConsoleMouseButtons =
        (BOOL (WINAPI *)(DWORD *)) getModuleProc("KERNEL32", "GetNumberOfConsoleMouseButtons");
}

THardwareInfo::~THardwareInfo()
{
    restoreConsole();
    CloseHandle( consoleHandle[cnOutput] );
    delete[] gShadow;
    delete[] gDirty;
    gShadow = 0;
    gDirty = 0;
}

void THardwareInfo::setUpConsole()
{
    if( pSetConsoleActiveScreenBuffer )
        {
        pSetConsoleActiveScreenBuffer( consoleHandle[cnOutput] );
        GetConsoleScreenBufferInfo( consoleHandle[cnOutput], &sbInfo );
        /* A different buffer is showing from this moment, and what it holds is not
           what the shadow says the screen holds -- the shadow is the picture of the
           buffer it was last pointed at. */
        forgetScreen();
        }
}

void THardwareInfo::restoreConsole()
{
    /* The picture goes out before the screen does.  The last frame is drawn while
       the application is still handling the event that ends it -- the runLoop does
       not come back round to waitForEvents() on the way to the destructors -- so
       without this, whatever that frame put on the rightmost columns stays in the
       shadow and the user inherits a half-drawn last screen.  hardwvos2.cpp does
       the opposite here, and correctly: that front's hand-back emits its own clear
       and leaves the alternate screen, so nothing drawn is meant to survive, while
       this one switches to a buffer that in the ordinary case is the very buffer
       the shell goes on printing into. */
    flushCells( consoleHandle[cnOutput] );
    if( pSetConsoleActiveScreenBuffer )
        {
        pSetConsoleActiveScreenBuffer( consoleHandle[cnStartup] );
        /* And the shadow is now describing a screen that is not the one being
           looked at: setUpConsole() will be told when this front takes it back. */
        forgetScreen();
        }
}

ushort THardwareInfo::getScreenMode()
{
    ushort mode = TDisplay::smCO80;    // B/W, mono not supported if running on
                                       //   NT.  Would have to use the registry.

#ifdef __BORLANDC__
    /* Under Borland's DPMI host there is no console screen buffer to read the mode
       out of, so it has to be asked of the BIOS with INT 10,0F -- the whole reason
       this function is not the constant above.  A Watcom PE has no such host and
       no such query, and `platform` cannot be plDPMI32 there: see the
       constructor. */
    if( platform == plDPMI32 )
        {
        _AH = 0x0F;
        INT10;                      // Emit CD, 10.  Supported by DPMI server.
        mode = _AL;
        }
#endif

    if( getScreenRows() > 25 )
        mode |= TDisplay::smFont8x8;
    return mode;
}

void THardwareInfo::setScreenMode( ushort mode )
{
    COORD newSize = { 80, 25 };
    SMALL_RECT rect = { 0, 0, 79, 24 };

    if( mode & TDisplay::smFont8x8 )
        {
        newSize.Y = 50;
        rect.Bottom = 49;
        }
    if( platform != plDPMI32 )
        {
        COORD maxSize = GetLargestConsoleWindowSize( consoleHandle[cnOutput] );
        if( newSize.Y > maxSize.Y )
            {
            newSize.Y = maxSize.Y;
            rect.Bottom = newSize.Y-1;
            }
        }

    if( mode & TDisplay::smFont8x8 )
        {
        SetConsoleScreenBufferSize( consoleHandle[cnOutput], newSize );
        SetConsoleWindowInfo( consoleHandle[cnOutput], True, &rect );
        }
    else
        {
        SetConsoleWindowInfo( consoleHandle[cnOutput], True, &rect );
        SetConsoleScreenBufferSize( consoleHandle[cnOutput], newSize );
        }

    GetConsoleScreenBufferInfo( consoleHandle[cnOutput], &sbInfo );
    /* Whatever was waiting belongs to a screen that no longer exists: the caller
       (TProgram::setScreenMode, from a cmScreenChanged or a mode switch) clears and
       redraws next, and the shadow is re-sized by the first write it gets. */
    forgetScreen();
}

void THardwareInfo::setCaretPosition( ushort x, ushort y )
{
    /* Held rather than sent.  The application moves the caret as part of drawing,
       and a caret that jumps to a cell whose text has not been written yet is the
       same two-states-one-frame problem with a smaller footprint; the position the
       frame ends on is the position the screen ends on, and that is the one worth
       an API call. */
    gCaretX = (short) x;
    gCaretY = (short) y;
}

void THardwareInfo::setCaretSize( ushort size )
{
    const Boolean visible = (size != 0);
    const DWORD want = visible ? (DWORD) size : 1;

    /* Skipped when it is already the case.  TCursor::show() asks for the caret on
       every redraw it does, and a SetConsoleCursorInfo that changes nothing is
       still a call the console answers -- which is worth nothing except that
       thousands of them a second is what this front used to do about a cursor. */
    if( crInfo.bVisible == visible && crInfo.dwSize == want )
        return;

    crInfo.bVisible = visible;
    crInfo.dwSize = want;
    SetConsoleCursorInfo( consoleHandle[cnOutput], &crInfo );
}

/* The cell the application drew, into the shadow, and no further: see the shadow
   above for why forwarding it here is what made a streamed answer flicker. */
void THardwareInfo::screenWrite( ushort x, ushort y, CHAR_INFO *buf, DWORD len )
{
    if( len == 0 )
        return;
    if( !ensureShadow() )
        return;                     // no memory for the shadow: draw nothing rather
                                    // than draw the wrong thing and lose the diff
    if( x >= gShadowCols || y >= gShadowRows )
        return;
    if( (DWORD) ( gShadowCols - x ) < len )
        len = (DWORD) ( gShadowCols - x );

    for( DWORD i = 0; i < len; ++i )
        {
        const size_t at = (size_t) y * gShadowCols + x + i;

        if( (uchar) gShadow[at].Char.AsciiChar == (uchar) buf[i].Char.AsciiChar
            && gShadow[at].Attributes == buf[i].Attributes )
            continue;
        if( !gDirty[at] )
            {
            gDirty[at] = 1;
            ++gDirtyCount;
            }
        gShadow[at] = buf[i];
        }
}

/* Is the "screen" a window of a desktop rather than the whole console?  No: the
   console buffer is the screen, all of it, with no chrome belonging to anybody
   else.  hardware.h asks every console front for False, and the modern layer gives
   Windows the same answer (source/platform/hardware.cpp), which is the point -- the
   two builds of atui that draw on a Windows console have to agree about whether the
   menu-bar row is the application's to draw.  This file is where the answer lives
   for this compiler because the classic driver's body, above and below, is inside
   the __BORLANDC__ guard: an era build has no source/platform to define it in. */
Boolean THardwareInfo::windowed()
{
    return False;
}

/* "Write the whole screen again, whether or not anything changed" -- hardware.h.
   With a shadow this has something to write, and the shadow is what to write: it is
   the application's own picture, cell for cell, and this function is called after
   atui has repainted the desktop and the menu bar (src/tui/app.cpp's
   repaintScreen_()), so the picture is finished by the time this runs.  Writing it
   out whole is exactly what the old empty body achieved by construction -- the
   console could not have come apart from what it had been handed, because it was
   handed every cell as it was drawn -- and it is what a front that buffers owes:
   a driver that keeps a buffer and does not push it here would leave a cleared
   screen cleared, with the shadow calmly disagreeing. */
void THardwareInfo::redrawScreen()
{
    if( !ensureShadow() )
        return;
    for( size_t i = 0; i < shadowCells(); ++i )
        {
        /* Skip the cells this driver has never been told anything about.  They are
           not part of the application's picture: an unknown cell is the marker
           forgetScreen() leaves behind, and writing it out would put a NUL in
           attribute 0xFF on the screen -- not the old frame, not the new one, and
           visible as both.  What the application has drawn since is in the shadow,
           and that is the whole of what this function can honestly put back. */
        if( (uchar) gShadow[i].Char.AsciiChar == 0
            && gShadow[i].Attributes == 0xFF )
            continue;
        if( !gDirty[i] )
            {
            gDirty[i] = 1;
            ++gDirtyCount;
            }
        }
    flushCells( consoleHandle[cnOutput] );
}

/* The console the application cleared really is spaces in the default attribute, so
   say so to the shadow instead of forgetting it: the cells that stay blank then cost
   nothing on the way back, and a blank cell drawn as a blank cell is not a change.
   The two fills below are what the old inline body in hardware.h did, unchanged --
   attribute first, then the characters, which is the order that leaves the shortest
   window of wrong colours if anything is looking. */
void THardwareInfo::clearScreen( ushort w, ushort h )
{
    COORD coord = { 0, 0 };
    DWORD read;

    FillConsoleOutputAttribute( consoleHandle[cnOutput], 0x07, w*h, coord, &read );
    FillConsoleOutputCharacterA( consoleHandle[cnOutput], ' ', w*h, coord, &read );
    rememberScreenCleared( w );
}

/* The public flush.  Nothing in the classic layer calls it between frames --
   TScreen::flushScreen() exists and atui does not use it -- so the real flush points
   are waitForEvents(), where a frame ends, and redrawScreen(), above. */
void THardwareInfo::flushScreen()
{
    flushCells( consoleHandle[cnOutput] );
}

/* How many buttons the console mouse reports.  The answer decides whether tvision
   bothers with the mouse at all, so it is worth asking; asking is the problem,
   because the only API that knows is Windows 2000.  Where it is there, use it;
   where it is not -- Windows 98, NT 4 -- the console still delivers mouse input,
   with left and right, which is the answer the modern layer gives unconditionally
   (source/platform/hardware.cpp).  Answering 0 here would be wrong in a specific
   way: THWMouse::present() is buttonCount != 0, so a front that cannot ask would
   look mouse-less and atui would lose the mouse on exactly the systems that have
   one. */
DWORD THardwareInfo::getButtonCount()
{
    DWORD buttons = 2;
    if( !pGetNumberOfConsoleMouseButtons
        || !pGetNumberOfConsoleMouseButtons( &buttons ) )
        buttons = 2;
    return buttons;
}

// Event functions.

BOOL THardwareInfo::getMouseEvent( MouseEventType& event )
{
    if( !pendingEvent )
        {
        GetNumberOfConsoleInputEvents( consoleHandle[cnInput], &pendingEvent );
        if( pendingEvent )
            ReadConsoleInput( consoleHandle[cnInput], &irBuffer, 1, &pendingEvent );
        }

    if( pendingEvent && irBuffer.EventType == MOUSE_EVENT)
        {
        event.where.x = irBuffer.Event.MouseEvent.dwMousePosition.X;
        event.where.y = irBuffer.Event.MouseEvent.dwMousePosition.Y;
        event.buttons = irBuffer.Event.MouseEvent.dwButtonState;
        event.eventFlags = irBuffer.Event.MouseEvent.dwEventFlags;
        event.controlKeyState = irBuffer.Event.MouseEvent.dwControlKeyState;

        // Rotation sense is represented by the sign of dwButtonState's high word
        int positive = !(irBuffer.Event.MouseEvent.dwButtonState & 0x80000000);
        if( irBuffer.Event.MouseEvent.dwEventFlags & MOUSE_WHEELED )
            event.wheel = positive ? mwUp : mwDown;
        else if( irBuffer.Event.MouseEvent.dwEventFlags & MOUSE_HWHEELED )
            event.wheel = positive ? mwRight : mwLeft;
        else
            event.wheel = 0;

        pendingEvent = 0;
        return True;
        }
    return False;
}

BOOL THardwareInfo::getKeyEvent( TEvent& event )
{
    do  {
        if( !pendingEvent )
            {
            GetNumberOfConsoleInputEvents( consoleHandle[cnInput], &pendingEvent );
            if( pendingEvent )
                ReadConsoleInput( consoleHandle[cnInput], &irBuffer, 1, &pendingEvent );
            else
                return False;
            }

        // Pending mouse events will be read on the next polling loop.
        if( pendingEvent && irBuffer.EventType != MOUSE_EVENT )
            {
            pendingEvent = 0;

            if( irBuffer.EventType == KEY_EVENT && irBuffer.Event.KeyEvent.bKeyDown )
                {
                event.what = evKeyDown;
                event.keyDown.charScan.scanCode = irBuffer.Event.KeyEvent.wVirtualScanCode;
                event.keyDown.charScan.charCode = irBuffer.Event.KeyEvent.uChar.AsciiChar;
                event.keyDown.controlKeyState = irBuffer.Event.KeyEvent.dwControlKeyState;

                if( event.keyDown.keyCode == 0x2A00 || event.keyDown.keyCode == 0x1D00 ||
                    event.keyDown.keyCode == 0x3600 || event.keyDown.keyCode == 0x3800 ||
                    event.keyDown.keyCode == 0x3A00 || event.keyDown.keyCode == 0x5B00 ||
                    event.keyDown.keyCode == 0x5C00 )
                    // Discard standalone Shift, Ctrl, Alt, Caps Lock, Windows keys.
                    event.keyDown.keyCode = kbNoKey;
                else if( (event.keyDown.controlKeyState & kbLeftCtrl) &&
                         (event.keyDown.controlKeyState & kbRightAlt) &&
                         event.keyDown.charScan.charCode == '\0' )
                    // We cannot tell for sure if the right Alt key is AltGr, since
                    // that depends on the keyboard layout, but it is certain that
                    // AltGr automatically adds the left Ctrl flag.
                    // If both of these are set but no text is produced, discard the
                    // whole event since we don't want AltGr to be handled as Ctrl+Alt.
                    event.keyDown.keyCode = kbNoKey;
                else if( (event.keyDown.controlKeyState & kbCtrlShift) &&
                         (event.keyDown.controlKeyState & kbAltShift) &&
                         event.keyDown.charScan.charCode != '\0' )
                    // If Ctrl+Alt produces text, we are dealing with AltGr. In this case,
                    // discard the Ctrl and Alt modifiers.
                    event.keyDown.controlKeyState &= ~(kbCtrlShift | kbAltShift);
                else if( irBuffer.Event.KeyEvent.wVirtualScanCode < 89 )
                    {
                    // Convert NT style virtual scan codes to PC BIOS codes.
                    uchar index = irBuffer.Event.KeyEvent.wVirtualScanCode;
                    if ((event.keyDown.controlKeyState & kbAltShift) && AltCvt[index] != 0)
                        event.keyDown.keyCode = AltCvt[index];
                    else if ((event.keyDown.controlKeyState & kbCtrlShift) && CtrlCvt[index] != 0)
                        event.keyDown.keyCode = CtrlCvt[index];
                    else if ((event.keyDown.controlKeyState & kbShift) && ShiftCvt[index] != 0)
                        event.keyDown.keyCode = ShiftCvt[index];
                    else if ( !(event.keyDown.controlKeyState & (kbShift | kbCtrlShift | kbAltShift)) &&
                              NormalCvt[index] != 0 )
                        event.keyDown.keyCode = NormalCvt[index];
                    }

                /* Set/Reset insert flag.
                 */
                if( event.keyDown.keyCode == kbIns )
                    insertState = !insertState;

                if( insertState )
                    event.keyDown.controlKeyState |= kbInsState;

                if( event.keyDown.keyCode != kbNoKey )
                    return True;
                }
            else if( irBuffer.EventType == WINDOW_BUFFER_SIZE_EVENT )
                {
                event.what = evCommand;
                event.message.command = cmScreenChanged;
                event.message.infoPtr = 0;
                return True;
                }
            }
        } while( !pendingEvent );

    return False;
}

void THardwareInfo::waitForEvents( int timeoutMs )
{
    /* The frame ends here, so the cells it drew go to the screen now, in one pass.
       This is the only flush the application's own rhythm needs, and it is free to
       live here rather than in screenWrite() because nothing can look at the screen
       while the program is standing in this function -- the same reasoning and the
       same hook as hardwvos2.cpp's waitForEvents() and, further up the tree,
       source/platform/hardware.cpp: flush once for every time all the events have
       been processed, only when blocking for events. */
    flushCells( consoleHandle[cnOutput] );
    if (!pendingEvent)
        WaitForSingleObject( consoleHandle[cnInput], timeoutMs < 0 ? INFINITE : timeoutMs );
}

void THardwareInfo::interruptEventWait()
{
    // Not implemented. This would only be necessary if writing a multi-threaded
    // application using Borland C++.
}

BOOL THardwareInfo::setClipboardText( TStringView text )
{
    BOOL result = False;
    if( pOpenClipboard && pOpenClipboard( 0 ) )
        {
        HGLOBAL hData = NULL;
        char *pData;
        if( pEmptyClipboard() &&
            (result = text.empty()) == 0 &&
            (hData = GlobalAlloc( GMEM_MOVEABLE, text.size() + 1 )) != 0 &&
            (pData = (char *) GlobalLock( hData )) != 0
          )
            {
            memcpy(pData, text.data(), text.size());
            pData[text.size()] = '\0';
            GlobalUnlock( hData );
            result = pSetClipboardData( CF_OEMTEXT, hData ) != 0;
            }
        pCloseClipboard();
        if( hData && !result )
            GlobalFree( hData );
        }
    return result;
}

BOOL THardwareInfo::requestClipboardText( void (&accept)( TStringView ) )
{
    BOOL result = False;
    if( pOpenClipboard && pOpenClipboard( 0 ) )
        {
        HGLOBAL hData;
        char *pData;
        if( (hData = pGetClipboardData( CF_OEMTEXT )) != 0 &&
            (result = ((pData = (char *) GlobalLock( hData )) != 0)) == True
          )
            {
            accept( pData );
            GlobalUnlock( hData );
            }
        pCloseClipboard();
        }
    return result;
}

/* The width is hardware.h's to choose: it promises Borland a uint32_t and every
   other compiler the uint64_t the modern layer answers with.  The definition has
   to agree with whichever of those two it was compiled against -- under a C++98
   compiler there is no implicit promise wide enough to paper over that, and this
   file is the one place in the layer where the two spellings meet. */
#ifdef __BORLANDC__
uint32_t THardwareInfo::getTickCountMs()
#else
uint64_t THardwareInfo::getTickCountMs() noexcept
#endif
{
    return GetTickCount();
}

#endif  // __BORLANDC__ || ( __WATCOMC__ && __NT__ )

uint32_t THardwareInfo::getTickCount() noexcept
{
    // To change units from ms to clock ticks.
    //   X ms * 1s/1000ms * 18.2ticks/s = X/55 ticks, roughly.
    return getTickCountMs() / 55;
}

BOOL __stdcall THardwareInfo::ctrlBreakHandler( DWORD dwCtrlType ) noexcept
{
    if( dwCtrlType == CTRL_C_EVENT || dwCtrlType == CTRL_BREAK_EVENT )
        {
        TSystemError::ctrlBreakHit = True;
        return TRUE;
        }
    else
        return FALSE; // Don't handle 'CLOSE', 'LOGOFF' or 'SHUTDOWN' events.
}

#endif  // __FLAT__
