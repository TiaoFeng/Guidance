#pragma once
#include "document.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

// Asset reference collection and cleanup, extracted from Diary so the
// rules can be tested without the main window. References come from
// body text, rich HTML, the Guidance metadata tail, and every entry
// file on disk -- including files this session never loaded (e.g.
// left behind by a restored backup). Collection is fail-safe: if any
// entry file that should be scanned cannot be read, parsed, or is
// oversized, the caller must skip asset cleanup entirely rather than
// delete assets whose references it merely failed to see.

// Same per-entry size cap as the load paths in main.cpp.
inline constexpr qint64 kMaxEntryJsonBytes = 64 * 1024 * 1024;

// Extract assets/ references from free text. The pattern stops at
// whitespace and the delimiters that terminate a reference in HTML
// attributes, Markdown destinations and prose, but otherwise accepts
// any filename characters (including non-ASCII). It is only a first
// pass: names containing spaces or delimiter characters are caught
// by the conservative full-name containment check in
// removeUnreferencedAssets(), which scans the retained sources.
// When `sources` is given, the scanned text itself is appended to
// it for that containment check.
inline void collectAssetRefsFromText(const QString &text,
                                     QSet<QString> &refs,
                                     QStringList *sources = nullptr) {
  if (sources)
    sources->append(text);
  static const QRegularExpression assetRe("assets/[^\\s\"'<>\\]\\)},;]+");
  auto it = assetRe.globalMatch(text);
  while (it.hasNext())
    refs.insert(it.next().captured(0));
}

// Scan rich HTML plus the image names recorded in its Guidance
// metadata tail (which are Base64-encoded in the stored text, so the
// plain text scan cannot see them). The metadata is decoded with the
// same strict parser as RichDocument::read. Returns false when a
// metadata tail is present but cannot be decoded within the limits;
// `refs` may then be partial and must be discarded by the caller.
inline bool collectAssetRefsFromRich(const QString &rich,
                                     QSet<QString> &refs,
                                     QStringList *sources = nullptr) {
  collectAssetRefsFromText(rich, refs, sources);
  if (!rich.contains(QStringLiteral("\n<!--Guidance:")))
    return true;
  QJsonArray blocks;
  if (!RichDocument::decodeGuidanceMetadata(rich, &blocks))
    return false;
  for (const auto &block : blocks) {
    for (const auto &image : block.toObject()["images"].toArray()) {
      const auto values = image.toArray();
      if (values.size() < 2)
        continue;
      // Metadata image names are complete strings, not embedded in
      // prose: take them verbatim when valid (this keeps spaces and
      // non-ASCII names intact), and retain them as sources either
      // way for the containment check.
      const QString name = values.at(1).toString();
      if (sources)
        sources->append(name);
      const QString safe = safeAssetRelativePath(name);
      if (!safe.isEmpty())
        refs.insert(safe);
      else
        collectAssetRefsFromText(name, refs);
    }
  }
  return true;
}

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
inline bool collectAssetRefsFromEntryFiles(const QString &dataDir,
                                           QSet<QString> &refs,
                                           QStringList *sources = nullptr,
                                           const QSet<QString> *skipEntryFiles = nullptr) {
  QSet<QString> foldedSkip;
  if (skipEntryFiles)
    for (const QString &rel : *skipEntryFiles)
      foldedSkip.insert(rel.toCaseFolded());
  const QString entriesPath = QDir(dataDir).filePath("entries");
  const QFileInfo entriesInfo(entriesPath);
  if (entriesInfo.isSymLink())
    return false;
  if (!entriesInfo.exists())
    return true;
  if (!entriesInfo.isDir())
    return false;
  const auto infos = QDir(entriesPath).entryInfoList(
      QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
  for (const QFileInfo &info : infos) {
    if (!info.fileName().toLower().endsWith(QStringLiteral(".json")))
      continue;
    if (info.isSymLink() || !info.isFile() ||
        info.size() > kMaxEntryJsonBytes)
      return false;
    if (foldedSkip.contains((QStringLiteral("entries/") +
                              info.fileName())
                                .toCaseFolded()))
      continue;
    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly))
      return false;
    const QByteArray data = file.readAll();
    if (file.error() != QFileDevice::NoError)
      return false;
    file.close();
    QJsonParseError parseError;
    const QJsonDocument parsed = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !parsed.isObject())
      return false;
    const QJsonObject entry = parsed.object();
    if (!entry["body"].isString() ||
        (entry.contains("rich") && !entry["rich"].isString()))
      return false;
    collectAssetRefsFromText(entry["body"].toString(), refs, sources);
    if (!collectAssetRefsFromRich(entry["rich"].toString(), refs, sources))
      return false;
  }
  return true;
}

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
inline bool removeUnreferencedAssets(const QString &dataDir,
                                     const QSet<QString> &referenced,
                                     bool referencedComplete = true,
                                     const QStringList &sources = {},
                                     const QSet<QString> &skipEntryFiles = {}) {
  if (!referencedComplete)
    return false;
  QSet<QString> refs = referenced;
  QStringList allSources = sources;
  if (!collectAssetRefsFromEntryFiles(dataDir, refs, &allSources,
                                      &skipEntryFiles))
    return false;
  QSet<QString> foldedRefs;
  foldedRefs.reserve(refs.size());
  for (const QString &ref : refs)
    foldedRefs.insert(ref.toCaseFolded());
  const QString assetsPath = QDir(dataDir).filePath("assets");
  const QFileInfo assetsInfo(assetsPath);
  if (assetsInfo.isSymLink())
    return false;
  if (!assetsInfo.exists())
    return true;
  if (!assetsInfo.isDir())
    return false;
  const auto infos = QDir(assetsPath).entryInfoList(
      QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
  // Pre-fold each candidate "assets/<name>" once, then fold each
  // source once and test it against the still-unmatched
  // candidates; matched candidates drop out of later sources.
  // Same conservative containment semantics as before.
  struct Candidate {
    QString folded;
    QString path;
    bool referenced = false;
  };
  QList<Candidate> candidates;
  for (const QFileInfo &info : infos) {
    if (info.isSymLink() || !info.isFile())
      continue;
    const QString rel = QStringLiteral("assets/") + info.fileName();
    Candidate candidate{rel.toCaseFolded(), info.absoluteFilePath(),
                        foldedRefs.contains(rel.toCaseFolded())};
    candidates.append(candidate);
  }
  for (const QString &source : allSources) {
    const QString foldedSource = source.toCaseFolded();
    for (Candidate &candidate : candidates)
      if (!candidate.referenced &&
          foldedSource.contains(candidate.folded))
        candidate.referenced = true;
  }
  for (const Candidate &candidate : candidates)
    if (!candidate.referenced)
      QFile::remove(candidate.path);
  return true;
}
