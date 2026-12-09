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

   Two facts about the front rather than about any one dialog.  Text is CP437 bytes --
   what the tvision buffer holds, and what the application's strings are handed to
   tvision as -- and an A-suffixed call reads bytes through the machine's ANSI page
   instead.  That is a measurement and not a caution.  On the Windows 10 target, where
   GetACP answers 1252 and GetOEMCP answers 437, a list row handed to LB_ADDSTRING with
   the byte 0x80 came back as U+20AC, a euro sign, which is CP1252's reading of that
   byte; code page 437's reading, which is what this front's painting puts on the
   screen for the same byte, is U+00C7, a C-cedilla.  So every string in this file goes
   through winuiTextToWide and a W call, exactly as the painting converts before calling
   ExtTextOutW.  A dialog that disagrees with the screen in front of it is a bug a user
   reports as garbled text and a developer chases in the wrong file.

   The second fact is that getting the code point right is as far as this goes: a dialog
   draws with the desktop's UI font, and that font does not carry the box-drawing range.
   Text with 0xB0..0xDF in it arrives in a control as U+2591..U+2580 correctly and is
   drawn as empty boxes -- measured on Wine, where the accented letters in the same
   string came out right beside them.  A dialog is not the grid, and the port should not
   promise it is.  (The template's own strings are a related matter: brcc32 stores them
   wide, so the caption and the static's label in dialogs.rc are ASCII by choice.)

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
#include <stdlib.h>     // atol, for a settings field whose text may hold no digits

#include "tui/pmdialogs.h"
#include "dlgres.h"         // the control numbers dialogs.rc builds the template with

/* The driver's offers: the frame to own a dialog, the one log to say so in, and
 * the status band the kit's status() writes to.  See hardwwin.cpp, where all of
 * them are defined. */
extern "C" HWND winuiFrameWindow( void );
extern "C" void winuiLog( const char *fmt, ... );
extern "C" void winuiTraceFrameMessages( int on );
extern "C" int  winuiTextToWide( const char *text, WCHAR *wide, int maxWide );
extern "C" int  winuiWideToText( const WCHAR *wide, char *text, int maxBytes );
extern "C" void winuiStatusKit( const char *text );
extern "C" void winuiKeysToPageKit( int on );
extern "C" void winuiSessionsMenuChangedKit( void );

/* ------------------------------------------------------------ about ------- */

/* pmdlg.cpp's one-liner, in the API this platform spells it with: a message box
 * is a dialog, and an About is a message.  MB_ICONINFORMATION buys the icon and
 * the beep the toolkit prescribes, MB_OK the one button that dismisses it; the
 * text is the application's, wrapped by hand for the tvision box, which is a
 * box of the same sort of width and wraps the same way.
 *
 * The W entry points, and the driver's conversion in between, because the bytes
 * pmAboutText() returns are the front's text and an A call would read them with the
 * machine's ANSI page: on a CP1252 desktop that turns a byte the grid draws as
 * C-cedilla into a euro sign, in a box sitting in front of that grid.  The caption goes
 * through as a wide literal, since it is this file's text rather than the
 * application's, and it has to keep matching the title the test harness looks for. */
static int winAboutDialog( void )
{
    WCHAR text[ 1024 ];       // the About text is a paragraph; a truncation is logged
    int shown = 0;

    if( winuiFrameWindow() != 0 )
        {
        winuiTextToWide( pmAboutText(), text, 1024 );
        winuiLog( "dialog: about opening\n" );
        winuiTraceFrameMessages( 1 );
        int answer = MessageBoxW( winuiFrameWindow(), text, L"atui - About",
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

/* --------------------------------------------------------------- theme ---- */

/* Whether the dialog the kit last opened reached the screen, set by a dialog
 * procedure and read by the wrapper after its modal loop ends.
 *
 * The kit's answer is fixed by the application rather than by taste: every call
 * site in app.cpp reads `if (gPmDialogs && gPmDialogs->field &&
 * gPmDialogs->field()) return;`, so non-zero means "a native dialog was shown, do
 * not draw yours" and zero means "I have nothing for this".  It is not "the user
 * accepted" -- PM returns whether the box was shown, cancel included -- and an
 * implementation that answered IDOK-or-nothing would have the application draw its
 * tvision picker immediately after a user cancelled the native one.
 *
 * Which is why this is the dialog procedure's answer and not DialogBoxParamW's.
 * A missing template never reaches a procedure: the call returns -1 at once, and a
 * wrapper that claimed "shown" for that would leave the screen with no dialog at
 * all, the fallback suppressed by a claim this front could not keep.  PM's front
 * keeps exactly this flag (pmdlg.cpp's gDlgShown) for exactly this reason. */
static int gDlgShown;

/* Two radio buttons with the application's palette behind them.
 * pmThemeCurrent() says which one is checked when the box opens, pmThemeApply() is
 * the whole of what the tvision picker's OK button did -- set the theme, re-render
 * the screen in the new palette, save the setting -- and nothing in between knows
 * what a theme is.  pmdlg.cpp's dialog is the same four controls with the same
 * words; the caption is this front's own, in the form its dialogs use.
 *
 * BS_AUTORADIOBUTTON in the template does the either/or from a click, so
 * WM_INITDIALOG has one job.  CheckRadioButton rather than the two BM_SETCHECK
 * calls PM uses: it is the call that also settles the group's idea of which button
 * is selected, and PM can afford BM_SETCHECK because its template ships the other
 * radio unchecked, which is a fact about a template and not about this one. */
static BOOL CALLBACK themeProc( HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam )
{
    (void) lParam;

    switch( msg )
        {
    case WM_INITDIALOG:
        CheckRadioButton( hDlg, IDC_THEME_CLASSIC, IDC_THEME_DARK,
                          pmThemeCurrent() == 0 ? IDC_THEME_CLASSIC
                                                : IDC_THEME_DARK );
        gDlgShown = 1;
        winuiLog( "dialog: theme, current %d\n", pmThemeCurrent() );
        return TRUE;

    case WM_COMMAND:
        switch( LOWORD( wParam ) )
            {
        case IDOK:
            /* Which one is on, asked the way PM asks it: the classic button speaks
             * for the group, because a group of two cannot be in any other state.
             * Anything that is not BST_CHECKED reads as "the other one", including
             * a handle that went wrong -- an application that silently switched to
             * classic is a worse failure than one that switched to what the screen
             * was showing, and both are better than a dialog that could not say
             * which it chose, which is why the choice is logged either way. */
            {
            const int classic = (int) SendDlgItemMessage( hDlg, IDC_THEME_CLASSIC,
                                                          BM_GETCHECK, 0, 0 );
            const int which = (classic == BST_CHECKED) ? 0 : 1;

            winuiLog( "dialog: theme accepted %s\n",
                      which == 0 ? "classic" : "dark" );
            pmThemeApply( which );
            EndDialog( hDlg, IDOK );
            return TRUE;
            }

        case IDCANCEL:
            EndDialog( hDlg, IDCANCEL );
            return TRUE;
            }
        return FALSE;

    case WM_CLOSE:
        EndDialog( hDlg, IDCANCEL );
        return TRUE;
        }
    return FALSE;
}

static int winThemeDialog( void )
{
    if( winuiFrameWindow() == 0 )
        {
        winuiLog( "dialog: theme refused, no frame\n" );
        return 0;
        }

    gDlgShown = 0;
    winuiLog( "dialog: theme opening\n" );
    const int answer = DialogBoxParamW( GetModuleHandle( 0 ),
                                        MAKEINTRESOURCEW( DLG_THEME ),
                                        winuiFrameWindow(),
                                        (DLGPROC) themeProc, 0 );
    winuiLog( "dialog: theme closed, answer %d\n", answer );

    /* Refusing a theme is not an event: no apply, no log beyond the closed line. */
    return gDlgShown;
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
            WCHAR row[ 256 ];         // one label at a time, converted the front's
                                      // way: see winAboutDialog for why the W call
            const int count = pmModelCount();
            int i;

            for( i = 0; i < count; ++i )
                {
                winuiTextToWide( pmModelLabel( i ), row, 256 );
                SendMessageW( list, LB_ADDSTRING, 0, (LPARAM) row );
                }
            const int active = pmModelActive();
            if( active >= 0 && active < count )
                SendMessage( list, LB_SETCURSEL, (WPARAM) active, 0 );
            gDlgShown = 1;      // on the screen: see gDlgShown above and the
                                // wrapper's answer, which is this, not EndDialog's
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

    gDlgShown = 0;
    winuiLog( "dialog: switch model opening\n" );
    /* DialogBoxParamW rather than A: no text crosses this call -- the caption and the
     * static's label come from the template, which stores them wide -- so the choice
     * is not a conversion but a habit, and the habit this file now keeps.
     *
     * MAKEINTRESOURCEW, spelled: these headers default to the A dialect, so plain
     * MAKEINTRESOURCE hands a `char *` to a `wchar_t *` parameter and the compiler is
     * right to refuse it.  It is worth refusing: a template id that arrives widened
     * one way and read the other is a resource the system cannot find, and
     * FindResource's answer to that is a null handle rather than a question. */
    const int answer = DialogBoxParamW( GetModuleHandle( 0 ),
                                        MAKEINTRESOURCEW( DLG_SWITCH_MODEL ),
                                        winuiFrameWindow(),
                                        (DLGPROC) switchModelProc, 0 );
    winuiLog( "dialog: switch model closed, answer %d\n", answer );

    /* Accepted: the application does the switch, the save and the status line.
     * Refused: nothing to apply.  Both answer gDlgShown, because what the caller is
     * asking is whether it should draw its own list, and a dialog that appeared and
     * was said "no" to is still a dialog that appeared. */
    if( answer == IDOK )
        pmModelChosen( gModelChosenIndex );

    return gDlgShown;
}

/* ----------------------------------------------------------- settings ----- */

/* The whole settings form: three numeric fields with their ranges written beside
 * them, the permission either-or-three, and the judging model the agent uses.
 * Everything on it belongs to the application -- pmSettingsSnapshot() fills the
 * box, pmSettingsApply() is the tvision OK path with its clamps -- and what this
 * unit adds is the arithmetic of "unchanged", which is the part a form has and a
 * list box does not.
 *
 * Two directions of text, which is new for this front.  The judging model field is
 * the application's text coming *out* of a control after the user edited it, so the
 * conversion runs the other way (winuiWideToText) and can fail in a way the inbound
 * one cannot: a control will hold a character code page 437 has no byte for.  What
 * happens then is measured rather than assumed, and logged either way.
 *
 * "Unchanged" is the tvision editor's rule, kept as pmdlg.cpp keeps it: a numeric
 * field with no digit in it at all leaves that setting where it was, and counting
 * starts at the first digit.  It is a strange rule in a native box, and it is the
 * rule the same dialog has on OS/2 and in the tvision build, which is the reason the
 * front's own dialogs keep it: three dialogs with three ideas of what an empty field
 * means is three ways for the user's OK button to lie. */
static PmSettings gSet;         // what the box opened on: the "unchanged" answers

static void setControlText( HWND dlg, int id, const char *text )
{
    WCHAR wide[ 160 ];

    winuiTextToWide( text, wide, (int) ( sizeof( wide ) / sizeof( wide[ 0 ] ) ) );
    SetDlgItemTextW( dlg, id, wide );
}

static void getControlText( HWND dlg, int id, char *out, int maxBytes )
{
    WCHAR wide[ 160 ];
    const HWND ctl = GetDlgItem( dlg, id );

    if( ctl == 0 )
        {
        out[ 0 ] = '\0';
        return;
        }

    /* Measured on the providers dialog's url field, which carries this function: a
     * control holds more than the store's field even after this dialog has put its
     * EM_LIMITTEXT on it, because that limit stops typing and pasting and not
     * SetWindowText -- 140 characters went in and 140 stayed with the limit set to 127.
     * The copy is therefore the last thing standing between an over-long value and a
     * silent loss, so when it does lose something that is said out loud: which control,
     * how much it held, and how much the caller could take. */
    const int held = (int) SendMessage( ctl, WM_GETTEXTLENGTH, 0, 0 );

    GetDlgItemTextW( dlg, id, wide, (int) ( sizeof( wide ) / sizeof( wide[ 0 ] ) ) );
    winuiWideToText( wide, out, maxBytes );
    if( held > maxBytes - 1 )
        winuiLog( "dialog: control %d holds %d character(s), the field takes %d:"
                  " %d dropped\n", id, held, maxBytes - 1, held - (maxBytes - 1) );
}

static long fieldLong( HWND dlg, int id, long keep )
{
    char text[ 32 ];
    int i = 0;

    getControlText( dlg, id, text, sizeof( text ) );
    while( text[ i ] != '\0' && ( text[ i ] < '0' || text[ i ] > '9' ) )
        ++i;
    if( text[ i ] == '\0' )
        return keep;
    return atol( text + i );
}

static void hideControl( HWND dlg, int id )
{
    const HWND ctl = GetDlgItem( dlg, id );

    if( ctl != 0 )
        ShowWindow( ctl, SW_HIDE );
}

static BOOL CALLBACK settingsProc( HWND hDlg, UINT msg, WPARAM wParam,
                                   LPARAM lParam )
{
    (void) lParam;

    switch( msg )
        {
    case WM_INITDIALOG:
        {
        char text[ 64 ];

        pmSettingsSnapshot( &gSet );

        sprintf( text, "%d", gSet.promptLines );
        setControlText( hDlg, IDC_SET_PROMPT, text );
        sprintf( text, "%d to %d", gSet.promptMin, gSet.promptMax );
        setControlText( hDlg, IDC_SET_NOTE_PROMPT, text );

        sprintf( text, "%d", gSet.wheelLines );
        setControlText( hDlg, IDC_SET_WHEEL, text );
        sprintf( text, "%d to %d", gSet.wheelMin, gSet.wheelMax );
        setControlText( hDlg, IDC_SET_NOTE_WHEEL, text );

        sprintf( text, "%d", gSet.requestMinutes );
        setControlText( hDlg, IDC_SET_REQUEST, text );
        sprintf( text, "%d to %d", gSet.requestMin, gSet.requestMax );
        setControlText( hDlg, IDC_SET_NOTE_REQUEST, text );

        /* The model name is the one field the user can type arbitrary text into,
         * and the struct's own size is the limit that matters: it is what
         * pmSettingsApply() is going to copy into.  EM_LIMITTEXT caps the control at
         * the same length so the box cannot hold more than the seam can carry. */
        setControlText( hDlg, IDC_SET_JUDGE_MODEL, gSet.judgeModel );
        SendDlgItemMessage( hDlg, IDC_SET_JUDGE_MODEL, EM_LIMITTEXT,
                            (WPARAM) ( sizeof( gSet.judgeModel ) - 1 ), 0 );

        sprintf( text, "%d", gSet.judgeSeconds );
        setControlText( hDlg, IDC_SET_JUDGE_SEC, text );
        sprintf( text, "%d to %d", gSet.judgeMin, gSet.judgeMax );
        setControlText( hDlg, IDC_SET_NOTE_JUDGE, text );

        sprintf( text, "%ld", gSet.commandTimeout );
        setControlText( hDlg, IDC_SET_CMD_TIMEOUT, text );
        sprintf( text, "%ld to %ld, 0 = none", gSet.commandMin, gSet.commandMax );
        setControlText( hDlg, IDC_SET_NOTE_CMD, text );

        CheckRadioButton( hDlg, IDC_SET_MODE_ASK, IDC_SET_MODE_AGENT,
                          gSet.permissionMode == 0 ? IDC_SET_MODE_ASK
                        : gSet.permissionMode == 1 ? IDC_SET_MODE_EXACT
                                                   : IDC_SET_MODE_AGENT );

        /* A build with no agent shows none of the agent's fields, and OK then changes
         * none of them: absent fields and unparseable fields both mean "unchanged",
         * which is the promise the tvision dialog makes and this one keeps. */
        if( !gSet.agentAvailable )
            {
            hideControl( hDlg, IDC_SET_MODE_AGENT );
            hideControl( hDlg, IDC_SET_JUDGE_MODEL );
            hideControl( hDlg, IDC_SET_JUDGE_SEC );
            hideControl( hDlg, IDC_SET_NOTE_JUDGE );
            }

        gDlgShown = 1;
        winuiLog( "dialog: settings, %d field(s) shown, mode %d, agent %d\n",
                  gSet.agentAvailable ? 11 : 7, gSet.permissionMode,
                  gSet.agentAvailable );
        return TRUE;
        }

    case WM_COMMAND:
        switch( LOWORD( wParam ) )
            {
        case IDOK:
            {
            PmSettings s = gSet;

            s.promptLines = (int) fieldLong( hDlg, IDC_SET_PROMPT,
                                             gSet.promptLines );
            s.wheelLines = (int) fieldLong( hDlg, IDC_SET_WHEEL,
                                            gSet.wheelLines );
            s.requestMinutes = (int) fieldLong( hDlg, IDC_SET_REQUEST,
                                                gSet.requestMinutes );
            s.judgeSeconds = (int) fieldLong( hDlg, IDC_SET_JUDGE_SEC,
                                              gSet.judgeSeconds );
            s.commandTimeout = fieldLong( hDlg, IDC_SET_CMD_TIMEOUT,
                                          gSet.commandTimeout );
            getControlText( hDlg, IDC_SET_JUDGE_MODEL, s.judgeModel,
                          sizeof( s.judgeModel ) );

            /* Which radio the group holds; none of them -- the hidden agent radio of
             * a no-agent build, say -- keeps the mode the box opened on. */
            if( SendDlgItemMessage( hDlg, IDC_SET_MODE_ASK, BM_GETCHECK, 0, 0 )
                    == BST_CHECKED )
                s.permissionMode = 0;
            else if( SendDlgItemMessage( hDlg, IDC_SET_MODE_EXACT, BM_GETCHECK,
                                         0, 0 ) == BST_CHECKED )
                s.permissionMode = 1;
            else if( SendDlgItemMessage( hDlg, IDC_SET_MODE_AGENT, BM_GETCHECK,
                                         0, 0 ) == BST_CHECKED )
                s.permissionMode = 2;

            winuiLog( "dialog: settings applied: prompt %d, wheel %d, request %d,"
                      " mode %d, judge %d s [%s], cmd %ld\n",
                      s.promptLines, s.wheelLines, s.requestMinutes,
                      s.permissionMode, s.judgeSeconds, s.judgeModel,
                      (long) s.commandTimeout );
            pmSettingsApply( &s );
            EndDialog( hDlg, IDOK );
            return TRUE;
            }

        case IDCANCEL:
            EndDialog( hDlg, IDCANCEL );
            return TRUE;
            }
        return FALSE;

    case WM_CLOSE:
        EndDialog( hDlg, IDCANCEL );
        return TRUE;
        }
    return FALSE;
}

static int winSettingsDialog( void )
{
    if( winuiFrameWindow() == 0 )
        {
        winuiLog( "dialog: settings refused, no frame\n" );
        return 0;
        }

    gDlgShown = 0;
    winuiLog( "dialog: settings opening\n" );
    const int answer = DialogBoxParamW( GetModuleHandle( 0 ),
                                        MAKEINTRESOURCEW( DLG_SETTINGS ),
                                        winuiFrameWindow(),
                                        (DLGPROC) settingsProc, 0 );
    winuiLog( "dialog: settings closed, answer %d\n", answer );

    /* Refusing changes nothing: pmSettingsApply() is the only writer and it is
     * reached from OK and nowhere else. */
    return gDlgShown;
}

/* --------------------------------------------------------------- undo ----- */

/* The journal list -- ordinal, path, clock -- with the two things you can do to an
 * entry: put the saved copy back, or throw it away.  Header, rows, status line and
 * both verbs come from the application (pmdialogs.h), including the permission
 * policy: pmUndoNeedsConfirm() is the same question restoreEntry_ asks through
 * tools::decide(), and pmUndoQuestion() is the text askYesNo_ showed.  What this
 * unit adds is a place to see the list and a way to answer.
 *
 * A row's entry is named by the number the row's text opens with, exactly as the
 * tvision dialog and pmdlg.cpp do it.  The display index would answer as well here,
 * because the template does not sort and rows are inserted in the application's
 * order -- but it would answer as well *until* something sorted them, and the
 * failure is silent: the box shows one file's name and restores another.  Reading
 * the ordinal is what the row says, so it is what is used.
 *
 * Both actions refill the list afterwards, as the other two fronts do, which
 * drops the selection: the rows are rebuilt from the journal and the old selection
 * is a position in a list that no longer exists.  What none of the three fronts
 * can see is an entry appearing in the journal between opening the box and
 * clicking, which moves every ordinal after it; tvision notices only when the
 * number falls outside the list, and this front matches that rather than inventing
 * a fourth opinion. */
static HWND undoList( HWND dlg )
{
    return GetDlgItem( dlg, IDC_UNDO_LIST );
}

static void undoRowText( HWND list, int row, char *out, int maxBytes )
{
    WCHAR wide[ 256 ];

    if( SendMessageW( list, LB_GETTEXT, (WPARAM) row, (LPARAM) wide ) != LB_ERR )
        winuiWideToText( wide, out, maxBytes );
    else
        out[ 0 ] = '\0';
}

/* Rebuilds the rows and the header line from the application. */
static void undoFill( HWND dlg )
{
    const HWND list = undoList( dlg );
    const int count = pmUndoCount();       // this is what rebuilds the app's snapshot
    WCHAR row[ 256 ];
    HDC dc;
    HFONT font, previous;
    int i, widest;

    if( list == 0 )
        return;

    SendMessage( list, LB_RESETCONTENT, 0, 0 );
    for( i = 0; i < count; ++i )
        {
        winuiTextToWide( pmUndoLabel( i ), row, (int) ( sizeof( row ) / sizeof( row[ 0 ] ) ) );
        SendMessageW( list, LB_ADDSTRING, 0, (LPARAM) row );
        }

    /* A row is a path and a clock, and a path is longer than a dialog.  The
     * horizontal scroll bar is only honest if its size is the text's size, so the
     * widest row is measured in the list's own font and handed to the control.
     * GetDC rather than BeginPaint: this runs at init and after an action, not in
     * response to WM_PAINT. */
    widest = 0;
    dc = GetDC( list );
    font = (HFONT) SendMessage( list, WM_GETFONT, 0, 0 );
    previous = font != 0 ? (HFONT) SelectObject( dc, font ) : 0;
    for( i = 0; i < count; ++i )
        {
        if( SendMessageW( list, LB_GETTEXT, (WPARAM) i, (LPARAM) row ) != LB_ERR )
            {
            SIZE extent;

            if( GetTextExtentPoint32W( dc, row,
                                       (int) wcslen( row ), &extent )
                && extent.cx > widest )
                widest = extent.cx;
            }
        }
    if( previous != 0 )
        SelectObject( dc, previous );
    ReleaseDC( list, dc );
    SendMessage( list, LB_SETHORIZONTALEXTENT, (WPARAM) ( widest + 8 ), 0 );

    setControlText( dlg, IDC_UNDO_HEADER, pmUndoHeader() );
    {
    /* The two numbers the horizontal scroll bar's honest size is made of: how wide
     * the widest row is and how wide the control gets to show it.  Logged together
     * because either alone means nothing -- 430 px of text is a bug or a non-event
     * depending on the client width, and the client width is not something to infer
     * from the template's dialog units. */
    RECT work;

    GetClientRect( list, &work );
    winuiLog( "dialog: undo filled, %d row(s), widest %d px in %d px of list,"
              " header %d char(s)\n",
              count, widest, (int) ( work.right - work.left ),
              (int) strlen( pmUndoHeader() ) );
    }
}

/* Which entry the selected row means, by the number its label opens with.  -1 for
 * nothing selected or a row that does not start with a number, -2 for a number the
 * journal no longer holds -- the two cases the tvision dialog words differently
 * ("Pick a row first." against "That row is out of date"), which is worth keeping
 * apart here too even though pmdlg.cpp folds them together. */
static int undoWhich( HWND dlg )
{
    const HWND list = undoList( dlg );
    const int sel = (int) SendMessage( list, LB_GETCURSEL, 0, 0 );
    const int count = pmUndoCount();
    char row[ 200 ];
    int i = 0, which;

    if( sel == LB_ERR || sel < 0 )
        return -1;
    undoRowText( list, sel, row, (int) sizeof( row ) );
    while( row[ i ] != '\0' && row[ i ] >= '0' && row[ i ] <= '9' )
        ++i;
    if( i == 0 )
        return -1;
    row[ i ] = '\0';
    which = (int) atol( row ) - 1;
    if( which < 0 || which >= count )
        return -2;
    winuiLog( "dialog: undo row %d says ordinal %d\n", sel, which + 1 );
    return which;
}

/* A yes/no question above the dialog, with No the default -- the same default the
 * tvision answer buttons had and the same one pmdlg.cpp passes to WinMessageBox.
 *
 * Owned by the dialog rather than by the frame, because it is the dialog's question
 * and it is the dialog it must sit on.  What that costs is the thing to measure: a
 * message box disables its owner, and this dialog is itself already disabled by
 * being a child of the disabled frame, so a naive enable-on-exit could leave the
 * application's window clickable underneath a modal loop.  IsWindowEnabled at the
 * three points -- before, above the box, after -- is in the harness for that. */
static int askYesNo( HWND owner, const WCHAR *caption, const char *body )
{
    WCHAR text[ 1024 ];

    winuiTextToWide( body, text, (int) ( sizeof( text ) / sizeof( text[ 0 ] ) ) );
    const int answer = MessageBoxW( owner, text, caption, MB_YESNO | MB_DEFBUTTON2 );

    winuiLog( "dialog: undo question answered %d\n", answer );
    return answer == IDYES;
}

static void undoAction( HWND dlg, int discardIt )
{
    char message[ 512 ];
    const int which = undoWhich( dlg );

    if( which == -2 )
        {
        winuiLog( "dialog: undo chosen row is out of date, list refilled\n" );
        setControlText( dlg, IDC_UNDO_STATUS,
                        "That row is out of date; the list has been refreshed." );
        undoFill( dlg );
        return;
        }
    if( which < 0 )
        {
        /* Stay in the dialog and say why, as the other two fronts do.  A verb that
         * did nothing to no file and closed is indistinguishable from one that
         * worked. */
        winuiLog( "dialog: undo %s with no row chosen\n",
                  discardIt ? "discard" : "restore" );
        setControlText( dlg, IDC_UNDO_STATUS, "Pick a row first." );
        return;
        }

    if( discardIt )
        {
        /* Discarding is the one action here that cannot be undone: the saved copy is
         * the only thing holding what the file used to contain.  So it asks always,
         * with the same words, in every front. */
        char question[ 1024 ];

        sprintf( question,
                 "Throw away the saved copy of\n\n  %s\n\nfrom %s? Nothing else "
                 "holds what was in that file before atui changed it.",
                 pmUndoTarget( which ), pmUndoStamp( which ) );
        if( !askYesNo( dlg, L"atui - Discard saved copy", question ) )
            {
            undoFill( dlg );
            return;
            }
        pmUndoDiscard( which, message, (int) sizeof( message ) );
        }
    else
        {
        /* Restoring asks only when the application's own rules would not let it
         * write the file without a person -- which is the same test the tvision
         * path applies, so a policy that protects .env protects it from this box
         * too. */
        if( pmUndoNeedsConfirm( which ) )
            {
            char question[ 1024 ];

            pmUndoQuestion( which, question, (int) sizeof( question ) );
            if( !askYesNo( dlg, L"atui - Restore file", question ) )
                {
                winuiLog( "dialog: restore %d declined by the person\n", which );
                setControlText( dlg, IDC_UNDO_STATUS, "Not restored: you said no" );
                undoFill( dlg );
                return;
                }
            }
        pmUndoRestore( which, message, (int) sizeof( message ) );
        }

    setControlText( dlg, IDC_UNDO_STATUS, message );
    undoFill( dlg );
}

static BOOL CALLBACK undoProc( HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam )
{
    (void) lParam;

    switch( msg )
        {
    case WM_INITDIALOG:
        undoFill( hDlg );
        gDlgShown = 1;      // on the screen: the wrapper answers this, not EndDialog
        return TRUE;

    case WM_COMMAND:
        switch( LOWORD( wParam ) )
            {
        case IDC_UNDO_RESTORE:
            undoAction( hDlg, 0 );
            return TRUE;

        case IDC_UNDO_DISCARD:
            undoAction( hDlg, 1 );
            return TRUE;

        case IDCANCEL:
            winuiLog( "dialog: undo closing\n" );
            EndDialog( hDlg, IDCANCEL );
            return TRUE;
            }
        return FALSE;

    case WM_CLOSE:
        EndDialog( hDlg, IDCANCEL );
        return TRUE;
        }
    return FALSE;
}

static int winUndoDialog( void )
{
    if( winuiFrameWindow() == 0 )
        {
        winuiLog( "dialog: undo refused, no frame\n" );
        return 0;
        }

    gDlgShown = 0;
    winuiLog( "dialog: undo opening\n" );
    const int answer = DialogBoxParamW( GetModuleHandle( 0 ),
                                        MAKEINTRESOURCEW( DLG_UNDO ),
                                        winuiFrameWindow(),
                                        (DLGPROC) undoProc, 0 );
    winuiLog( "dialog: undo closed, answer %d\n", answer );

    /* Nothing here restores or discards: both verbs are the application's and are
     * reached from their buttons only. */
    return gDlgShown;
}

/* ------------------------------------------------------------ prompts ----- */

/* The instruction file's parts a person can see, and the one they can change.  The
 * file owns the instruction lines: this box reads them through pmPromptsView(),
 * which loads the file every time it is called, and OK applies only the checkbox.
 * That shape is the whole design -- the real editor may be sitting on the file with
 * unsaved work, so a dialog that offered a second place to type them would be a
 * second owner and a race with the first.
 *
 * "Edit in editor..." is new among this front's dialogs in one way: it starts another
 * process, and on this platform that process owns the dialog for a while.  What was
 * assumed here while this was written -- that cmd hands back as soon as an application
 * with its own window is up, so notepad arrives and Reload is the user saying when --
 * is not what happens, and the target is what said so: with the default editor,
 * system("notepad <path>") had not returned while notepad was running and returned the
 * moment notepad was stopped.  A command started this way waits for its application
 * whether or not that application has a window, so the modal dialog and the disabled
 * frame beneath it are frozen for the editor's lifetime.  An editor command that does
 * not wait exists (`start notepad` returned with notepad still open, measured), and it
 * is part of the editor the user configures, not of this dialog: the shared
 * openPromptsEditor() in src/core/promptfile.cpp makes the call, and it makes it the
 * same way for every Windows front, which is why this is recorded here rather than
 * quietly worked around -- a front that overrode the user's editor command to launch it
 * differently would be a second opinion about what "edit" means, and it would fix one
 * front of several.
 *
 * So there is no "File saved by the editor." message either.  The tvision dialog says
 * that, and on Unix it is true: system() waits for the editor and the file is saved
 * when the call returns.  Here the call returning says one thing when the editor was
 * notepad and another when it was `start notepad`, and a status line whose truth
 * depends on a line of someone's configuration is worse than no status line, because
 * the reader has to know the configuration to believe it.  What the front says is only
 * that it started something and where to look when it has saved. */
static PmPromptsView gPrompts;

/* The widest text this dialog writes, beside the room it has to fit in, both in
 * pixels and both read from the live controls.
 *
 * A static text does not scroll, does not ellipsize and does not say anything when it
 * is handed more than it can draw: it wraps into its own height and clips whatever
 * does not fit.  The undo header proved that much on screen, and this dialog is the
 * one place the front is handed text it did not choose -- the path of a file it did
 * not pick, and lines of prose from a file it does not own, fitted to the *column*
 * width of a tvision dialog rather than to the pixel width of this one.  Which of the
 * two is wider is not something to find out from a bug report about a cut-off
 * sentence, so the numbers are written into the log on every fill: 512 px of text in
 * 645 px of static is a fact, and 812 in 645 is a different one.
 *
 * The extent is measured in the control's own font rather than in the dialog's
 * default, because they are the same font only by luck: the template asks for one and
 * the system may substitute, which is the whole reason the number has to come from
 * the window manager. */
static void notePromptsWidths( HWND dlg )
{
    static const int kIds[] = { IDC_PROMPT_PATH, IDC_PROMPT_COUNT,
                                IDC_PROMPT_PREV1, IDC_PROMPT_PREV2,
                                IDC_PROMPT_PREV3, IDC_PROMPT_BRIEF };
    HDC dc;
    int widest = 0, room = 0, id = 0;
    DWORD widestStyle = 0;
    size_t i;

    dc = GetDC( dlg );
    if( dc == 0 )
        return;

    for( i = 0; i < sizeof( kIds ) / sizeof( kIds[ 0 ] ); ++i )
        {
        HWND ctl = GetDlgItem( dlg, kIds[ i ] );
        WCHAR wide[ 192 ];
        HFONT font, previous;
        SIZE extent;
        RECT rc;
        int n;

        if( ctl == 0 )
            continue;
        n = (int) GetWindowTextW( ctl, wide,
                                  (int) ( sizeof( wide ) / sizeof( wide[ 0 ] ) ) - 1 );
        if( n <= 0 )
            continue;

        extent.cx = 0;
        extent.cy = 0;
        font = (HFONT) SendMessage( ctl, WM_GETFONT, 0, 0 );
        previous = font != 0 ? (HFONT) SelectObject( dc, font ) : 0;
        GetTextExtentPoint32W( dc, wide, n, &extent );
        if( previous != 0 )
            SelectObject( dc, previous );
        GetClientRect( ctl, &rc );

        if( extent.cx > widest )
            {
            widest = extent.cx;
            room = (int) ( rc.right - rc.left );
            id = kIds[ i ];
            widestStyle = (DWORD) GetWindowLong( ctl, GWL_STYLE );
            }
        }

    ReleaseDC( dlg, dc );
    /* The last words name what the control does with an overflow rather than
     * repeating that the text is long: whether it marks the cut or loses it is the
     * fact a reader needs, and it is a property of the window, so it is read off the
     * window rather than assumed from the template.
     *
     * Both ellipsis styles are modifiers of a left-aligned static rather than kinds
     * of static, so they sit above SS_TYPEMASK and the test is a plain mask.  The
     * name has one L: SS_PATHELLIPSIS is what every Windows header has spelled it,
     * including the ones whose documentation writes the style with three. */
    winuiLog( "dialog: prompts widest text %d px in %d px of control %d%s\n",
              widest, room, id,
              widest <= room
                  ? ""
                  : (widestStyle & (SS_ENDELLIPSIS | SS_PATHELLIPSIS)) != 0
                        ? ", cut short with an ellipsis"
                        : ", CLIPPED WITH NO MARK" );
}

static void promptsFill( HWND dlg, const char *status )
{
    char text[ 256 ];
    const int idPreview[ 3 ] = { IDC_PROMPT_PREV1, IDC_PROMPT_PREV2,
                                 IDC_PROMPT_PREV3 };
    int i;

    pmPromptsView( &gPrompts );       // reads the file: this is what Reload means

    sprintf( text, "Instructions file: %s", gPrompts.filePath );
    setControlText( dlg, IDC_PROMPT_PATH, text );

    sprintf( text, "%d lines. Editor: %s%s", gPrompts.lineCount,
             gPrompts.editorName,
             gPrompts.lineCount == 0 ? "  (Edit creates the file)" : "" );
    setControlText( dlg, IDC_PROMPT_COUNT, text );

    for( i = 0; i < 3; ++i )
        {
        if( gPrompts.preview[ i ][ 0 ] != '\0' )
            sprintf( text, "| %s", gPrompts.preview[ i ] );
        else if( gPrompts.lineCount > i )
            strcpy( text, "|" );
        else
            strcpy( text, "| (empty -- nothing extra rides the request)" );
        setControlText( dlg, idPreview[ i ], text );
        }

    /* BM_SETCHECK can set but not clear, which is why pmdlg.cpp asks the button what
     * it already thinks and clicks it when the two disagree.  Win32's check-state
     * message takes the state, so one call says both; copying PM's click would be
     * keeping a workaround for an API that this one does not have. */
    CheckDlgButton( dlg, IDC_PROMPT_BRIEF,
                    gPrompts.hostBrief ? BST_CHECKED : BST_UNCHECKED );

    if( status != 0 )
        setControlText( dlg, IDC_PROMPT_STATUS, status );
    notePromptsWidths( dlg );

    winuiLog( "dialog: prompts filled, %d line(s), brief %d, editor [%s]\n",
              gPrompts.lineCount, gPrompts.hostBrief, gPrompts.editorName );
}

static BOOL CALLBACK promptsProc( HWND hDlg, UINT msg, WPARAM wParam,
                                  LPARAM lParam )
{
    (void) lParam;

    switch( msg )
        {
    case WM_INITDIALOG:
        promptsFill( hDlg, "OK keeps the checkbox; the lines belong to the file." );
        gDlgShown = 1;      // on the screen: the wrapper answers this, not EndDialog
        return TRUE;

    case WM_COMMAND:
        switch( LOWORD( wParam ) )
            {
        case IDC_PROMPT_EDIT:
            {
            const int before = gPrompts.lineCount;

            /* No claim about what the editor did: pmPromptsEdit() reports nothing
             * back, and the refill underneath this reads the file again whatever
             * happened.  What is logged is the file's own line count before and after
             * the call, which is how a run can tell an editor that was waited for
             * from one that was started and left running.
             *
             * The status line says only that the editor was started, and points at the
             * button that notices when it has saved.  That is the whole sentence this
             * front can say without knowing what the user's editor command was. */
            pmPromptsEdit();
            promptsFill( hDlg, "Started the editor.  Reload reads the file again." );
            winuiLog( "dialog: prompts editor started, lines %d -> %d\n",
                      before, gPrompts.lineCount );
            return TRUE;
            }

        case IDC_PROMPT_RELOAD:
            promptsFill( hDlg, "Reloaded from the file." );
            return TRUE;

        case IDOK:
            {
            const int brief = IsDlgButtonChecked( hDlg, IDC_PROMPT_BRIEF )
                                  == BST_CHECKED ? 1 : 0;

            /* The checkbox and nothing else.  Saving the instruction lines from here
             * would be the race the shape exists to avoid. */
            winuiLog( "dialog: prompts accepted, brief %d, file still %d line(s)\n",
                      brief, gPrompts.lineCount );
            pmPromptsOk( brief );
            EndDialog( hDlg, IDOK );
            return TRUE;
            }

        case IDCANCEL:
            winuiLog( "dialog: prompts closing, nothing applied\n" );
            EndDialog( hDlg, IDCANCEL );
            return TRUE;
            }
        return FALSE;

    case WM_CLOSE:
        EndDialog( hDlg, IDCANCEL );
        return TRUE;
        }
    return FALSE;
}

static int winPromptsDialog( void )
{
    if( winuiFrameWindow() == 0 )
        {
        winuiLog( "dialog: prompts refused, no frame\n" );
        return 0;
        }

    gDlgShown = 0;
    winuiLog( "dialog: prompts opening\n" );
    const int answer = DialogBoxParamW( GetModuleHandle( 0 ),
                                        MAKEINTRESOURCEW( DLG_PROMPTS ),
                                        winuiFrameWindow(),
                                        (DLGPROC) promptsProc, 0 );
    winuiLog( "dialog: prompts closed, answer %d\n", answer );

    /* Nothing to undo: the file was not written, and the checkbox is only passed on
     * through OK, as in the tvision dialog and pmdlg.cpp. */
    return gDlgShown;
}

/* ------------------------------------------------------------ providers ----- */

/* The store's editor: the providers, five fields, a checkbox, the models of the one
 * being edited, and the three verbs that persist on the spot.  The application's half
 * is pmdialogs.h's eleven functions and the persistence split they were written
 * around -- field edits commit on OK, New, Delete, Make active and picking a model
 * save where they stand, Refresh touches memory only -- and pmdlg.cpp is the shape
 * this one matches, down to the words the status line says, because three dialogs
 * with three vocabularies are three things a person has to learn.
 *
 * What is this front's own is two decisions, both about identity, and the first is
 * the one worth the paragraph.  A PM list box sorts unless told otherwise, so
 * pmdlg.cpp resolves a provider from the row's *text* with the active marker's
 * trailing space and asterisk trimmed off -- correct, and correct until a provider is
 * named something that ends in one of those characters, at which point the lookup can
 * answer for a different provider than the row that was clicked.  This front does not
 * sort, so the row's position IS the store's index and nothing has to be parsed out of
 * the display.  The position is not left uncheckable either, because the assumption's
 * failure is silent and misdirected -- a dialog that edits the provider next to the
 * one that was clicked reads like a typo in a settings file -- so before a row means
 * anything its text is read back and compared, whole and untrimmed, with the exact
 * string this front paints at that index by the same function that painted it.  A
 * disagreement refuses the action and logs both strings.  One strcmp buys the
 * difference between the row you clicked and its neighbour, and it cannot be confused
 * by a name that ends in " *", which is what the trimming was for in the first place.
 *
 * The second is that a field's ceiling is the store's, not the toolkit's.  Each of the
 * five writes back into a fixed array in PmProvider -- 63, 127, 63, 127, 15 -- and an
 * edit control on its own accepts a great deal more: the five arrived at init with a
 * limit of 30000 characters each, read the same on the Windows 10 target as under wine,
 * which the front replaces with the store's own numbers.  (The log says what it found on
 * the machine a run is on, so nobody has to believe this number from here.)  What the
 * limit buys is bounded typing and pasting, and it does not bound every way text gets
 * in -- measured, SetWindowText put 140 characters into the field this dialog had just
 * limited to 127 -- so the copy out is still what protects the store, and
 * getControlText() says out loud when it cuts.  Both halves are worth having: the limit
 * is the one a person can see, and the copy is the one that cannot be talked around.
 *
 * Refresh reads the url and key as typed, uncommitted edits included, and saves
 * nothing: a person who has retyped the fields and presses Refresh means the server in
 * the fields, and a Refresh that asked the last saved one would answer about the wrong
 * machine in a way that looks like the wrong machine's fault.  That is the tvision
 * reading and the PM reading, and the error it reports goes to the status line whole --
 * in the log, which does not clip, because the static does. */
static int gProvEditing;        /* which provider the fields describe */
static int gProvRow;            /* the list row already applied for it */
static int gProvModelRow;       /* the model row already applied, to no action */

static void providersStatus( HWND dlg, const char *text )
{
    /* Logged as well as shown: the status static is 286 dialog units with
     * SS_ENDELLIPSIS, and the refresh path hands back an error string of up to 200
     * bytes -- a clipped error is an error nobody can read, and the log is where the
     * whole sentence still exists. */
    setControlText( dlg, IDC_PROV_STATUS, text );
    winuiLog( "dialog: providers status [%s]\n", text );
}

/* One edit's ceiling, set to what the store's field can hold.  The number it found
 * there is logged, because the reason this function exists is a property of the
 * platform rather than a choice, and the next person to read it should not have to
 * take that on faith: `was` is how much the control would accept on its own.
 *
 * EM_LIMITTEXT is the spelling this SDK has always had; EM_SETLIMITTEXT is the same
 * message under a later name (winuser.h says so: "EM_SETLIMITTEXT EM_LIMITTEXT
 * ;win40 Name change"), and the older one is what a Win16 build will still find.
 *
 * `dialog` names which box the line is about, because two of them now share this
 * helper and a log that says "limit 30000 -> 80" without saying whose field it is
 * describes nothing. */
static void limitField( HWND dlg, int id, int bytes,
                        const char *dialog, const char *field )
{
    const HWND ctl = GetDlgItem( dlg, id );

    /* The null test is not ceremony: SendMessage to a null window handle is a message
     * to the desktop window, and a dialog whose control was missed would then appear to
     * work. */
    if( ctl != 0 )
        {
        const int was = (int) SendMessage( ctl, EM_GETLIMITTEXT, 0, 0 );

        SendMessage( ctl, EM_LIMITTEXT, (WPARAM) bytes, 0 );
        winuiLog( "dialog: %s %s limit %d -> %d\n", dialog, field, was, bytes );
        }
}

static void providerRowText( HWND list, int row, char *out, int maxBytes )
{
    WCHAR wide[ 160 ];       /* the longest row is 63 + " *": 160 wide is room */

    out[ 0 ] = '\0';
    if( SendMessageW( list, LB_GETTEXT, (WPARAM) row, (LPARAM) wide ) != LB_ERR )
        winuiWideToText( wide, out, maxBytes );
}

/* What row i of the providers list says, in the store's order, with tvision's " *"
 * on the active one.  One function builds it, and two callers use it: the code that
 * paints the rows and the code that checks a row it is about to act on.  That is the
 * whole point of writing it down once -- the check is only worth what it costs to keep
 * it in step with the display, and a second copy of the format is where that drifts.
 *
 * This CRT has no snprintf, so the bound is arithmetic rather than enforced: the
 * longest name the store can hold is 63 bytes and the marker is two, so every caller
 * needs 66 and the two in this file pass buffers of 96 and 128. */
static void providerRowFor( int i, char *out, int maxBytes )
{
    (void) maxBytes;      /* see the arithmetic above */
    sprintf( out, "%s%s", pmProvName( i ), i == pmProvActive() ? " *" : "" );
}

/* Which provider a row of the list means: the row's position, provided the row's text
 * is still exactly what this front painted there.
 *
 * The position is the identity, because the template does not sort and the rows are
 * added in the store's order.  The comparison is not what finds the provider -- it is
 * what refuses to answer when the list and the store no longer agree, which is the
 * only way a wrong answer here would ever be seen: a box that edits the neighbour of
 * the row that was clicked looks like a typo in a settings file, not like a dialog
 * bug.  A sort that arrived in a later template edit, a row removed by something
 * outside this dialog, a store that changed while the box was open: all of them show
 * up as a row whose text is not the text that went in.
 *
 * The comparison is exact and untrimmed, which is the difference between this and
 * pmdlg.cpp.  PM parses its rows -- trims trailing spaces and asterisks, then looks
 * the name up -- so a provider genuinely named "staging *" is indistinguishable from
 * the marker, and the lookup can answer for a different provider than the row.
 * Comparing whole strings cannot make that mistake: "staging *" and "staging * *" are
 * different strings, which is what they are as names.  What it cannot tell apart is
 * two providers with the same name -- and no reading of the display could, that being
 * a store the application let collide rather than a front losing track. */
static int providerIndexForRow( HWND dlg, int row )
{
    char shown[ 96 ], expected[ 96 ];
    const HWND list = GetDlgItem( dlg, IDC_PROV_LIST );

    if( list == 0 || row < 0 || row >= pmProvCount() )
        return -1;
    providerRowText( list, row, shown, (int) sizeof( shown ) );
    providerRowFor( row, expected, (int) sizeof( expected ) );
    if( strcmp( shown, expected ) == 0 )
        return row;
    winuiLog( "dialog: providers row %d says [%s], this front paints [%s] there:"
              " the list and the store disagree, refusing to act on the row\n",
              row, shown, expected );
    return -1;
}

/* The models of the provider being edited, with the chosen one highlighted and marked
 * as already applied -- the mark is what keeps the selection-change handler from
 * picking it back, which is the same job gProvModelRow does in pmdlg.cpp. */
static void providersFillModels( HWND dlg, const char *chosen )
{
    const HWND list = GetDlgItem( dlg, IDC_PROV_MODELS );
    WCHAR wide[ 160 ];
    char row[ 140 ];
    const int count = pmProvModelCount( gProvEditing );
    int m;

    gProvModelRow = -1;
    if( list == 0 )
        return;

    SendMessage( list, LB_RESETCONTENT, 0, 0 );
    for( m = 0; m < count; ++m )
        {
        winuiTextToWide( pmProvModelName( gProvEditing, m ), wide,
                         (int) ( sizeof( wide ) / sizeof( wide[ 0 ] ) ) );
        SendMessageW( list, LB_ADDSTRING, 0, (LPARAM) wide );
        }

    if( chosen != 0 && chosen[ 0 ] != '\0' )
        {
        for( m = 0; m < count; ++m )
            {
            providerRowText( list, m, row, (int) sizeof( row ) );
            if( strcmp( row, chosen ) == 0 )
                {
                SendMessage( list, LB_SETCURSEL, (WPARAM) m, 0 );
                gProvModelRow = m;
                break;
                }
            }
        }

    winuiLog( "dialog: providers models, %d row(s), chosen [%s], selected row %d\n",
              count, chosen != 0 ? chosen : "", gProvModelRow );
}

/* store -> fields, checkbox and model list */
static void providersFillFields( HWND dlg )
{
    PmProvider p;

    pmProvGet( gProvEditing, &p );
    setControlText( dlg, IDC_PROV_NAME, p.name );
    setControlText( dlg, IDC_PROV_URL, p.baseUrl );
    setControlText( dlg, IDC_PROV_KEY, p.apiKey );
    setControlText( dlg, IDC_PROV_MODEL, p.model );
    setControlText( dlg, IDC_PROV_TEMP, p.temperature );
    CheckDlgButton( dlg, IDC_PROV_RESEND,
                    p.resendThinking ? BST_CHECKED : BST_UNCHECKED );
    providersFillModels( dlg, p.model );
}

/* store -> the providers list, with the edited one selected and in view */
static void providersFillList( HWND dlg )
{
    const HWND list = GetDlgItem( dlg, IDC_PROV_LIST );
    WCHAR wide[ 160 ];
    char row[ 128 ];
    const int count = pmProvCount();
    const int active = pmProvActive();
    int i;

    if( list == 0 )
        return;

    SendMessage( list, LB_RESETCONTENT, 0, 0 );
    for( i = 0; i < count; ++i )
        {
        providerRowFor( i, row, (int) sizeof( row ) );
        winuiTextToWide( row, wide, (int) ( sizeof( wide ) / sizeof( wide[ 0 ] ) ) );
        SendMessageW( list, LB_ADDSTRING, 0, (LPARAM) wide );
        }

    gProvRow = (gProvEditing >= 0 && gProvEditing < count) ? gProvEditing : -1;
    if( gProvRow >= 0 )
        {
        SendMessage( list, LB_SETCURSEL, (WPARAM) gProvRow, 0 );
        SendMessage( list, LB_SETTOPINDEX, (WPARAM) gProvRow, 0 );
        }
    winuiLog( "dialog: providers list, %d provider(s), active %d, editing %d\n",
              count, active, gProvEditing );
}

/* fields, checkbox -> store, in memory.  pmProvSave() is what writes the settings
 * file, and this is called before the store changes shape (New, Make active) exactly
 * as the tvision path commits before it switches, so that an edit in progress is not
 * silently attributed to the provider that was edited before it. */
static void providersCommit( HWND dlg )
{
    PmProvider p;

    memset( &p, 0, sizeof( p ) );
    getControlText( dlg, IDC_PROV_NAME, p.name, (int) sizeof( p.name ) );
    getControlText( dlg, IDC_PROV_URL, p.baseUrl, (int) sizeof( p.baseUrl ) );
    getControlText( dlg, IDC_PROV_KEY, p.apiKey, (int) sizeof( p.apiKey ) );
    getControlText( dlg, IDC_PROV_MODEL, p.model, (int) sizeof( p.model ) );
    getControlText( dlg, IDC_PROV_TEMP, p.temperature, (int) sizeof( p.temperature ) );
    p.resendThinking = IsDlgButtonChecked( dlg, IDC_PROV_RESEND ) == BST_CHECKED
                           ? 1 : 0;
    pmProvSet( gProvEditing, &p );
}

static BOOL CALLBACK providersProc( HWND hDlg, UINT msg, WPARAM wParam,
                                    LPARAM lParam )
{
    (void) lParam;

    switch( msg )
        {
    case WM_INITDIALOG:
        gProvEditing = pmProvActive();
        if( gProvEditing < 0 || gProvEditing >= pmProvCount() )
            gProvEditing = 0;   /* an empty or out of range active index is not a
                                 * provider to edit; the first one always is */
        gProvRow = -1;
        gProvModelRow = -1;
        providersFillList( hDlg );
        providersFillFields( hDlg );
        /* The store's ceilings, put on the controls.  See the paragraph at the top of
         * this section for why the number belongs on the edit and not on the way out. */
        limitField( hDlg, IDC_PROV_NAME, 63, "providers", "name" );
        limitField( hDlg, IDC_PROV_URL, 127, "providers", "url" );
        limitField( hDlg, IDC_PROV_KEY, 63, "providers", "key" );
        limitField( hDlg, IDC_PROV_MODEL, 127, "providers", "model" );
        limitField( hDlg, IDC_PROV_TEMP, 15, "providers", "temp" );
        gDlgShown = 1;      // on the screen: the wrapper answers this, not EndDialog
        return TRUE;

    case WM_COMMAND:
        switch( LOWORD( wParam ) )
            {
        case IDC_PROV_LIST:
            if( HIWORD( wParam ) == LBN_SELCHANGE )
                {
                const HWND list = GetDlgItem( hDlg, IDC_PROV_LIST );
                const int sel = (int) SendMessage( list, LB_GETCURSEL, 0, 0 );

                /* A row that has not moved moves nothing, which is what makes it safe
                 * to answer every selection change: the dialog manager sends this for
                 * the click that lands on the row already under the mouse too. */
                if( sel == LB_ERR || sel < 0 || sel == gProvRow )
                    return TRUE;
                const int i = providerIndexForRow( hDlg, sel );
                if( i < 0 )
                    return TRUE;    /* already logged, and already refused */
                providersCommit( hDlg );       // commit, then switch, field edits
                gProvEditing = i;             // and all -- pmdlg.cpp's order
                gProvRow = sel;
                providersFillFields( hDlg );
                {
                char text[ 128 ];
                sprintf( text, "Editing %s", pmProvName( i ) );
                providersStatus( hDlg, text );
                }
                return TRUE;
                }
            return FALSE;

        case IDC_PROV_MODELS:
            if( HIWORD( wParam ) == LBN_SELCHANGE )
                {
                const HWND list = GetDlgItem( hDlg, IDC_PROV_MODELS );
                const int sel = (int) SendMessage( list, LB_GETCURSEL, 0, 0 );
                char model[ 140 ];

                if( sel == LB_ERR || sel < 0 || sel == gProvModelRow )
                    return TRUE;
                providerRowText( list, sel, model, (int) sizeof( model ) );
                if( model[ 0 ] == '\0' )
                    return TRUE;
                /* Picking a model saves: it is the act a person means when they click
                 * one, and the tvision dialog and pmdlg.cpp both treat it that way. */
                gProvModelRow = sel;
                pmProvPickModel( gProvEditing, model );
                setControlText( hDlg, IDC_PROV_MODEL, model );
                {
                char text[ 176 ];
                sprintf( text, "Model: %s", model );
                providersStatus( hDlg, text );
                }
                return TRUE;
                }
            return FALSE;

        case IDC_PROV_NEW:
            {
            providersCommit( hDlg );
            const int i = pmProvAdd();
            if( i >= 0 )
                {
                gProvEditing = i;
                providersFillList( hDlg );
                providersFillFields( hDlg );
                providersStatus( hDlg, "Created: set its URL and key." );
                }
            return TRUE;
            }

        case IDC_PROV_DELETE:
            if( !pmProvDelete( gProvEditing ) )
                {
                /* The store's own refusal, said in its words: the last provider is
                 * not deletable, and a dialog that vanished the last one would leave
                 * the application with no provider to ask. */
                providersStatus( hDlg, "Cannot delete the only provider." );
                return TRUE;
                }
            gProvEditing = pmProvActive();
            providersFillList( hDlg );
            providersFillFields( hDlg );
            providersStatus( hDlg, "Provider deleted." );
            return TRUE;

        case IDC_PROV_ACTIVE:
            providersCommit( hDlg );
            pmProvSetActive( gProvEditing );
            providersFillList( hDlg );
            {
            char text[ 160 ];
            sprintf( text, "Active provider: %s", pmProvName( gProvEditing ) );
            providersStatus( hDlg, text );
            }
            return TRUE;

        case IDC_PROV_REFRESH:
            {
            char url[ 140 ], key[ 80 ], model[ 140 ], err[ 200 ];
            int n;

            /* The url and key as they stand in the controls, uncommitted edits
             * included -- pmdlg.cpp reads them the same way, for the reason at the top
             * of this section. */
            getControlText( hDlg, IDC_PROV_URL, url, (int) sizeof( url ) );
            getControlText( hDlg, IDC_PROV_KEY, key, (int) sizeof( key ) );
            getControlText( hDlg, IDC_PROV_MODEL, model, (int) sizeof( model ) );
            n = pmProvRefresh( gProvEditing, url, key, model, err,
                               (int) sizeof( err ) );
            if( n < 0 )
                {
                providersStatus( hDlg, err );
                return TRUE;
                }
            {
            PmProvider p;
            char text[ 40 ];

            pmProvGet( gProvEditing, &p );
            setControlText( hDlg, IDC_PROV_MODEL, p.model );
            providersFillModels( hDlg, p.model );
            sprintf( text, "%d model(s) loaded.", n );
            providersStatus( hDlg, text );
            }
            return TRUE;
            }

        case IDOK:
            providersCommit( hDlg );
            pmProvSave();
            winuiLog( "dialog: providers accepted, %d provider(s), last edited %d\n",
                      pmProvCount(), gProvEditing );
            EndDialog( hDlg, IDOK );
            return TRUE;

        case IDCANCEL:
            /* The fields go back the way they came, as they do on both other fronts:
             * everything that persisted already did so through a verb, and a verb
             * pressed is not cancelled by refusing the rest. */
            winuiLog( "dialog: providers closing, field edits dropped\n" );
            EndDialog( hDlg, IDCANCEL );
            return TRUE;
            }
        return FALSE;

    case WM_CLOSE:
        EndDialog( hDlg, IDCANCEL );
        return TRUE;
        }
    return FALSE;
}

static int winProvidersDialog( void )
{
    /* A config with no providers is not a dialog, on this front or the PM one: 0 lets
     * the application's tvision path answer, which is what the kit's nulls have always
     * meant. */
    if( pmProvCount() == 0 )
        {
        winuiLog( "dialog: providers declined, no providers\n" );
        return 0;
        }

    if( winuiFrameWindow() == 0 )
        {
        winuiLog( "dialog: providers refused, no frame\n" );
        return 0;
        }

    gDlgShown = 0;
    winuiLog( "dialog: providers opening\n" );
    const int answer = DialogBoxParamW( GetModuleHandle( 0 ),
                                        MAKEINTRESOURCEW( DLG_PROVIDERS ),
                                        winuiFrameWindow(),
                                        (DLGPROC) providersProc, 0 );
    winuiLog( "dialog: providers closed, answer %d\n", answer );

    /* The verbs already saved what they saved; OK saved the fields.  Nothing is left
     * to hand back, which is why this kit entry, unlike switch model, has no out
     * parameter to fill. */
    return gDlgShown;
}

/* ------------------------------------------------------------ sessions ---- */

/* The conversations this run holds: a list of titles, one field that is the title
 * New and Rename take, and four verbs.  It is pmdlg.cpp's 907 and the tvision
 * SessionsDialog over the same nine functions of pmdialogs.h, because which
 * conversation is live, whether a reply is in flight, and what sixteen of anything
 * means are application knowledge rather than the front's.
 *
 * A row names its session by the number its text opens with -- what the other two
 * fronts read, and why they read it is in sessionLabel_(): a list box sorts, so a
 * row's position is not the store's index while the ordinal is.  This template does
 * not sort, so here the two answers happen to agree, and the ordinal is still the
 * one used: a front that relied on positions would be relying on a line of a .rc
 * file, whereas the number is written into the label by the same call that wrote the
 * title beside it.  The undo list argues the case at length; this is that argument
 * applied to a second dialog rather than a copy of its paragraph.
 *
 * What an ordinal cannot survive is a store changed by something outside this box,
 * because the rows are rebuilt only after a verb: a session removed elsewhere leaves
 * rows whose numbers describe a store that no longer exists, and the next click
 * reads one of those numbers.  Neither PM nor tvision notices unless the number has
 * fallen outside the list, and this front matches them.  Inventing a fourth opinion
 * would mean this dialog refusing things the PM one accepts, and a person who uses
 * both would meet two grammars in one product; the cost of the shared behaviour is
 * measured instead (ATUI_SESS_CUT), so that what it can do is a recorded answer and
 * not a paragraph saying it is fine.
 *
 * Switch is the default button, which is a decision rather than a layout: a double
 * click on a row visits it, and the row that is already current answers pmSessOK and
 * closes, that being the application's own no-op.  The other three verbs keep the box
 * open, because the box is the only place the list exists -- after New the user
 * should watch the row appear rather than be handed back a desktop.  A refused Switch
 * also stays open, which is pmdlg.cpp's call and worth stating: closing there would
 * report success through the kit's return value while the application is still looking
 * at the old conversation, and the reason would have been clipped by the status static
 * on its way past.
 *
 * The status line says pmdlg.cpp's words for these facts, including "Pick a row
 * first." where the tvision dialog says "Pick a session first." and
 * "Pick a session to switch to."; PM compressed those to one sentence and this front
 * follows PM, the way it has followed it for every other box.  The header says
 * "Current: 3" for the same reason, though tvision names the session there instead. */

/* The title field's ceiling.  Not the store's: SessionStore holds a std::string and
 * refuses only a blank, so it has no number to lend.  tvision's TInputLine is 80
 * characters, and that is the width a title has always had in this product, so a
 * native box that accepted five hundred bytes would be a way to get a settings file
 * the console front could not have written.  The number a control arrived with is
 * logged beside it, because "80" is a choice and "30000" is a fact about the machine. */
static const int kSessTitleMax = 80;

static void sessionsStatusText( HWND dlg, const char *line )
{
    setControlText( dlg, IDC_SESS_STATUS, line );
    winuiLog( "dialog: sessions status [%s]\n", line );
}

/* What a verb's answer means, in the words the PM box uses.  pmSessOK falls through
 * to the caller's "it worked" sentence, exactly as pmdlg.cpp's sessSay_ does, which
 * also means an unexpected code arrives as that sentence -- a dialog that invented a
 * fifth refusal word would be saying something no other front says. */
static void sessionsStatus( HWND dlg, int code, const char *didIt )
{
    const char *why;

    switch( code )
        {
    case pmSessBusy:    why = "Finish the current reply first.";      break;
    case pmSessNoRow:   why = "Pick a row first.";                    break;
    case pmSessNoTitle: why = "Write a title first.";                 break;
    case pmSessFull:    why = "Sixteen sessions is what this keeps."; break;
    default:            why = didIt;                                  break;
        }
    sessionsStatusText( dlg, why );
}

/* Rebuilds the rows and the header.  The list keeps no selection across this, which
 * is what the other two fronts do as well -- the rows come from the store, so the
 * old selection is a position in a list that no longer exists -- and it is why the
 * verbs say what they did in the status line rather than leaving the user to find
 * the row that moved. */
static void sessionsFill( HWND dlg )
{
    const HWND list = GetDlgItem( dlg, IDC_SESS_LIST );
    const int count = pmSessionsCount();
    WCHAR row[ 256 ];
    char header[ 256 ];
    HDC dc;
    HFONT font, previous;
    int i, widest;

    if( list == 0 )
        return;

    SendMessage( list, LB_RESETCONTENT, 0, 0 );
    for( i = 0; i < count; ++i )
        {
        /* Converted as it goes, because pmSessionsLabel() reuses one static string:
         * by the time the next call returns, the previous row's text is gone. */
        winuiTextToWide( pmSessionsLabel( i ), row,
                         (int) ( sizeof( row ) / sizeof( row[ 0 ] ) ) );
        SendMessageW( list, LB_ADDSTRING, 0, (LPARAM) row );
        }

    /* A session's title is the first line of its first message, so a row can be
     * longer than the dialog.  Measured in the list's own font and handed to the
     * control as the undo list does, so that the bar's size is the text's size
     * rather than a guess: GetDC because this runs at init and after a verb, not
     * in response to a paint.
     *
     * The two numbers this ends up logging are the only ones in the front that come
     * from the machine rather than from the code, and the pair of runs measuring them
     * is worth having: the same template at 286 dialog units gives a 425 px client
     * under wine and a 501 px one on the Windows 10 target, with the widest seeded row
     * 157 px and 193 px respectively.  Neither machine is wrong -- dialog units scale
     * with the system's idea of the font, and the two disagree about what MS Sans
     * Serif is -- which is exactly why the log carries the pair and no comment
     * pretends to know the width.  What is the same on both is the thing the layout
     * depends on: the widest row is 37% of the client on one and 38% on the other,
     * and a vertical scroll bar costs 17 px on both. */
    widest = 0;
    dc = GetDC( list );
    font = (HFONT) SendMessage( list, WM_GETFONT, 0, 0 );
    previous = font != 0 ? (HFONT) SelectObject( dc, font ) : 0;
    for( i = 0; i < count; ++i )
        {
        if( SendMessageW( list, LB_GETTEXT, (WPARAM) i, (LPARAM) row ) != LB_ERR )
            {
            SIZE extent;

            if( GetTextExtentPoint32W( dc, row, (int) wcslen( row ), &extent )
                && extent.cx > widest )
                widest = extent.cx;
            }
        }
    if( previous != 0 )
        SelectObject( dc, previous );
    ReleaseDC( list, dc );
    SendMessage( list, LB_SETHORIZONTALEXTENT, (WPARAM) ( widest + 8 ), 0 );

    sprintf( header, "Each session is its own conversation. Current: %d",
             pmSessionsActive() + 1 );
    setControlText( dlg, IDC_SESS_HEADER, header );

    {
    RECT work;

    GetClientRect( list, &work );
    winuiLog( "dialog: sessions list, %d session(s), active %d, header [%s],"
              " widest %d px in %d px of list\n",
              count, pmSessionsActive(), header, widest,
              (int) ( work.right - work.left ) );
    }
}

/* Which session the selected row means, by the number its text opens with, so the
 * answer does not depend on whether anything sorted the list.  -1 covers everything
 * the box cannot act on -- nothing selected, a row that does not start with a digit,
 * and a number the store no longer holds -- which is how pmdlg.cpp and the tvision
 * dialog both fold them; the log keeps the third apart, because that one is the
 * interesting case rather than a missed click. */
static int sessionsWhich( HWND dlg )
{
    const HWND list = GetDlgItem( dlg, IDC_SESS_LIST );
    WCHAR wide[ 256 ];
    char shown[ 200 ], digits[ 12 ];
    const int count = pmSessionsCount();
    int sel, i = 0, which;

    if( list == 0 )
        return -1;
    sel = (int) SendMessage( list, LB_GETCURSEL, 0, 0 );
    if( sel == LB_ERR || sel < 0 )
        return -1;
    if( SendMessageW( list, LB_GETTEXT, (WPARAM) sel, (LPARAM) wide ) == LB_ERR )
        return -1;
    winuiWideToText( wide, shown, (int) sizeof( shown ) );

    while( shown[ i ] != '\0' && shown[ i ] >= '0' && shown[ i ] <= '9' )
        ++i;
    if( i == 0 )
        {
        winuiLog( "dialog: sessions row %d [%s] opens with no ordinal\n",
                  sel, shown );
        return -1;
        }
    /* The digits go in a buffer of their own -- twelve of them, which is more than
     * atol() can usefully read out of a row and less than nothing would guard.  The
     * row's whole text stays in `shown`, because the log of this dialog is the place
     * where "the row said 3." and "the store index is 2" have to be readable apart:
     * they are one-based and zero-based versions of one fact, and the case where they
     * disagree with reality (a store changed from outside) is legible in no other
     * line. */
    if( i >= (int) sizeof( digits ) )
        i = (int) sizeof( digits ) - 1;
    memcpy( digits, shown, (size_t) i );
    digits[ i ] = '\0';
    which = (int) atol( digits ) - 1;
    if( which < 0 || which >= count )
        {
        winuiLog( "dialog: sessions row %d [%s] names session %d and the store holds"
                  " %d: treating it as no row\n", sel, shown, which + 1, count );
        return -1;
        }
    winuiLog( "dialog: sessions row %d [%s] means store index %d\n",
              sel, shown, which );
    return which;
}

/* The title field, copied out at the field's own width.
 *
 * The buffer *is* the ceiling, and deliberately so.  EM_LIMITTEXT bounds typing and
 * pasting, and measured on this front's other form it does not bound SetWindowText --
 * 140 characters went into a control limited to 127 -- so the copy is what the store
 * actually relies on.  A first version used a roomy 160-byte buffer here, and the run
 * named for it (ATUI_TYPE=fill:120) showed the store holding all 120 x's: the ceiling
 * had been written into the template and the log and then quietly undone by the local
 * variable that read the field.  So the copy is kSessTitleMax+1 wide, which is what
 * tvision's input line could have produced and what the settings file has always
 * held, and getControlText() says out loud how much it dropped. */
static void sessionsTitle( HWND dlg, char *out, int maxBytes )
{
    out[ 0 ] = '\0';
    getControlText( dlg, IDC_SESS_TITLE, out, maxBytes );
}

static void sessionsDoNew( HWND dlg )
{
    char title[ kSessTitleMax + 1 ];

    sessionsTitle( dlg, title, (int) sizeof( title ) );
    sessionsStatus( dlg, pmSessionsNew( title ), "New session, and you are in it." );
    sessionsFill( dlg );
}

static void sessionsDoRename( HWND dlg )
{
    char title[ kSessTitleMax + 1 ];
    const int which = sessionsWhich( dlg );

    if( which < 0 )
        {
        sessionsStatus( dlg, pmSessNoRow, "" );
        return;
        }
    sessionsTitle( dlg, title, (int) sizeof( title ) );
    sessionsStatus( dlg, pmSessionsRename( which, title ), "Renamed." );
    sessionsFill( dlg );
}

static void sessionsDoDelete( HWND dlg )
{
    const int which = sessionsWhich( dlg );

    if( which < 0 )
        {
        sessionsStatus( dlg, pmSessNoRow, "" );
        return;
        }
    /* The store is never empty: deleting the last conversation leaves a fresh one in
     * its seat, which is the application's rule rather than this box's, and the
     * refill is what shows it. */
    sessionsStatus( dlg, pmSessionsDelete( which ), "Deleted." );
    sessionsFill( dlg );
}

static BOOL CALLBACK sessionsProc( HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam )
{
    (void) lParam;

    switch( msg )
        {
    case WM_INITDIALOG:
        sessionsFill( hDlg );
        limitField( hDlg, IDC_SESS_TITLE, kSessTitleMax, "sessions", "title" );
        sessionsStatusText( hDlg, "New starts a conversation and moves you into it." );
        gDlgShown = 1;      // on the screen: the wrapper answers this, not EndDialog
        return TRUE;

    case WM_COMMAND:
        switch( LOWORD( wParam ) )
            {
        case IDC_SESS_NEW:
            sessionsDoNew( hDlg );
            return TRUE;

        case IDC_SESS_RENAME:
            sessionsDoRename( hDlg );
            return TRUE;

        case IDC_SESS_DELETE:
            sessionsDoDelete( hDlg );
            return TRUE;

        case IDOK:      // Switch
            {
            const int which = sessionsWhich( hDlg );

            if( which < 0 )
                {
                sessionsStatus( hDlg, pmSessNoRow, "" );
                return TRUE;
                }
            const int code = pmSessionsSwitch( which );

            if( code != pmSessOK )
                {
                /* Stay open: nothing moved, and the reason is the whole answer. */
                sessionsStatus( hDlg, code, "" );
                return TRUE;
                }
            winuiLog( "dialog: sessions switched to %d\n", which );
            EndDialog( hDlg, IDOK );
            return TRUE;
            }

        case IDCANCEL:
            winuiLog( "dialog: sessions closing\n" );
            EndDialog( hDlg, IDCANCEL );
            return TRUE;
            }
        return FALSE;

    case WM_CLOSE:
        EndDialog( hDlg, IDCANCEL );
        return TRUE;
        }
    return FALSE;
}

static int winSessionsDialog( void )
{
    /* No "declined" path, unlike the providers box: the session store always holds at
     * least one conversation, so there is always something to list. */
    if( winuiFrameWindow() == 0 )
        {
        winuiLog( "dialog: sessions refused, no frame\n" );
        return 0;
        }

    gDlgShown = 0;
    winuiLog( "dialog: sessions opening\n" );
    const int answer = DialogBoxParamW( GetModuleHandle( 0 ),
                                        MAKEINTRESOURCEW( DLG_SESSIONS ),
                                        winuiFrameWindow(),
                                        (DLGPROC) sessionsProc, 0 );
    winuiLog( "dialog: sessions closed, answer %d\n", answer );

    /* Switch is the only verb that ends the box, and a refusal to switch does not:
     * the answer Windows returns says which, and the store says whether anything
     * moved, which is why the harness prints both. */
    return gDlgShown;
}

/* ------------------------------------------------------------ the kit ----- */

/* Null everywhere this front has not written a dialog: a caller tests the field,
 * so the kit grows one dialog per commit without any application change. */
static const PmDialogs kPmDialogs =
    {
    &winAboutDialog,        // about
    &winThemeDialog,        // theme
    &winSwitchModelDialog,  // switchModel
    &winSettingsDialog,     // settings
    &winPromptsDialog,      // prompts
    &winProvidersDialog,    // providers
    &winUndoDialog,         // undo
    &winSessionsDialog,     // sessions
    /* The band in hardwwin.cpp: the kit's one sentence along the floor of the
     * window, which is what app.cpp's pushNativeStatus_ pushes when the front is
     * windowed.  hardwspm.cpp's pmStatusKit is the same offer in PM's spelling. */
    &winuiStatusKit,         // status
    /* The keyboard's traffic light, hardwspm.cpp's pmKeysToPageKit again in
     * Windows' spelling: with the entry field holding the keys, a tvision modal
     * drawn over the grid would starve, because this front answers keys for the
     * window that has the focus.  Null until the field exists, which is the
     * same rule the status band above is under. */
    &winuiKeysToPageKit,     // keysToPage

    /* The rows under the Sessions divider.  Unlike the last increment, this one
     * is not a null with a reason: hardwwin.cpp now builds a real menu bar, so
     * the menu does hold a copy of every conversation title and can drift from
     * the store exactly like PM's toolkit menu can -- which is what this seam is
     * for.  The builder is in hardwwin.cpp, by the menu it keeps in step, for
     * the same reason the band and the traffic light above are. */
    &winuiSessionsMenuChangedKit   // sessionsMenuChanged
    };

void pmDialogsInstall( void )
{
    gPmDialogs = &kPmDialogs;
}

#endif  // ATUI_WINUI
