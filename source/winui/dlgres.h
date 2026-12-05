/* tvision/source/winui/dlgres.h -- the numbers a dialog's parts are known by.

   One header, included by both dialogs.rc and dialogs.cpp, because a control
   identifier that differs between the two is not a compile error: the dialog is
   built from the template's number and the code asks for its own, and the answer
   is a null handle at run time.  That is the whole reason this file exists.

   The range is this front's own -- 1400 up -- chosen to sit clear of Windows'
   standard ids (IDOK is 1, IDCANCEL 2) and of the 100s a typical application
   header carries, so that linking this driver into an image whose own resources
   use the customary numbers is not a collision waiting to happen.

   Included by the resource compiler too, which is a different preprocessor with
   a narrower vocabulary: plain #defines only in here, no includes, no C++. */

#ifndef ATUI_WINUI_DLGRES_H
#define ATUI_WINUI_DLGRES_H

/* Switch model: the provider list the application supplies. */
#define DLG_SWITCH_MODEL      1410
#define IDC_MODEL_LIST        1411
#define IDC_MODEL_HINT        1412

/* Theme: the either/or the application's palette follows. */
#define DLG_THEME             1420
#define IDC_THEME_HINT        1421
#define IDC_THEME_CLASSIC     1422
#define IDC_THEME_DARK        1423

#endif  /* ATUI_WINUI_DLGRES_H */
