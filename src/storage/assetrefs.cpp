#include "assetrefs.h"
#include "document.h"
#include "entry_files.h"
#include "json_io.h"
#include "markdown.h"
#include "size_limits.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>

void collectAssetRefsFromText(const QString &text,
                                     QSet<QString> &refs,
                                     QStringList *sources) {
  if (sources)
    sources->append(text);
  static const QRegularExpression assetRe("assets/[^\\s\"'<>\\]\\)},;]+");
  auto it = assetRe.globalMatch(text);
  while (it.hasNext())
    refs.insert(it.next().captured(0));
}

bool collectAssetRefsFromRich(const QString &rich,
                                     QSet<QString> &refs,
                                     QStringList *sources) {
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

bool collectAssetRefsFromEntryFiles(const QString &dataDir,
                                           QSet<QString> &refs,
                                           QStringList *sources,
                                           const QSet<QString> *skipEntryFiles) {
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
    QByteArray data;
    if (!readAllWithinLimit(file, kMaxEntryJsonBytes, &data))
      return false;
    file.close();
    QJsonParseError parseError;
    const QJsonDocument parsed = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !parsed.isObject())
      return false;
    const QJsonObject entry = parsed.object();
    EntryPayload payload;
    if (!parseEntryPayload(entry, &payload))
      return false;
    collectAssetRefsFromText(payload.body, refs, sources);
    if (!collectAssetRefsFromRich(payload.rich, refs, sources))
      return false;
  }
  return true;
}

bool removeUnreferencedAssets(const QString &dataDir,
                                     const QSet<QString> &referenced,
                                     bool referencedComplete,
                                     const QStringList &sources,
                                     const QSet<QString> &skipEntryFiles) {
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
  bool removedAll = true;
  for (const Candidate &candidate : candidates)
    if (!candidate.referenced && !QFile::remove(candidate.path))
      removedAll = false;
  return removedAll;
}
