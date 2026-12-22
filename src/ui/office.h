#pragma once
#include <QAction>
#include <QActionGroup>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QFont>
#include <QHash>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QMenu>
#include <QMenuBar>
#include <QPageLayout>
#include <QPair>
#include <QPrinter>
#include <QStringList>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QToolBar>
#include <QToolButton>
#include <QWidget>
#include <functional>
#include <memory>

class QPushButton;
class WritingPage;
class Formatting;
class QVBoxLayout;
class QTextDocument;
struct ExternalMarkdownExportStyle;

// Apply the persisted interface style (empty key = the system
// style recorded in systemStyleName()). UI-layer behavior:
// defined in office.cpp so core never depends on QApplication
// or QStyleFactory.
void applyInterfaceStyle(const QString &key);

QString &systemStyleName();

// Width in QTextDocument logical units available for page content
// when printing through QTextDocument::print() on an unpaginated
// document (the editor's live/clone document always has an invalid
// page height, so Qt takes that path). Converts the printer's
// printable paint rect at the printer resolution to 96-DPI document
// units and removes the 2 cm left/right document margins that
// QTextDocument::print() itself applies around the root frame.
// Taking the page layout and resolution separately lets print
// preview use the actual previewPrinter's current layout.
double printableContentWidthDocUnits(const QPageLayout &pageLayout,
                                     int resolution);
double printableContentWidthDocUnits(const QPrinter &printer);


class ElidedLineEdit : public QLineEdit {
public:
  using QLineEdit::QLineEdit;

protected:
  void paintEvent(QPaintEvent *event) override;
};

class FormatPainterButton : public QToolButton {
public:
  std::function<void()> singleClick;
  std::function<void()> doubleClick;
  bool ignoreNextRelease = false;
  explicit FormatPainterButton(QWidget *parent = nullptr);

protected:
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
};

