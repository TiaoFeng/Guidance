#pragma once
#include <QByteArray>
#include <QString>

// A local Markdown document explicitly mounted into a notebook. Its content
// lives in the user's file on disk; Guidance stores only the link metadata
// in the entry file and reads/writes the external file in place.
struct LinkedDocument {
  QString path;       // canonical absolute path of the external file
  QString text;       // decoded text with '\n' line endings
  QString encoding;   // UTF-8, UTF-16LE, UTF-16BE, UTF-32LE or UTF-32BE
  bool bom = false;   // whether the file starts with the encoding's BOM
  QString lineEnding = QStringLiteral("\n");
  QByteArray hash;    // SHA-256 of the raw bytes at the last read/write
};

// External Markdown documents are restricted to these suffixes (case-insensitive).
bool isAllowedExternalMarkdownSuffix(const QString &path);

// Validate and canonicalize a newly chosen external Markdown path. Rejects
// non-absolute paths, non-files, disallowed suffixes, and any target inside
// the Guidance data directory. Returns the canonical path, or an empty string
// with *error set.
QString normalizedExternalMarkdownPath(const QString &path,
                                       QString *error = nullptr);

// Re-validate a previously stored canonical path without following a replaced
// file/symlink: the file must still exist as a regular file at the same
// canonical location and stay outside the data directory.
bool validateExternalMarkdownPath(const QString &storedPath,
                                  QString *error = nullptr);

// Bounded read (kMaxOpenedDocumentBytes) and decoding of a mounted document.
// Supports UTF-8 (with or without BOM) and BOM-marked UTF-16/UTF-32; other
// encodings, including BOM-less UTF-16/UTF-32 (detected by decoded NUL
// characters), are refused instead of being silently decoded as UTF-8.
// Line endings are recorded and normalized to '\n' in document->text.
bool readLinkedDocument(const QString &path, LinkedDocument *document,
                        QString *error = nullptr);

// Compare the current raw file bytes with document.hash. Returns true only
// when the file is still the exact version last read or written. Sets *missing
// for a removed/moved file and leaves *error empty in that case.
bool linkedDocumentMatchesDisk(const LinkedDocument &document,
                               bool *missing = nullptr,
                               QString *error = nullptr);

enum class LinkedWritePolicy {
  RequireUnchanged, // target must exist and hash to expectedHash
  AllowCreate,      // target may be missing; an existing target must still match
  Overwrite,        // user confirmed overwriting a changed target
};

// Atomically write document->text via QSaveFile, preserving encoding, BOM,
// line-ending style and file permissions. Unless policy is Overwrite, the
// target's current raw bytes must hash to expectedHash (normally
// document->hash); otherwise the write is refused so a concurrent external
// modification is never silently overwritten. A missing target is only created
// with AllowCreate. On success updates document->text and document->hash; on
// failure the original file is left untouched.
bool writeLinkedDocument(LinkedDocument *document, const QString &text,
                         const QByteArray &expectedHash,
                         QString *error = nullptr,
                         LinkedWritePolicy policy =
                             LinkedWritePolicy::RequireUnchanged);
