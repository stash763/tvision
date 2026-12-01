/* tvision/source/winui/dialogs.cpp -- the native dialogs of the Win32 windowed
   front, in the shape tvision/source/tvision/pmdlg.cpp established for OS/2.

   Why it is a separate unit, and why it is beside the driver rather than in the
   application: the dialog code has to know it runs under this front, and the
   only translation units ever told so are the ones the windowed build marks with
   ATUI_WINUI.  The application is compiled once for every front and linked into
   all of them, so it owns one pointer -- gPmDialogs, declared in
   src/tui/pmdialogs.h -- and this unit fills it when the driver's window is born.
   A front that links neither this file nor the PM one reads null forever and
   draws its tvision dialogs, which remain the reference implementations.  This
   file carries UI and nothing else: every fact a dialog shows or changes comes
   from the application through the C interface in that header.

   The kit is the PM kit, field for field, and that is the point rather than
   convenience: `windowed()` is the runtime switch and the same application code
   asks the same question of whichever native front it is linked with, so a
   dialog implemented here is a dialog the OS/2 build and the Windows build agree
   about by construction.  A field this front has not implemented stays null, and
   the application's tvision path runs for it; growing this file is adding a
   field.

   What the mechanism is, in the one place it differs from PM: there is no
   resource compiler in this build yet, so a dialog that can be said with
   MessageBox is said with MessageBox -- which is precisely how the About box is
   described in the application's own comment ("a message box is a dialog, and an
   About is a message") and how pmdlg.cpp implements it with WinMessageBox.  The
   dialogs that need controls -- a list, fields, a form -- will need either a
   template in a resource or one built in memory, and that is the question the
   next field raises, not this one.

   Two facts to keep in mind when the next field is added.  This front's text is
   bytes in the OEM code page, and MessageBoxA hands those bytes to the system to
   interpret in the current OEM page -- which is CP437 on the targets we can
   measure and whatever the user's locale says on a modern desktop; the driver's
   own painting does not go through that assumption, because it converts CP437 to
   UTF-16 itself and calls ExtTextOutW.

   And a modal box runs a message loop of its own, which suspends the application's
   event loop for the duration exactly as a tvision modal dialog does -- with the
   difference that the driver's window procedure is still underneath it and still
   answers for the frame.  That is what pmNoteDialog() guards on OS/2, where the
   driver defers resizes while a dialog count is up, and it has been measured here
   rather than assumed: with the About box open on the Windows 10 target the frame
   was moved twice, and each move ran the whole resize path -- the driver took the
   grid 80x25 to 123x40 and then to 50x17, repainted, and the application resumed
   normally when the box was dismissed -- so a message box needs no such deferral.
   What that does not settle is a dialog that needs the screen quiet around it,
   which is a question for whichever field next needs one. */

#if defined( __FLAT__ ) && defined( ATUI_WINUI )

#define Uses_TKeys
#define Uses_TEvent
#define Uses_THardwareInfo
#include <tvision/tv.h>     // and windows.h through compat's header, as every
                            // front in this tree includes it

#include <string.h>
#include <stdio.h>

#include "tui/pmdialogs.h"

/* The driver's two offers: the frame to own a dialog, and the one log to say so
 * in.  See hardwwin.cpp, where both are defined. */
extern "C" HWND winuiFrameWindow( void );
extern "C" void winuiLog( const char *fmt, ... );
extern "C" void winuiTraceFrameMessages( int on );

/* ------------------------------------------------------------ about ------- */

/* pmdlg.cpp's one-liner, in the API this platform spells it with: a message box
 * is a dialog, and an About is a message.  MB_ICONINFORMATION buys the icon and
 * the beep the toolkit prescribes, MB_OK the one button that dismisses it; the
 * text is the application's, wrapped by hand for the tvision box, which is a
 * box of the same sort of width and wraps the same way. */
static int winAboutDialog( void )
{
    int shown = 0;

    if( winuiFrameWindow() != 0 )
        {
        winuiLog( "dialog: about opening\n" );
        winuiTraceFrameMessages( 1 );
        int answer = MessageBoxA( winuiFrameWindow(), pmAboutText(), "atui - About",
                                  MB_ICONINFORMATION | MB_OK );
        winuiTraceFrameMessages( 0 );
        /* The return value is the measurement.  A modal box that was dismissed
         * returns the button (IDOK = 1); a box that failed to be created returns
         * 0 with an error, and the two look identical from the caller's side
         * except in this line -- which is why it is logged before anyone has to
         * wonder. */
        winuiLog( "dialog: about closed, answer %d, error %lu\n", answer,
                  (unsigned long) GetLastError() );
        shown = (answer != 0);
        }
    else
        winuiLog( "dialog: about refused, no frame\n" );

    return shown;       // 0 asks the application to draw its tvision box
}

/* ------------------------------------------------------------ the kit ----- */

/* Null everywhere this front has not written a dialog: a caller tests the field,
 * so the kit grows one dialog per commit without any application change. */
static const PmDialogs kPmDialogs =
    {
    &winAboutDialog,      // about
    0,                    // theme
    0,                    // switchModel
    0,                    // settings
    0,                    // prompts
    0,                    // providers
    0,                    // undo
    0,                    // sessions
    0,                    // status
    0,                    // keysToPage
    0                     // sessionsMenuChanged
    };

void pmDialogsInstall( void )
{
    gPmDialogs = &kPmDialogs;
}

#endif  // ATUI_WINUI
