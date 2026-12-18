#pragma once
#include "size_limits.h"
#include <QSet>
#include <QStringList>


// Asset reference collection and cleanup, extracted from Diary so the
// rules can be tested without the main window. References come from
// body text, rich HTML, the Guidance metadata tail, and every entry
// file on disk -- including files this session never loaded (e.g.
// left behind by a restored backup). Collection is fail-safe: if any
// entry file that should be scanned cannot be read, parsed, or is
// oversized, the caller must skip asset cleanup entirely rather than
// delete assets whose references it merely failed to see.

// The per-entry size cap (kMaxEntryJsonBytes, from size_limits.h) is
// the same one DiaryStore's load and save paths enforce.

// Extract assets/ references from free text. The pattern stops at
// whitespace and the delimiters that terminate a reference in HTML
// attributes, Markdown destinations and prose, but otherwise accepts
// any filename characters (including non-ASCII). It is only a first
// pass: names containing spaces or delimiter characters are caught
// by the conservative full-name containment check in
// removeUnreferencedAssets(), which scans the retained sources.
// When `sources` is given, the scanned text itself is appended to
// it for that containment check.
void collectAssetRefsFromText(const QString &text,
                                     QSet<QString> &refs,
                                     QStringList *sources = nullptr);

// Scan rich HTML plus the image names recorded in its Guidance
// metadata tail (which are Base64-encoded in the stored text, so the
// plain text scan cannot see them). The metadata is decoded with the
// same strict parser as RichDocument::read. Returns false when a
// metadata tail is present but cannot be decoded within the limits;
// `refs` may then be partial and must be discarded by the caller.
bool collectAssetRefsFromRich(const QString &rich,
                                     QSet<QString> &refs,
                                     QStringList *sources = nullptr);

// Scan every ordinary .json file directly under <dataDir>/entries/,
// tracked or not, except those named in `skipEntryFiles` (relative
// "entries/<name>" paths, matched case-insensitively): the caller
// passes entry files whose references it has already collected from
// memory, so their on-disk copies need not be read or parsed again.
// Skipping is safe only under that calling convention -- the memory
// refs must cover the skipped files (Diary passes its tracked set,
// and only ever cleans up after a successful save, when memory and
// disk agree). Symlinks are never followed and are checked before
// the skip test: a symlinked entry file (or a symlinked entries/
// directory) makes the scan incomplete instead of being silently
// skipped or read through the link.
// Returns false when the scan is incomplete; `refs` may then be
// partial and must be discarded by the caller.
bool collectAssetRefsFromEntryFiles(const QString &dataDir,
                                           QSet<QString> &refs,
                                           QStringList *sources = nullptr,
                                           const QSet<QString> *skipEntryFiles = nullptr);

// Delete regular files directly under <dataDir>/assets/ that no
// scanned entry references. A file counts as referenced when its
// full "assets/<name>" path is in the collected reference set OR
// appears in any scanned source text (`sources` extends the
// in-memory texts with the on-disk entry scan): filenames with
// spaces or non-ASCII characters must survive even where the
// extracting regex cannot represent them, so deletion requires the
// conservative absence of the complete name everywhere. Both
// comparisons are case-insensitive -- assets/foo.png in an entry
// must protect Foo.png on a case-insensitive filesystem -- which
// on a case-sensitive filesystem can only retain a file whose name
// differs by case from a referenced one, never delete a live one.
// Sources are checked one by one instead of being joined into one
// large string, to keep the close-time memory peak down.
// `sources` may be omitted when the caller has none beyond what
// the on-disk entry scan collects. `skipEntryFiles` is forwarded
// to the entry scan (see collectAssetRefsFromEntryFiles).
// Symlinked files and directories are left alone and never
// followed. Returns false -- deleting nothing -- when the
// reference scan is incomplete (see above) or the assets path
// itself is a symlink.
bool removeUnreferencedAssets(const QString &dataDir,
                                     const QSet<QString> &referenced,
                                     bool referencedComplete = true,
                                     const QStringList &sources = {},
                                     const QSet<QString> &skipEntryFiles = {});
