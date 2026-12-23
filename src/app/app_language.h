#pragma once

class QCoreApplication;

// The application UI is written in Chinese, but Qt's built-in dialogs and
// standard button boxes query QPlatformTheme for their button labels. Install
// a small offline translator once, before any widget or dialog is created, so
// those standard buttons use the same Chinese wording as the custom buttons.
void installChineseStandardButtons(QCoreApplication *app);
