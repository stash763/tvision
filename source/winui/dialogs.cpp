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

   What the mechanism is, in the one place it differs from PM: a dialog that can be
   said with MessageBox is said with MessageBox -- which is precisely how the About box
   is described in the application's own comment ("a message box is a dialog, and an
   About is a message") and how pmdlg.cpp implements it with WinMessageBox.  A dialog
   with controls comes from a template instead: dialogs.rc, compiled by brcc32 and put
   into the image by tlink32's resource group, with the control numbers shared between
   the template and this file by dlgres.h because a number that disagrees is not a
   compile error -- the dialog is built from the template's number, the code asks for
   its own, and the answer is a null window handle at run time.  PM builds its dialogs
   in memory from C structures, which is the other way to spell the same widget, so the
   two fronts agree at the C interface in src/tui/pmdialogs.h and not in how a window is
   described.  tools/bcc/bcc-run.sh res-probe is the measurement that this front's way
   works end to end.

   Two facts about the front rather than about any one dialog.  This front's text is
   bytes in CP437 -- the tvision buffer it is handed -- but an A-suffixed call reads
   bytes through the ANSI page, not the OEM one, and that is measured rather than
   reasoned: on the Windows 10 target, where GetACP answers 1252 and GetOEMCP answers
   437, a list row handed to LB_ADDSTRING with the byte 0x80 came back through the
   accessibility interface as U+20AC, the euro sign CP1252 gives for that byte, where
   CP437 would have given e-acute.  The driver's own painting is not exposed to it,
   because it converts CP437 to UTF-16 itself and calls ExtTextOutW; a dialog that is
   to show the same glyphs as the grid has to make the same conversion and go through
   the W entry points, which is the thing to do when a dialog's text turns out to
   carry anything above 0x7f -- and, since model names and prompts come from a config
   file the user writes, it will turn out.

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
#include "dlgres.h"         // the control numbers dialogs.rc builds the template with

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

/* -------------------------------------------------------- switch model ---- */

/* The provider list, chosen from a list box: the same dialog pmdlg.cpp puts up on
 * OS/2, and the application's half is the same four functions (pmModelCount,
 * pmModelLabel, pmModelActive, pmModelChosen), because the list, the mark on the
 * active one and the switch itself are application knowledge and not the front's.
 *
 * The instance handle for the template is the exe's own: the resource is linked
 * into the image rather than into a library, so the module that was loaded is the
 * module that holds it, and GetModuleHandle(0) is how a driver that never saw
 * WinMain's hInstance finds out which module that was.  WinMain's handle could be
 * parked by the driver instead; that is one more piece of state to be wrong about,
 * for a call that already has an answer.
 *
 * Two ways to accept, because a list box invites both: OK, and a double click on a
 * row.  Two ways to refuse -- Cancel and the close box -- and a third, quieter: OK
 * with nothing selected, which the PM front refuses to act on and this one does
 * too, since "switch to nothing" is not something the application could carry out. */
static int gModelChosenIndex;     // out of the dialog procedure, which has no
                                  // other way to hand a number back

static BOOL CALLBACK switchModelProc( HWND hDlg, UINT msg, WPARAM wParam,
                                      LPARAM lParam )
{
    HWND list;

    (void) lParam;

    switch( msg )
        {
    case WM_INITDIALOG:
        list = GetDlgItem( hDlg, IDC_MODEL_LIST );
        if( list != 0 )
            {
            const int count = pmModelCount();
            int i;

            for( i = 0; i < count; ++i )
                SendMessageA( list, LB_ADDSTRING, 0, (LPARAM) pmModelLabel( i ) );

            const int active = pmModelActive();
            if( active >= 0 && active < count )
                SendMessage( list, LB_SETCURSEL, (WPARAM) active, 0 );
            winuiLog( "dialog: switch model, %d row(s), active %d\n", count, active );
            }
        return TRUE;

    case WM_COMMAND:
        switch( LOWORD( wParam ) )
            {
        case IDOK:
            list = GetDlgItem( hDlg, IDC_MODEL_LIST );
            {
            const int sel = (int) SendMessage( list, LB_GETCURSEL, 0, 0 );

            if( sel == LB_ERR || sel < 0 )
                {
                /* Stay in the dialog.  A modal box that closes on an empty
                 * selection has told the user it did something. */
                winuiLog( "dialog: switch model accepted with nothing selected\n" );
                return TRUE;
                }
            gModelChosenIndex = sel;
            winuiLog( "dialog: switch model accepted row %d\n", sel );
            EndDialog( hDlg, IDOK );
            return TRUE;
            }

        case IDCANCEL:
            EndDialog( hDlg, IDCANCEL );
            return TRUE;

        case IDC_MODEL_LIST:
            /* A list box reports a double click under its own id, with the
             * notification in the high word; turning it into an OK is what makes
             * the two acceptance paths share the empty-selection test.  The other
             * notifications this list box sends -- a selection change on every
             * click -- are answered FALSE: the dialog proc's TRUE means "I have
             * finished with this message", and saying that about messages the
             * dialog does nothing with is a claim this code would not keep. */
            if( HIWORD( wParam ) == LBN_DBLCLK )
                {
                SendMessage( hDlg, WM_COMMAND, MAKEWPARAM( IDOK, 0 ), 0 );
                return TRUE;
                }
            return FALSE;
            }
        return FALSE;

    case WM_CLOSE:
        EndDialog( hDlg, IDCANCEL );
        return TRUE;
        }
    return FALSE;
}

static int winSwitchModelDialog( void )
{
    /* Nothing to choose from is not a dialog: PM's front answers 0 for that state
     * and the application's tvision path runs, and a Windows front that instead
     * opened an empty box would be an argument with the OS/2 build about a state the
     * application can reach (a config with no providers).  0 means "I have nothing
     * for this", which is the whole point of the kit being a table of tests. */
    if( pmModelCount() == 0 )
        {
        winuiLog( "dialog: switch model declined, no models\n" );
        return 0;
        }

    if( winuiFrameWindow() == 0 )
        {
        winuiLog( "dialog: switch model refused, no frame\n" );
        return 0;
        }

    winuiLog( "dialog: switch model opening\n" );
    const int answer = DialogBoxParamA( GetModuleHandle( 0 ),
                                        MAKEINTRESOURCE( DLG_SWITCH_MODEL ),
                                        winuiFrameWindow(),
                                        (DLGPROC) switchModelProc, 0 );
    winuiLog( "dialog: switch model closed, answer %d\n", answer );

    if( answer != IDOK )
        return 1;               // shown and refused: nothing to apply

    pmModelChosen( gModelChosenIndex );
    return 1;
}

/* ------------------------------------------------------------ the kit ----- */

/* Null everywhere this front has not written a dialog: a caller tests the field,
 * so the kit grows one dialog per commit without any application change. */
static const PmDialogs kPmDialogs =
    {
    &winAboutDialog,        // about
    0,                      // theme
    &winSwitchModelDialog,  // switchModel
    0,                      // settings
    0,                      // prompts
    0,                      // providers
    0,                      // undo
    0,                      // sessions
    0,                      // status
    0,                      // keysToPage
    0                       // sessionsMenuChanged
    };

void pmDialogsInstall( void )
{
    gPmDialogs = &kPmDialogs;
}

#endif  // ATUI_WINUI
