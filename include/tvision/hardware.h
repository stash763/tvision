/* ------------------------------------------------------------------------*/
/*                                                                         */
/*   HARDWARE.H                                                            */
/*                                                                         */
/*   defines the class THardwareInfo                                       */
/*                                                                         */
/* ------------------------------------------------------------------------*/
/*
 *      Turbo Vision - Version 2.0
 *
 *      Copyright (c) 1994 by Borland International
 *      All Rights Reserved.
 *
 */

#if defined( __BORLANDC__ )
#pragma option -Vo-
#endif
#if defined( __BCOPT__ ) && !defined (__FLAT__)
#pragma option -po-
#endif

#if defined( Uses_THardwareInfo ) && !defined( __THardwareInfo )
#define __THardwareInfo

#if defined( __FLAT__ )

#if !defined( __WINDOWS_H )
#include <tvision/compat/windows/windows.h>
#endif

#else

#if !defined( MAKELONG )
#define MAKELONG(h,l) \
    ((long)(((unsigned)(l)) | (((long)((unsigned)(h))) << 16)))
#endif

#endif // __FLAT__

struct TEvent;
struct MouseEventType;

class THardwareInfo
{

public:

    THardwareInfo() noexcept;
    ~THardwareInfo();

    static uint32_t getTickCount() noexcept;
#if defined( __BORLANDC__ )
    static uint32_t getTickCountMs();
#else
    static uint64_t getTickCountMs() noexcept;
#endif

#if defined( __FLAT__ )

    enum ConsoleType { cnInput = 0, cnOutput = 1, cnStartup = 2 };
    enum PlatformType { plDPMI32 = 1, plWinNT = 2, plOS2 = 4 };

    static PlatformType getPlatform() noexcept;

// Caret functions.

    static void setCaretSize( ushort size ) noexcept;
    static ushort getCaretSize() noexcept;
    static void setCaretPosition( ushort x, ushort y ) noexcept;
    static BOOL isCaretVisible() noexcept;

// Screen functions.

    static ushort getScreenRows() noexcept;
    static ushort getScreenCols() noexcept;
    static ushort getScreenMode() noexcept;
    static void setScreenMode( ushort mode ) noexcept;
    static void clearScreen( ushort w, ushort h ) noexcept;
    static void flushScreen() noexcept;
/* Write the whole screen again, whether or not anything changed.  For the moments
   where the screen and the application's picture of it are allowed to have come
   apart: something wrote to the terminal that we did not see, or a box was drawn
   over the desktop and taken away.  What goes out is what the application last
   drew, so this is a repair and not a clear. */
    static void redrawScreen() noexcept;
/* True when the "screen" is a window of a desktop system rather than the whole
   console.  A window comes with chrome the platform owns -- a menu bar first --
   and an application that drew its own would be answering a question nobody
   asked; the menu-bar row is then the application's to use or leave empty.
   Every console front, VIO and the terminals included, answers False.  */
    static Boolean windowed() noexcept;
/* Two spellings of the same call, not two different calls: the legacy build hands
   the driver an array of two-byte cells, which is what a CHAR_INFO is made of
   (compat/windows/windows.h defines the type for every compiler that has no
   windows.h, which is everybody except Borland and the Windows builds).  Open
   Watcom takes the Borland spelling because that is the one the legacy path in
   tvwrite.cpp writes -- it converts cells with copyShort2CharInfo and calls this
   overload, and with the TScreenCell one instead the call fails with 'function
   argument(s) do not match those in prototype'. */
#if defined( __BORLANDC__ ) || defined( __WATCOMC__ )
    static void screenWrite( ushort x, ushort y, CHAR_INFO *buf, DWORD len ) noexcept;
#else
    static void screenWrite( ushort x, ushort y, TScreenCell *buf, DWORD len ) noexcept;
#endif
    static TScreenCell *allocateScreenBuffer() noexcept;
    static void freeScreenBuffer( TScreenCell *buffer ) noexcept;
    static void setUpConsole() noexcept;
    static void restoreConsole() noexcept;

// Mouse functions.

    static DWORD getButtonCount() noexcept;
    static void cursorOn() noexcept;
    static void cursorOff() noexcept;

// Event functions.

    static BOOL getMouseEvent( MouseEventType& event ) noexcept;
    static BOOL getKeyEvent( TEvent& event ) noexcept;
    static void clearPendingEvent() noexcept;
    static void waitForEvents( int timeoutMs ) noexcept;
    static void interruptEventWait() noexcept;
    static BOOL setClipboardText( TStringView text ) noexcept;
    static BOOL requestClipboardText( void (&accept)( TStringView ) ) noexcept;

// System functions.

    static BOOL setCtrlBrkHandler( BOOL install ) noexcept;
    static BOOL setCritErrorHandler( BOOL install ) noexcept;

