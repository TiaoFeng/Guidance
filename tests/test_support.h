#pragma once
// Shared fixtures for the guidance_tests suites: synthetic temp
// directories / entry files, document accessors, and symlink helpers.
#include "assetrefs.h"
#include "diary_store.h"
#include "document.h"
#include "editor.h"
#include "entry_files.h"
#include "formatting.h"
#include "image_utils.h"
#include "json_io.h"
#include "markdown.h"
#include "monometrics.h"
#include "office.h"
#include "path_utils.h"
#include "preferences.h"
#include "size_limits.h"
#include "stale_lock.h"
#include "tree.h"
#include "undohistory.h"
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QMimeData>
#include <QTemporaryDir>
#include <utility>
#if defined(Q_OS_WIN)
#define NOMINMAX
#include <windows.h>
#endif

// Helpers (free functions; formerly SecurityTests members).
inline bool writeEntryFile(const QString &dir, const QString &name,
                    const QString &body, const QString &rich = {}) {
  if (!QDir(dir).mkpath("entries"))
    return false;
  const QJsonObject entry{
      {"title", QStringLiteral("t")}, {"body", body}, {"rich", rich}};
  QString error;
  return writeJson(QDir(QDir(dir).filePath("entries")).filePath(name),
                   entry, &error);
}
inline bool writeAssetFile(const QString &dir, const QString &name) {
  if (!QDir(dir).mkpath("assets"))
    return false;
  QFile file(QDir(QDir(dir).filePath("assets")).filePath(name));
  return file.open(QIODevice::WriteOnly) && file.write("x") > 0;
}
inline WritingPage *writingPageOf(Editor &editor) {
  return static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
}
inline QTextDocument *richDocumentOf(Editor &editor) {
  auto *view = writingPageOf(editor);
  return view ? view->document() : nullptr;
}
inline QTextDocument *sourceDocumentOf(Editor &editor) {
  auto *view = editor.findChild<QPlainTextEdit *>();
  return view ? view->document() : nullptr;
}
inline void setActivePosition(Editor &editor, int position) {
  QTextCursor cursor(editor.activeDocument());
  cursor.setPosition(position);
  editor.setActiveCursor(cursor);
}
inline QTextCharFormat charFormatAt(QTextDocument *doc, int position) {
  const auto block = doc->findBlock(position);
  if (!block.isValid())
    return {};
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    const auto frag = it.fragment();
    if (position >= frag.position() &&
        position < frag.position() + frag.length())
      return frag.charFormat();
  }
  auto last = block.begin();
  for (auto it = block.begin(); !it.atEnd(); ++it)
    last = it;
  return last.fragment().charFormat();
}
// QFile::link() on Windows may create a shortcut/hardlink instead
// of a symbolic link, so ask the OS directly for a true symlink.
// Returns false when the platform cannot create one (tests skip).
inline bool createSymlinkFile(const QString &target, const QString &linkPath,
                       bool directory = false) {
#if defined(Q_OS_WIN)
  const DWORD flags = directory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
  // SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE (0x2) lets
  // Developer Mode users create links without elevation; defined
  // locally so older SDK headers without the macro still build.
  // Fall back to the plain flags when that bit is rejected.
  constexpr DWORD kAllowUnprivilegedCreate = 0x2;
  const wchar_t *linkWide =
      reinterpret_cast<const wchar_t *>(linkPath.utf16());
  const wchar_t *targetWide =
      reinterpret_cast<const wchar_t *>(target.utf16());
  if (CreateSymbolicLinkW(linkWide, targetWide,
                          flags | kAllowUnprivilegedCreate) != 0)
    return true;
  return CreateSymbolicLinkW(linkWide, targetWide, flags) != 0;
#else
  Q_UNUSED(directory);
  return QFile::link(target, linkPath);
#endif
}

// CI and opt-in local runs require symlink coverage: a missing
// capability becomes a failure instead of a silent QSKIP.
inline bool requireSymlinkTests() {
  return qEnvironmentVariable("GUIDANCE_REQUIRE_SYMLINK_TESTS") == "1";
}

#define SYMLINK_STRICT_FAIL()                                              \
  do {                                                                     \
    if (requireSymlinkTests())                                             \
      QFAIL("strict mode requires symbolic links; run tests elevated or "  \
            "enable Developer Mode");                                      \
  } while (false)

#define CREATE_SYMLINK_OR_SKIP(target, linkPath, directory)                \
  do {                                                                     \
    if (createSymlinkFile((target), (linkPath), (directory)))              \
      break;                                                               \
    SYMLINK_STRICT_FAIL();                                                 \
    QSKIP("cannot create symlinks on this platform");                      \
  } while (false)

// Remove the link itself, never its target. Windows needs
// RemoveDirectoryW for directory symlinks; QFile::remove() only
// handles file links there.
inline bool removeSymlink(const QString &path, bool directory = false) {
#if defined(Q_OS_WIN)
  const QString nativePath = QDir::toNativeSeparators(path);
  const auto *wide = reinterpret_cast<const wchar_t *>(nativePath.utf16());
  return directory ? RemoveDirectoryW(wide) != 0 : DeleteFileW(wide) != 0;
#else
  Q_UNUSED(directory);
  return QFile::remove(path);
#endif
}

// Declared after the owning QTemporaryDir so the link is removed first.
struct SymlinkCleanup {
  QString path;
  bool directory = false;

  SymlinkCleanup() = default;
  SymlinkCleanup(const QString &linkPath, bool isDirectory)
      : path(linkPath), directory(isDirectory) {}
  SymlinkCleanup(const SymlinkCleanup &) = delete;
  SymlinkCleanup &operator=(const SymlinkCleanup &) = delete;

  ~SymlinkCleanup() {
    if (!path.isEmpty())
      removeSymlink(path, directory);
  }

  bool removeNow() {
    if (path.isEmpty())
      return true;
    if (!removeSymlink(path, directory))
      return false;
    path.clear();
    return true;
  }
};

// Restores dataDirectory() on scope exit (tests point it at a temp dir).
struct RestoreDir {
  explicit RestoreDir(QString value) : saved(std::move(value)) {}
  ~RestoreDir() { dataDirectory() = saved; }
  QString saved;
};

// Suite factories, defined in each test_*.cpp, driven by test_main.cpp.
QObject *createCoreTests();
QObject *createMarkdownDocumentTests();
QObject *createMonoUndoTests();
QObject *createAssetsExportTests();
QObject *createEditorTests();
QObject *createExternalDocumentTests();
QObject *createSearchTablesTests();
QObject *createStorageRecoveryTests();
QObject *createNamingTests();
QObject *createTreeOrderTests();
