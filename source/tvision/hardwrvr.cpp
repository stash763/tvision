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
}

void THardwareInfo::setUpConsole()
{
    if( pSetConsoleActiveScreenBuffer )
        {
        pSetConsoleActiveScreenBuffer( consoleHandle[cnOutput] );
        GetConsoleScreenBufferInfo( consoleHandle[cnOutput], &sbInfo );
        }
}

void THardwareInfo::restoreConsole()
{
    if( pSetConsoleActiveScreenBuffer )
        pSetConsoleActiveScreenBuffer( consoleHandle[cnStartup] );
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
}

void THardwareInfo::setCaretPosition( ushort x, ushort y )
{
    COORD coord = { x, y };
    SetConsoleCursorPosition( consoleHandle[cnOutput], coord );
}

void THardwareInfo::setCaretSize( ushort size )
{
    if( size == 0 )
    {
        crInfo.bVisible = False;
        crInfo.dwSize = 1;
    }
    else
    {
        crInfo.bVisible = True;
        crInfo.dwSize = size;
    }

    SetConsoleCursorInfo( consoleHandle[cnOutput], &crInfo );
}

void THardwareInfo::screenWrite( ushort x, ushort y, CHAR_INFO *buf, DWORD len )
{
    COORD size = {len,1};
    COORD from = {0,0};
    SMALL_RECT to = {x,y,x+len-1,y};

    WriteConsoleOutput( consoleHandle[cnOutput], buf, size, from, &to);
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
   On this front there is nothing left to write, and the reason is in the two
   functions above rather than in an assumption:
     -- the writer does not buffer.  Every cell the classic layer draws reaches
        WriteConsoleOutput in the call that draws it (TVWrite::L50 calls
        screenWrite() for the topmost buffer without asking whether the cell is
        already that colour);
     -- so the console holds what the application last drew, which is what this
        function is defined to put back.  What atui does when the screen and its
        picture may have come apart is redraw the desktop, the menu bar and the
        status line (src/tui/app.cpp's repaintScreen_()) and only then call this --
        and that redraw is itself a full write through the function above.
   The OS/2 drivers do have something to push, because there the driver keeps the
   shadow of its own (hardwvos2.cpp's gDirty and flushCells()) and the session can
   repaint behind it; a Win32 console has no picture of its own to disagree with.
   A driver that ever buffers here has to make this write its buffer, and atui's
   call would then be doing real work rather than asking for a flush. */
void THardwareInfo::redrawScreen()
{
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