    static const ushort NormalCvt[89];
    static const ushort ShiftCvt[89];
    static const ushort CtrlCvt[89];
    static const ushort AltCvt[89];

private:

    static BOOL __stdcall ctrlBreakHandler( DWORD dwCtrlType ) noexcept;

    static BOOL insertState;
    static PlatformType platform;
    static HANDLE consoleHandle[3];
    static DWORD consoleMode;
    static DWORD pendingEvent;
    static INPUT_RECORD irBuffer;
    static CONSOLE_CURSOR_INFO crInfo;
    static CONSOLE_SCREEN_BUFFER_INFO sbInfo;

#ifndef __BORLANDC__
    enum { eventQSize = 24 };
    static TEvent eventQ[eventQSize];
    static size_t eventCount;
    static BOOL getPendingEvent(TEvent &event, Boolean mouse) noexcept;
    static void readEvents() noexcept;
#endif

#else

    static TScreenCell *getColorAddr( ushort offset = 0 );
    static TScreenCell *getMonoAddr( ushort offset = 0 );
    static uchar getShiftState();
    static uchar getBiosScreenRows();
    static uchar getBiosVideoInfo();
    static void setBiosVideoInfo( uchar info );
    static ushort getBiosEquipmentFlag();
    static ushort huge getBiosEquipmentFlag(int);   // Non-inline version.
    static void setBiosEquipmentFlag( ushort flag );
    static Boolean getDPMIFlag();

private:

    static ushort huge getBiosSelector();   // For SYSINT.ASM.

    static Boolean dpmiFlag;
    static ushort colorSel;
    static ushort monoSel;
    static ushort biosSel;

#endif

};

#if defined( __FLAT__ )

inline THardwareInfo::PlatformType THardwareInfo::getPlatform() noexcept
{
    return platform;
}

/* The console bodies of the ten functions below are this compiler's Win32
   console front: every other compiler takes them out of line (source/platform/
   hardware.cpp for the modern layer, hardwvos2.cpp and hardwspm.cpp for the two
   OS/2 ones), Borland's classic driver is the one that answers them here.  They
   are all console calls on the console's own handles, so a front that draws in a
   window instead of a console screen buffer has its own answers to give -- and
   needs the linker to pick its function rather than an inline console call
   sitting in the middle of its object code.

   ATUI_WINUI is that "and", and it is deliberately a build-wide marker rather
   than the driver file's own (the OS/2 PM front marks one file, and can, because
   in that tree no inline body is competing): the whole image is a windowed one or
   it is a console one, and a translation unit compiled without the mark would
   inline a console call and link cleanly against a windowed driver it never
   asked.  One front per image, chosen once, is the same rule the build enforces
   by putting exactly one driver object in the link.

   Two compilers answer them this way, not one: Borland's, and Open Watcom
   building for NT.  The reason they share rather than each having a copy is that
   the API underneath is the same Win32 console API -- these ten are
   FillConsoleOutput*, VirtualAlloc, SetConsoleMode and a GetConsoleScreenBufferInfo.
   Writing them twice would be ten more places where the two Windows console images
   can disagree about what a screen write costs, and nothing about the second
   compiler requires that.  What the two do not share is the DPMI32 host detection
   and INT 10, and those are behind __BORLANDC__ in source/tvision/hardwrvr.cpp,
   which is where the rest of the front lives.

   `__NT__` is load-bearing and not decoration.  Open Watcom builds this library
   for OS/2 too, and a guard without it would put these Win32 console bodies inside
   an image whose driver is hardwvos2.cpp: the two would define the same ten
   functions, one of them by inlining a call to a console API OS/2 does not have.
   The macros do not help themselves -- __FLAT__ is set for BOTH targets (measured
   with a macro dump: -bt=nt gives __NT__ _WIN32 __FLAT__, -bt=os2 gives __OS2__
   __FLAT__), so the only one here that means "this image draws on a Win32 console"
   is __NT__.

   The `-w-inl` pragmas below are left alone for both: Watcom reads the line and
   says nothing, measured, so guarding it would be bookkeeping for no diagnostic. */
#if !defined( ATUI_WINUI ) && \
    ( defined( __BORLANDC__ ) || ( defined( __WATCOMC__ ) && defined( __NT__ ) ) )
// Caret functions.

inline ushort THardwareInfo::getCaretSize() noexcept
{
    return crInfo.dwSize;
}

inline BOOL THardwareInfo::isCaretVisible() noexcept
{
    return crInfo.bVisible;
}


// Screen functions.

inline ushort THardwareInfo::getScreenRows() noexcept
{
    return sbInfo.dwSize.Y;
}

inline ushort THardwareInfo::getScreenCols() noexcept
{
    return sbInfo.dwSize.X;
}

#pragma option -w-inl

