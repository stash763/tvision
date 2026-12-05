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

/* The driver's two offers: the frame to own a dialog, and the one log to say so
 * in.  See hardwwin.cpp, where both are defined. */
extern "C" HWND winuiFrameWindow( void );
extern "C" void winuiLog( const char *fmt, ... );
extern "C" void winuiTraceFrameMessages( int on );
extern "C" int  winuiTextToWide( const char *text, WCHAR *wide, int maxWide );
extern "C" int  winuiWideToText( const WCHAR *wide, char *text, int maxBytes );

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

static void setFieldText( HWND dlg, int id, const char *text )
{
    WCHAR wide[ 160 ];

    winuiTextToWide( text, wide, (int) ( sizeof( wide ) / sizeof( wide[ 0 ] ) ) );
    SetDlgItemTextW( dlg, id, wide );
}

static void getFieldText( HWND dlg, int id, char *out, int maxBytes )
{
    WCHAR wide[ 160 ];

    GetDlgItemTextW( dlg, id, wide, (int) ( sizeof( wide ) / sizeof( wide[ 0 ] ) ) );
    winuiWideToText( wide, out, maxBytes );
}

static long fieldLong( HWND dlg, int id, long keep )
{
    char text[ 32 ];
    int i = 0;

    getFieldText( dlg, id, text, sizeof( text ) );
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
        setFieldText( hDlg, IDC_SET_PROMPT, text );
        sprintf( text, "%d to %d", gSet.promptMin, gSet.promptMax );
        setFieldText( hDlg, IDC_SET_NOTE_PROMPT, text );

        sprintf( text, "%d", gSet.wheelLines );
        setFieldText( hDlg, IDC_SET_WHEEL, text );
        sprintf( text, "%d to %d", gSet.wheelMin, gSet.wheelMax );
        setFieldText( hDlg, IDC_SET_NOTE_WHEEL, text );

        sprintf( text, "%d", gSet.requestMinutes );
        setFieldText( hDlg, IDC_SET_REQUEST, text );
        sprintf( text, "%d to %d", gSet.requestMin, gSet.requestMax );
        setFieldText( hDlg, IDC_SET_NOTE_REQUEST, text );

        /* The model name is the one field the user can type arbitrary text into,
         * and the struct's own size is the limit that matters: it is what
         * pmSettingsApply() is going to copy into.  EM_LIMITTEXT caps the control at
         * the same length so the box cannot hold more than the seam can carry. */
        setFieldText( hDlg, IDC_SET_JUDGE_MODEL, gSet.judgeModel );
        SendDlgItemMessage( hDlg, IDC_SET_JUDGE_MODEL, EM_LIMITTEXT,
                            (WPARAM) ( sizeof( gSet.judgeModel ) - 1 ), 0 );

        sprintf( text, "%d", gSet.judgeSeconds );
        setFieldText( hDlg, IDC_SET_JUDGE_SEC, text );
        sprintf( text, "%d to %d", gSet.judgeMin, gSet.judgeMax );
        setFieldText( hDlg, IDC_SET_NOTE_JUDGE, text );

        sprintf( text, "%ld", gSet.commandTimeout );
        setFieldText( hDlg, IDC_SET_CMD_TIMEOUT, text );
        sprintf( text, "%ld to %ld, 0 = none", gSet.commandMin, gSet.commandMax );
        setFieldText( hDlg, IDC_SET_NOTE_CMD, text );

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
            getFieldText( hDlg, IDC_SET_JUDGE_MODEL, s.judgeModel,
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

/* ------------------------------------------------------------ the kit ----- */

/* Null everywhere this front has not written a dialog: a caller tests the field,
 * so the kit grows one dialog per commit without any application change. */
static const PmDialogs kPmDialogs =
    {
    &winAboutDialog,        // about
    &winThemeDialog,        // theme
    &winSwitchModelDialog,  // switchModel
    &winSettingsDialog,     // settings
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