class Office : public QWidget {
  WritingPage *page;
  Formatting *formatting;
  QMenuBar *menus = new QMenuBar;
  QToolBar *standard = new QToolBar("常用");
  QToolBar *formatBar = nullptr, *extraBar = nullptr, *tableBar = nullptr,
           *codeBar = nullptr, *inlineBar = nullptr, *zoomBar = nullptr;
  QHash<QToolBar *, QAction *> visibilityChecks;
  QComboBox *family = new QComboBox, *size = new QComboBox,
            *styles = new QComboBox;
  QLabel *status = new QLabel;
  QLineEdit *findText = new QLineEdit, *replacement = new QLineEdit;
  QCheckBox *matchCase = new QCheckBox("区分大小写");
  QPushButton *replaceButton = nullptr, *replaceAllButton = nullptr;
  QWidget *search = new QWidget;
  QTextCharFormat brush;
  QAction *painter = nullptr;
  // Menus and the search-related actions whose enabled state the
  // source-mode switch drives (see updateSourceModeActions).
  QMenu *fileMenu = nullptr, *editMenu = nullptr, *insertMenu = nullptr,
        *formatMenu = nullptr, *toolsMenu = nullptr, *tableMenu = nullptr;
  QMenu *exportMenu = nullptr;
  QAction *exportPdfAction = nullptr;
  QAction *printAction = nullptr, *printPreviewAction = nullptr,
          *pageSetupAction = nullptr;
  QAction *findAction = nullptr, *replaceAction = nullptr,
          *undoLimitAction = nullptr;
  QAction *saveAction = nullptr, *copyAction = nullptr;
  QAction *copyRichAction = nullptr, *copyPlainAction = nullptr;
  QAction *fontColorAction = nullptr, *highlightAction = nullptr;
  FormatPainterButton *standardPainter = nullptr;
  FormatPainterButton *formatPainter = nullptr;
  std::function<void()> resetPainter;
  // Enabled states captured on entering source mode, restored on
  // leaving it (undo/redo availability is signal-driven and must
  // not be reset to enabled unconditionally).
  bool sourceActionsTaken = false;
  QHash<QAction *, bool> savedActionEnabled;
  bool painterActive = false;
  bool painterLocked = false;
  bool painterApplying = false;
  std::function<void()> applyPainterSelection;
  QActionGroup *alignments = new QActionGroup(this);
  QPrinter printer{QPrinter::HighResolution};
  QFont defaultFont() const;
  static QIcon image(QString name, QIcon fallback = {});
  static QIcon colorIcon(bool highlight, const QColor &color);
  void setupColorButton(QAction *action, QMenu *formatMenuWidget,
                        bool highlight);
  void applyMenuBarStyle(const QColor &sampled = {});
  void matchMenuBarToToolbar();
  static void decorate(QAction *action, const QString &name);
  void fillFonts();
  void changeFont(bool changeSize);
  void paragraph();
  void openFile();
  void exportFile(QString type);
  // Build the cleaned output clone shared by export, print and
  // print preview (see prepareOutputDocument) and, when images
  // failed validation, ask whether output may continue without
  // them. verb names the output action in the prompt ("导出" /
  // "打印"). On success *out receives the clone and true is
  // returned; false means the user declined (or there is no
  // document), and the caller must not produce output.
  bool cleanedOutputDocument(std::unique_ptr<QTextDocument> *out,
                             const QString &verb);
  // Shared output preparation for export/print/print-preview: routes mounted
  // Markdown through the dedicated preview-resource export path, and keeps
  // the existing asset-validated clone for internal documents.
  bool preparedOutputDocument(std::unique_ptr<QTextDocument> *out,
                              const QString &verb,
                              const ExternalMarkdownExportStyle *exportStyle =
                                  nullptr);
  // Search acts on the currently visible editor, supplied by Editor
  // through the activeDocument/activeCursor/setActiveCursor callbacks
  // below. Office never decides which page is showing; without those
  // callbacks it falls back to the rich-text page it was built with.
  QTextDocument *searchDocument() const;
  QTextCursor searchCursor() const;
  void setSearchCursor(const QTextCursor &cursor);
  void buildSearch();
  void buildFileAndEditMenus(QMenu *file, QMenu *edit, QMenu *insert, QMenu *fmt,
                             QToolBar *format, QVBoxLayout *layout,
                             QHash<QString, QAction *> &commands);
  void buildFormatAndInsertMenus(QHash<QString, QAction *> &commands,
                                 QMenu *fmt, QMenu *insert, QMenu *table,
                                 QMenu *tools, QToolBar *format,
                                 QToolBar *extra, QToolBar *tables,
                                 QToolBar *code, std::function<void(int)> heading);
  void buildViewAndStatus(QVBoxLayout *layout, QMenu *view, QMenu *help,
                          QToolBar *format, QToolBar *extra, QToolBar *zoom,
                          QToolButton *mode);
public:
  // Source mode formally supports searching: the file, insert,
  // format, tools and table menus go away, but the edit menu and
  // the standard toolbar stay usable with only Find, Replace and
  // the undo-limit action enabled (per action, since those actions
  // are shared between the menu and the toolbar). The status line
  // and the search bar stay visible in both modes. Editor calls
  // this from its mode switch, which also covers programmatic
  // switches that never fire the mode button's toggled signal.
  // readOnlyPreview keeps Find and Copy available but disables
  // Replace/Replace All. externalSource keeps File -> Save available
  // for mounted documents edited in source mode.
  void updateSourceModeActions(bool on, bool readOnlyPreview = false,
                               bool externalSource = false);
  // Enable/disable the non-action controls (font/style combos and format
  // painters) for the current rich/source/preview mode.
  void updateModeControls(bool sourceEditable, bool richEditable);
  void sync();

public:
  std::function<void()> save, newEntry, resetLayout;
  std::function<void(int)> setMarginPreset;
  std::function<void()> editMarginPresets, openFontOptions, configureUndoLimit;
  std::function<void()> openPreviewFontOptions;
  std::function<void()> openSourceFontOptions;
  // Active script-font configuration for the visible editor (preview font
  // when a Markdown preview is shown, normal document font otherwise).
  std::function<std::pair<QStringList, QString>()> activeScriptFonts;
  std::function<void(bool)> setFitLargeImages;
  std::function<void()> copyRich, copyPlain, pasteRich, pastePlain;
  std::function<bool(const QString &)> chooseDataLocation;
  std::function<void(bool)> navigation, cursorBlink, blockCursor;
  // Mounted Markdown export hooks supplied by Editor.
  std::function<bool()> externalMarkdown;
  std::function<bool(QTextDocument *, QString *,
                     const ExternalMarkdownExportStyle *)>
      externalOutputDocument;
  // Currently visible editor, wired up by Editor. When unset the
  // search helpers above fall back to the rich-text page.
  std::function<QTextDocument *()> activeDocument;
  std::function<QTextCursor()> activeCursor;
  std::function<void(const QTextCursor &)> setActiveCursor;
  std::function<void()> focusActiveEditor;
  // True when the visible document is a read-only preview; guards replace
  // paths even if an action/button is invoked directly.
  std::function<bool()> activeReadOnly;
  QAction *navAction = nullptr;
  QMenuBar *menuWidget() const;
  void matchMenuBarStyle();
  QList<QToolBar *> toolbars() const;
  QList<QToolBar *> contextToolbars() const;
  void syncToolbarChecks();
  void setSearchText(const QString &text);
  QString searchText() const;
  void setReplacementText(const QString &text);
  void setMatchCase(bool on);
  QString statusText() const;
  // Transient status-line notice (replaced by the next sync).
  void flashStatus(const QString &message);
  bool isSearchVisible() const;
  bool isStatusVisible() const;
  void runFind(bool backwards = false);
  void runReplace();
  void runReplaceAll();
  void showSearch();
  explicit Office(WritingPage *p, Formatting *f, QWidget *parent = nullptr);
  bool eventFilter(QObject *watched, QEvent *event) override;
  void build(QVBoxLayout *layout, QToolBar *format, QToolBar *extra,
             QToolBar *tables, QToolBar *code, QToolBar *inlineTools,
             QToolButton *mode, QToolBar *zoom,
             std::function<void(int)> heading);
};
