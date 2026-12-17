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

inline void collectAssetRefsFromText(const QString &text,
                                     QSet<QString> &refs) {
  static const QRegularExpression assetRe("assets/[A-Za-z0-9._-]+");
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
                                     QSet<QString> &refs) {
  collectAssetRefsFromText(rich, refs);
  if (!rich.contains(QStringLiteral("\n<!--Guidance:")))
    return true;
  QJsonArray blocks;
  if (!RichDocument::decodeGuidanceMetadata(rich, &blocks))
    return false;
  for (const auto &block : blocks) {
    for (const auto &image : block.toObject()["images"].toArray()) {
      const auto values = image.toArray();
      if (values.size() >= 2)
        collectAssetRefsFromText(values.at(1).toString(), refs);
    }
  }
  return true;
}

// Scan every ordinary .json file directly under <dataDir>/entries/,
// tracked or not. Symlinks are never followed: a symlinked entry
// file (or a symlinked entries/ directory) makes the scan incomplete
// instead of being silently skipped or read through the link.
// Returns false when the scan is incomplete; `refs` may then be
// partial and must be discarded by the caller.
inline bool collectAssetRefsFromEntryFiles(const QString &dataDir,
                                           QSet<QString> &refs) {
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
    collectAssetRefsFromText(entry["body"].toString(), refs);
    if (!collectAssetRefsFromRich(entry["rich"].toString(), refs))
      return false;
  }
  return true;
}

// Delete regular files directly under <dataDir>/assets/ that no
// scanned entry references. Symlinked files and directories are
// left alone and never followed. Returns false -- deleting nothing
// -- when the reference scan is incomplete (see above) or the
// assets path itself is a symlink.
inline bool removeUnreferencedAssets(const QString &dataDir,
                                     const QSet<QString> &referenced,
                                     bool referencedComplete = true) {
  if (!referencedComplete)
    return false;
  QSet<QString> refs = referenced;
  if (!collectAssetRefsFromEntryFiles(dataDir, refs))
    return false;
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
  for (const QFileInfo &info : infos) {
    if (info.isSymLink() || !info.isFile())
      continue;
    if (!refs.contains(QStringLiteral("assets/") + info.fileName()))
      QFile::remove(info.absoluteFilePath());
  }
  return true;
}
