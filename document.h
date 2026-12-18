#pragma once
#include "markdown.h"
#include <QCryptographicHash>
#include <QHash>
#include <QSet>
#include <climits>
#include <cmath>
#include <memory>

// HTML carries the rich formatting. A trailing comment preserves Qt properties
// which have no reliable HTML round trip (notably code fences and task
// markers).
namespace RichDocument {
// Identity of a block for relocation after an HTML round trip: its
// text plus the names of any images it contains. Block numbers shift
// when Qt re-parses HTML (merged/split paragraphs), so metadata is
// matched back by this hash when present; metadata written before
// this field existed has no hash and is matched by block number.
inline QString blockTextHash(const QTextBlock &block) {
  QByteArray data = block.text().toUtf8();
  data.append("\n--images--");
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    const auto cf = it.fragment().charFormat();
    if (!cf.isImageFormat())
      continue;
    data.append('\x1f');
    data.append(cf.toImageFormat().name().toUtf8());
  }
  return QString::fromLatin1(
      QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex());
}
// Metadata numbers must be whole JSON numbers within int range.
// Anything else (strings, booleans, fractions like 1.9, 1e20, ...)
// is malformed and rejected instead of being coerced or truncated
// through QJsonValue::toInt().
inline bool metadataInt(const QJsonValue &value, qint64 &out) {
  if (!value.isDouble())
    return false;
  const double number = value.toDouble();
  if (!std::isfinite(number) || number != std::trunc(number) ||
      number < double(INT_MIN) || number > double(INT_MAX))
    return false;
  out = qint64(number);
  return true;
}
inline QString write(QTextDocument *doc) {
  // Adjacent fragments with identical run payloads coalesce into one
  // metadata run. Runtime formatting (e.g. CJK letter spacing) can
  // split a fragment without changing any stored property, and the
  // stored metadata must not depend on that fragmentation.
  auto mergeRun = [](QJsonArray &runs, const QJsonArray &run) {
    if (!runs.isEmpty()) {
      auto last = runs.last().toArray();
      bool merge = last.size() == run.size() && last.size() >= 2 &&
                   last.at(0).toInt() + last.at(1).toInt() ==
                       run.at(0).toInt();
      for (int i = 2; merge && i < last.size(); ++i)
        merge = last.at(i) == run.at(i);
      if (merge) {
        last[1] = last.at(1).toInt() + run.at(1).toInt();
        runs.replace(runs.size() - 1, last);
        return;
      }
    }
    runs.append(run);
  };
  QJsonArray blocks;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    auto f = b.blockFormat();
    QJsonObject meta;
    if (Markdown::code(b))
      meta["code"] = f.stringProperty(QTextFormat::BlockCodeLanguage);
    if (f.marker() != QTextBlockFormat::MarkerType::NoMarker)
      meta["task"] = int(f.marker());
    if (f.intProperty(QTextFormat::BlockQuoteLevel))
      meta["quote"] = f.intProperty(QTextFormat::BlockQuoteLevel);
    if (f.headingLevel())
      meta["heading"] = f.headingLevel();
    QJsonArray inlineCode;
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      auto frag = it.fragment();
      if (!Markdown::code(b) && frag.charFormat().fontFixedPitch()) {
        const auto cf = frag.charFormat();
        QJsonArray run{frag.position() - b.position(), frag.length()};
        if (cf.hasProperty(InlineMeta::FamilySet)) {
          run.append(cf.property(InlineMeta::FamilySet).toBool());
          run.append(cf.property(InlineMeta::Family).toString());
          run.append(cf.property(InlineMeta::PointSize).toDouble());
        }
        mergeRun(inlineCode, run);
      }
    }
    if (!inlineCode.isEmpty())
      meta["inline"] = inlineCode;
    QJsonArray images;
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      auto frag = it.fragment();
      auto cf = frag.charFormat();
      if (!cf.isImageFormat())
        continue;
      if (cf.hasProperty(ImageMeta::Original) ||
          cf.hasProperty(ImageMeta::Rotation) ||
          cf.hasProperty(ImageMeta::WantedWidth)) {
        QJsonArray imageRun{frag.position() - b.position(),
                            cf.property(ImageMeta::Original).toString(),
                            cf.property(ImageMeta::Rotation).toDouble()};
        if (cf.hasProperty(ImageMeta::WantedWidth)) {
          imageRun.append(cf.property(ImageMeta::WantedWidth).toDouble());
          imageRun.append(cf.property(ImageMeta::WantedHeight).toDouble());
        }
        images.append(imageRun);
      }
    }
    if (!images.isEmpty())
      meta["images"] = images;
    QJsonArray fontQueues;
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      auto frag = it.fragment();
      auto cf = frag.charFormat();
      if (!cf.hasProperty(FontMeta::Queue) && !cf.hasProperty(FontMeta::English))
        continue;
      QJsonArray run{frag.position() - b.position(), frag.length()};
      run.append(QJsonArray::fromStringList(
          cf.property(FontMeta::Queue).toStringList()));
      run.append(cf.property(FontMeta::English).toString());
      mergeRun(fontQueues, run);
    }
    if (!fontQueues.isEmpty())
      meta["fontQueues"] = fontQueues;
    if (!meta.isEmpty()) {
      meta["block"] = b.blockNumber();
      meta["text"] = blockTextHash(b);
      blocks.append(meta);
    }
  }
  struct FontCleanup {
    int from, to;
    QTextCharFormat format;
  };
  QList<FontCleanup> cleanups;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      auto frag = it.fragment();
      auto cf = frag.charFormat();
      const bool autoFamily = cf.property(FontMeta::AutoFamily).toBool();
      // Runtime CJK spacing is derived state (recomputed on load)
      // and must not reach the stored HTML either.
      const bool monoSpacing = cf.hasProperty(MonoMeta::CjkSpacing);
      if (!autoFamily && !monoSpacing)
        continue;
      if (autoFamily) {
        cf.clearProperty(QTextFormat::FontFamilies);
        cf.clearProperty(FontMeta::AutoFamily);
      }
      if (monoSpacing) {
        cf.clearProperty(QTextFormat::FontLetterSpacing);
        cf.clearProperty(QTextFormat::FontLetterSpacingType);
        cf.clearProperty(MonoMeta::CjkSpacing);
      }
      cleanups.append({frag.position(), frag.position() + frag.length(), cf});
    }
  }
  std::unique_ptr<QTextDocument> htmlDoc(doc->clone());
  for (const auto &cleanup : cleanups) {
    QTextCursor fc(htmlDoc.get());
    fc.setPosition(cleanup.from);
    fc.setPosition(cleanup.to, QTextCursor::KeepAnchor);
    fc.setCharFormat(cleanup.format);
  }
  // The HTML carries the table widths, so restore the original
  // (stored) widths on the clone before writing: display-only
  // fitting must never shrink what gets saved.
  Markdown::restoreTableWidths(htmlDoc.get());
  QString html = htmlDoc->toHtml();
  // Drop Qt's body font attributes (the editor re-supplies them on
  // load), but keep whitespace preservation on the stored body
  // itself instead of relying only on the p/li rule in the head
  // style, so leading/trailing/repeated spaces and tabs survive
  // the round trip wherever they appear.
  html.replace(QRegularExpression("<body\\b[^>]*>"),
               "<body style=\"white-space: pre-wrap;\">");
  return html + "\n<!--Guidance:" +
         QJsonDocument(blocks).toJson(QJsonDocument::Compact).toBase64() +
         "-->";
}
// Strictly decode the trailing Guidance metadata comment. Stored
// metadata is proportional to the number of fragments, but a crafted
// clipboard payload must not be able to force unbounded work, hence
// the 32 MiB encoded-size cap and abort-on-error Base64. On success
// *contentEnd (if given) is the index where the metadata starts, so
// callers can recover the HTML portion via html.left(*contentEnd).
inline bool decodeGuidanceMetadata(const QString &html, QJsonArray *blocks,
                                   int *contentEnd = nullptr) {
  if (!blocks)
    return false;
  const int pos = html.lastIndexOf("\n<!--Guidance:");
  if (pos < 0)
    return false;
  QString encoded = html.mid(pos + 14);
  if (encoded.endsWith("-->"))
    encoded.chop(3);
  if (encoded.size() > 32 * 1024 * 1024)
    return false;
  const auto decoded = QByteArray::fromBase64Encoding(
      encoded.toLatin1(),
      QByteArray::Base64Option::AbortOnBase64DecodingErrors);
  if (decoded.decodingStatus != QByteArray::Base64DecodingStatus::Ok)
    return false;
  *blocks = QJsonDocument::fromJson(decoded.decoded).array();
  if (contentEnd)
    *contentEnd = pos;
  return true;
}
// Entries/runs that cannot be matched or are malformed are skipped
// (never applied to the wrong block); when skippedMetadata is
// given it receives their count, and a warning is logged whenever
// anything was skipped so silent metadata loss is visible.
inline bool read(QTextDocument *doc, const QString &html,
                 int *skippedMetadata = nullptr) {
  if (skippedMetadata)
    *skippedMetadata = 0;
  int skipped = 0;
  QJsonArray blocks;
  int contentEnd = 0;
  if (!decodeGuidanceMetadata(html, &blocks, &contentEnd))
    return false;
  doc->setHtml(html.left(contentEnd));
  QHash<QString, QList<int>> blocksByHash;
  for (auto blk = doc->begin(); blk.isValid(); blk = blk.next())
    blocksByHash[blockTextHash(blk)].append(blk.blockNumber());
  QSet<int> usedBlocks;
  for (const auto &entry : blocks) {
    auto meta = entry.toObject();
    qint64 originalValue = -1;
    const bool haveOriginal =
        metadataInt(meta["block"], originalValue) && originalValue >= 0;
    const int originalNumber = haveOriginal ? int(originalValue) : -1;
    const QString wantedHash = meta["text"].toString();
    int blockNumber = originalNumber;
    const auto candidate =
        haveOriginal ? doc->findBlockByNumber(originalNumber) : QTextBlock();
    if (!candidate.isValid() || usedBlocks.contains(originalNumber) ||
        (!wantedHash.isEmpty() && blockTextHash(candidate) != wantedHash)) {
      // The recorded number no longer points at this block (HTML
      // round trip renumbered blocks, or it was already consumed by
      // an earlier entry): relocate to the nearest unused block
      // whose hash matches, or skip the entry entirely -- never
      // apply metadata to a block it does not describe. Legacy
      // entries without a hash have no matches and are skipped here
      // only when their recorded block is unusable.
      int best = -1;
      int bestDist = INT_MAX;
      for (const int number : blocksByHash.value(wantedHash)) {
        if (usedBlocks.contains(number))
          continue;
        const int dist = qAbs(number - originalNumber);
        if (dist < bestDist) {
          best = number;
          bestDist = dist;
        }
      }
      if (best < 0) {
        ++skipped;
        continue;
      }
      blockNumber = best;
    }
    usedBlocks.insert(blockNumber);
    auto b = doc->findBlockByNumber(blockNumber);
    if (!b.isValid()) {
      ++skipped;
      continue;
    }
    QTextCursor c(b);
    auto f = b.blockFormat();
    if (meta.contains("code")) {
      f.setProperty(QTextFormat::BlockCodeLanguage, meta["code"].toString());
      f.setProperty(QTextFormat::BlockCodeFence, "`");
      f.setNonBreakableLines(true);
    }
    if (meta.contains("task"))
      f.setMarker(QTextBlockFormat::MarkerType(meta["task"].toInt()));
    if (meta.contains("quote"))
      f.setProperty(QTextFormat::BlockQuoteLevel, meta["quote"].toInt());
    if (meta.contains("heading"))
      f.setHeadingLevel(meta["heading"].toInt());
    c.setBlockFormat(f);
    for (auto run : meta["inline"].toArray()) {
      const auto range = run.toArray();
      if (range.size() < 2) {
        ++skipped;
        continue;
      }
      qint64 start = 0, length = 0;
      if (!metadataInt(range.at(0), start) ||
          !metadataInt(range.at(1), length)) {
        ++skipped;
        continue;
      }
      if (start < 0 || length < 1 || start + length > b.length() - 1) {
        ++skipped;
        continue;
      }
      c.setPosition(b.position() + int(start));
      c.setPosition(c.position() + int(length), QTextCursor::KeepAnchor);
      QTextCharFormat fixed;
      fixed.setFontFixedPitch(true);
      if (range.size() >= 5) {
        fixed.setProperty(InlineMeta::FamilySet, range.at(2).toBool());
        fixed.setProperty(InlineMeta::Family, range.at(3).toString());
        fixed.setProperty(InlineMeta::PointSize, range.at(4).toDouble());
      }
      c.mergeCharFormat(fixed);
    }
    for (auto run : meta["images"].toArray()) {
      const auto range = run.toArray();
      if (range.size() < 3) {
        ++skipped;
        continue;
      }
      qint64 start = 0;
      if (!metadataInt(range.at(0), start)) {
        ++skipped;
        continue;
      }
      if (start < 0 || start > b.length() - 2) {
        ++skipped;
        continue;
      }
      c.setPosition(b.position() + int(start));
      c.setPosition(c.position() + 1, QTextCursor::KeepAnchor);
      auto imageFormat = c.charFormat();
      if (!imageFormat.isImageFormat()) {
        ++skipped;
        continue;
      }
      imageFormat.setProperty(ImageMeta::Original, range.at(1).toString());
      imageFormat.setProperty(ImageMeta::Rotation, range.at(2).toDouble());
      if (range.size() >= 5) {
        imageFormat.setProperty(ImageMeta::WantedWidth, range.at(3).toDouble());
        imageFormat.setProperty(ImageMeta::WantedHeight, range.at(4).toDouble());
      }
      c.setCharFormat(imageFormat);
    }
    for (auto run : meta["fontQueues"].toArray()) {
      const auto range = run.toArray();
      if (range.size() < 4) {
        ++skipped;
        continue;
      }
      qint64 start = 0, length = 0;
      if (!metadataInt(range.at(0), start) ||
          !metadataInt(range.at(1), length)) {
        ++skipped;
        continue;
      }
      if (start < 0 || length < 1 || start + length > b.length() - 1) {
        ++skipped;
        continue;
      }
      c.setPosition(b.position() + int(start));
      c.setPosition(c.position() + int(length), QTextCursor::KeepAnchor);
      QTextCharFormat format;
      QStringList queue;
      for (const auto &value : range.at(2).toArray())
        queue << value.toString();
      format.setProperty(FontMeta::Queue, queue);
      format.setProperty(FontMeta::English, range.at(3).toString());
      c.mergeCharFormat(format);
    }
  }
  Markdown::stripInvalidImages(doc);
  doc->clearUndoRedoStacks();
  if (skippedMetadata)
    *skippedMetadata = skipped;
  if (skipped > 0)
    qWarning("Guidance: skipped %d invalid or unmatched rich metadata "
             "entr%s while reading a document",
             skipped, skipped == 1 ? "y" : "ies");
  return true;
}
} // namespace RichDocument
