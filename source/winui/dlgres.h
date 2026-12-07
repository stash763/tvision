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

/* Settings: the whole form, values and ranges from pmSettingsSnapshot().
   A label has a number too, because RC gives every control one -- and the
   notes are set at run time from the ranges, which is why they are named. */
#define DLG_SETTINGS              1430
#define IDC_SET_PROMPT            1431
#define IDC_SET_NOTE_PROMPT       1432
#define IDC_SET_WHEEL             1433
#define IDC_SET_NOTE_WHEEL        1434
#define IDC_SET_REQUEST           1435
#define IDC_SET_NOTE_REQUEST      1436
#define IDC_SET_MODE_ASK          1437
#define IDC_SET_MODE_EXACT        1438
#define IDC_SET_MODE_AGENT        1439
#define IDC_SET_JUDGE_MODEL       1440
#define IDC_SET_JUDGE_SEC         1441
#define IDC_SET_NOTE_JUDGE        1442
#define IDC_SET_CMD_TIMEOUT       1443
#define IDC_SET_NOTE_CMD          1444

/* Undo: the journal list and its two verbs.  The header and status lines are
   set at run time from the application, so they need numbers; the labels that
   never change do not. */
#define DLG_UNDO                  1450
#define IDC_UNDO_HEADER           1451
#define IDC_UNDO_LIST             1452
#define IDC_UNDO_RESTORE          1453
#define IDC_UNDO_DISCARD          1454
#define IDC_UNDO_STATUS           1455

/* Prompts: the instruction file's user-facing parts.  The path, the line
   count and the three preview rows are set at run time from the file, which
   is the whole point of the Reload button, so they need numbers. */
#define DLG_PROMPTS               1460
#define IDC_PROMPT_BRIEF          1461
#define IDC_PROMPT_PATH           1462
#define IDC_PROMPT_COUNT          1463
#define IDC_PROMPT_PREV1          1464
#define IDC_PROMPT_PREV2          1465
#define IDC_PROMPT_PREV3          1466
#define IDC_PROMPT_EDIT           1467
#define IDC_PROMPT_RELOAD         1468
#define IDC_PROMPT_STATUS         1469

/* Providers: the store's editor -- the list, the five fields, the model
   list, and the three verbs that persist on the spot.  Everything the
   dialog can change is addressed through these.  A provider's row IS the
   store's index, checked against the row's text rather than parsed out of
   it (see providerIndexForRow in dialogs.cpp); a model row's text is the
   value itself, because the store keys models by name. */
#define DLG_PROVIDERS             1470
#define IDC_PROV_LIST             1472
#define IDC_PROV_NEW              1473
#define IDC_PROV_DELETE           1474
#define IDC_PROV_ACTIVE           1475
#define IDC_PROV_NAME             1476
#define IDC_PROV_URL              1477
#define IDC_PROV_KEY              1478
#define IDC_PROV_MODEL            1479
#define IDC_PROV_TEMP             1480
#define IDC_PROV_RESEND           1481
#define IDC_PROV_MODELS           1482
#define IDC_PROV_REFRESH          1483
#define IDC_PROV_STATUS           1484

/* Sessions: the conversations this run holds.  The list and the title field are
   what the verbs read; the header, every row and the status line are written at
   run time from the application, so all three need numbers.  Switch is IDOK --
   not a number of this front's, because the template's default button and
   Escape-to-Cancel are Windows' own behaviour and renumbering them would take
   both away. */
#define DLG_SESSIONS              1490
#define IDC_SESS_HEADER           1491
#define IDC_SESS_STATUS           1492
#define IDC_SESS_LIST             1493
#define IDC_SESS_TITLE            1494
#define IDC_SESS_NEW              1495
#define IDC_SESS_RENAME           1496
#define IDC_SESS_DELETE           1497

#endif  /* ATUI_WINUI_DLGRES_H */