/* clearScreen() and flushScreen() are not here, unlike their neighbours, and the
   reason is the shadow in source/tvision/hardwrvr.cpp.  A driver that remembers
   what the screen holds has to be told when the screen changes by something other
   than a cell it wrote -- and a clear is exactly that, and a flush is the moment
   the picture goes out.  Left inline and empty here, either one would leave the
   shadow believing a screen it had not seen: a cleared console with a shadow full
   of the old frame is a blank screen the program thinks it has drawn.  Both are in
   the driver now, which is also where the OS/2 and PM fronts keep theirs, and where
   hardwwin.cpp keeps its own pair for its own buffer. */

#pragma option -w+inl

inline TScreenCell *THardwareInfo::allocateScreenBuffer() noexcept
{
    GetConsoleScreenBufferInfo( consoleHandle[cnOutput], &sbInfo );
    short x = sbInfo.dwSize.X, y = sbInfo.dwSize.Y;

    if( x < 80 )        // Make sure we allocate at least enough for
        x = 80;         //   a 80x50 screen.
    if( y < 50 )
        y = 50;

    // This is actually a CHAR_INFO *.
    return (TScreenCell *) VirtualAlloc( 0, x * y * sizeof(CHAR_INFO), MEM_COMMIT, PAGE_READWRITE );
}

inline void THardwareInfo::freeScreenBuffer( TScreenCell *buffer ) noexcept
{
    VirtualFree( buffer, 0, MEM_RELEASE );
}


// Mouse functions.
//
// getButtonCount() is the front's to define -- source/tvision/hardwrvr.cpp, as in
// the OS/2 and PM fronts -- rather than inline here: the only API that answers it
// is Windows 2000, so the call has to go through a pointer resolved at run time,
// and that pointer belongs with the driver rather than in a header every front
// includes.

inline void THardwareInfo::cursorOn()
{
    SetConsoleMode( consoleHandle[cnInput], consoleMode | ENABLE_MOUSE_INPUT );
}

inline void THardwareInfo::cursorOff()
{
    SetConsoleMode( consoleHandle[cnInput], consoleMode & ~ENABLE_MOUSE_INPUT );
}
#endif // __BORLANDC__ && !ATUI_WINUI
/* With the mark set, these eight -- getCaretSize, isCaretVisible, getScreenRows,
   getScreenCols, allocateScreenBuffer, freeScreenBuffer, cursorOn, cursorOff -- are
   the front's to define, next to the ones every compiler leaves out of line.
   hardwwin.cpp is where they are for a windowed Windows image.  Two more belong to
   the driver for one front in particular rather than for the mark: clearScreen() and
   flushScreen(), which the Win32 console driver owns because it keeps the screen in
   a shadow -- see the note where they used to be. */


// Event functions.

inline void THardwareInfo::clearPendingEvent() noexcept
{
    pendingEvent = 0;
}


// System functions.

inline BOOL THardwareInfo::setCtrlBrkHandler( BOOL install ) noexcept
{
#ifdef _WIN32
    return SetConsoleCtrlHandler( &THardwareInfo::ctrlBreakHandler, install );
#else
    (void) install;
    return TRUE;
#endif
}

inline BOOL THardwareInfo::setCritErrorHandler( BOOL install ) noexcept
{
    (void) install;
    return TRUE;        // Handled by NT or DPMI32..
}


#else

inline TScreenCell *THardwareInfo::getColorAddr( ushort offset )
    { return (TScreenCell *) MAKELONG( colorSel, offset ); }

inline TScreenCell *THardwareInfo::getMonoAddr( ushort offset )
    { return (TScreenCell *) MAKELONG( monoSel, offset ); }

inline uint32_t THardwareInfo::getTickCount()
    { return *(uint32_t *) MAKELONG( biosSel, 0x6C ); }

inline uint32_t THardwareInfo::getTickCountMs()
    { return getTickCount() * 55; }

inline uchar THardwareInfo::getShiftState()
    { return *(uchar *) MAKELONG( biosSel, 0x17 ); }


inline uchar THardwareInfo::getBiosScreenRows()
    { return *(uchar *) MAKELONG( biosSel, 0x84 ); }

inline uchar THardwareInfo::getBiosVideoInfo()
    { return *(uchar *) MAKELONG( biosSel, 0x87 ); }

inline void THardwareInfo::setBiosVideoInfo( uchar info )
    { *(uchar *) MAKELONG( biosSel, 0x87 ) = info; }

inline ushort THardwareInfo::getBiosEquipmentFlag()
    { return *(ushort *) MAKELONG( biosSel, 0x10 ); }

inline void THardwareInfo::setBiosEquipmentFlag( ushort flag )
    { *(ushort *) MAKELONG( biosSel, 0x10 ) = flag; }

inline Boolean THardwareInfo::getDPMIFlag()
    { return dpmiFlag; }

#endif

#endif  // __THardwareInfo

#if defined( __BORLANDC__ )
#pragma option -Vo.
#endif
#if defined( __BCOPT__ ) && !defined (__FLAT__)
#pragma option -po.
#endif
