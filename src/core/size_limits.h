#pragma once
#include <QtGlobal>

// Shared size bounds for on-disk JSON, clipboard payloads and
// rich metadata. The read side of every path enforces the same
// number the write side checks, so a save can never produce a
// file (or payload) the next load would refuse.

// One diary index (diary.json) and one entry file under entries/
// share the same per-file JSON cap on disk.
inline constexpr qint64 kMaxIndexJsonBytes = 64 * 1024 * 1024;
inline constexpr qint64 kMaxEntryJsonBytes = 64 * 1024 * 1024;
// Guidance-rich clipboard payload (HTML + metadata tail).
inline constexpr qint64 kMaxRichClipboardBytes = 64 * 1024 * 1024;
// Imported HTML pasted into the editor, measured in QChars like
// the QString it limits (see WritingPage::pasteHtml).
inline constexpr qsizetype kMaxPasteHtmlSize = 16 * 1024 * 1024;
// A document file opened into the editor, measured in bytes.
inline constexpr qint64 kMaxOpenedDocumentBytes = 16 * 1024 * 1024;
// Base64-encoded Guidance metadata tail of a rich document.
inline constexpr qsizetype kMaxGuidanceMetadataEncodedSize =
    32 * 1024 * 1024;
// Index backups: at most one per interval, newest N kept.
inline constexpr int kBackupIntervalSeconds = 600;
inline constexpr int kMaxRetainedBackups = 5;
