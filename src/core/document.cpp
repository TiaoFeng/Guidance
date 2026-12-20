#include "document.h"
#include "markdown.h"
#include "size_limits.h"
#include <QCryptographicHash>
#include <QHash>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <QTextCursor>
#include <climits>
#include <cmath>
#include <memory>


namespace RichDocument {
QString blockTextHash(const QTextBlock &block) {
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

bool metadataInt(const QJsonValue &value, qint64 &out) {
  if (!value.isDouble())
    return false;
  const double number = value.toDouble();
  if (!std::isfinite(number) || number != std::trunc(number) ||
      number < double(INT_MIN) || number > double(INT_MAX))
    return false;
  out = qint64(number);
  return true;
}

bool metadataFiniteDouble(const QJsonValue &value, double &out) {
  if (!value.isDouble())
    return false;
  const double number = value.toDouble();
  if (!std::isfinite(number))
    return false;
  out = number;
  return true;
}

namespace {
// A code-fence language comes back out as the info string of a
// ``` fence on write, so it must never carry a backtick, line
// break or other control character that could break out of the
// fence. Empty (a bare fence) stays valid.
bool validCodeLanguageText(const QString &text) {
  if (text.size() > kMaxCodeLanguageLength)
    return false;
  for (const QChar ch : text)
    if (ch.unicode() < 0x20 || ch.unicode() == 0x7f || ch == QChar('`'))
      return false;
  return true;
}
} // namespace

QString write(QTextDocument *doc) {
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
    // Writer-side normalization: values the UI or a Markdown/HTML
    // import can produce must always be values read() accepts, so
    // a legitimately produced document never loses a block's
    // metadata on the next load. Out-of-range levels are clamped
    // and an unusable code language degrades to a bare fence.
    if (Markdown::code(b)) {
      const QString language =
          f.stringProperty(QTextFormat::BlockCodeLanguage);
      meta["code"] =
          validCodeLanguageText(language) ? language : QString();
    }
    // Only real task markers are written; an out-of-enum value
    // (reachable only programmatically) degrades to no marker
    // instead of a task read() would reject with the whole block.
    if (f.marker() == QTextBlockFormat::MarkerType::Unchecked ||
        f.marker() == QTextBlockFormat::MarkerType::Checked)
      meta["task"] = int(f.marker());
    if (f.intProperty(QTextFormat::BlockQuoteLevel) > 0)
      meta["quote"] = qMin(f.intProperty(QTextFormat::BlockQuoteLevel),
                           kMaxQuoteLevel);
    if (f.headingLevel() > 0)
      meta["heading"] = qMin(f.headingLevel(), kMaxHeadingLevel);
    QJsonArray inlineCode;
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      auto frag = it.fragment();
      if (!Markdown::code(b) && frag.charFormat().fontFixedPitch()) {
        const auto cf = frag.charFormat();
        QJsonArray run{frag.position() - b.position(), frag.length()};
        if (cf.hasProperty(InlineMeta::FamilySet)) {
          run.append(cf.property(InlineMeta::FamilySet).toBool());
          run.append(cf.property(InlineMeta::Family)
                         .toString()
                         .left(kMaxFontNameLength));
          // Same normalization as the reader bounds: an
          // out-of-range size degrades to the 0 "unset" sentinel
          // instead of making the run unreadable on reload.
          double pointSize = cf.property(InlineMeta::PointSize).toDouble();
          if (!std::isfinite(pointSize) || pointSize < 0 ||
              pointSize > kMaxInlinePointSize)
            pointSize = 0.0;
          run.append(pointSize);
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
      // The wanted display size is deliberately not written:
      // it is derived fitting state, and the HTML clone above
      // (restoreImageSizes) already carries the original size in
      // the width/height attributes read() reloads from. Older
      // files with a wanted pair still load (read() accepts and
      // bounds-checks it); new files simply do not carry it.
      if (cf.hasProperty(ImageMeta::Original) ||
          cf.hasProperty(ImageMeta::Rotation)) {
        // Programmatically reachable values the reader would
        // reject (whole run skipped) are normalized here: an
        // original outside assets/ degrades to "none recorded"
        // and an insane rotation to 0, so the run stays readable.
        QString original = cf.property(ImageMeta::Original).toString();
        if (!original.isEmpty() &&
            safeAssetRelativePath(original).isEmpty())
          original.clear();
        double rotation = cf.property(ImageMeta::Rotation).toDouble();
        if (!std::isfinite(rotation) || std::abs(rotation) > 3600.0)
          rotation = 0.0;
        QJsonArray imageRun{frag.position() - b.position(), original,
                            rotation};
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
      // Bounded like the reader: an over-long configured queue
      // or font name is truncated on write instead of making
      // the run unreadable on the next load.
      QStringList queue = cf.property(FontMeta::Queue).toStringList();
      if (queue.size() > kMaxFontQueueLength)
        queue = queue.mid(0, kMaxFontQueueLength);
      for (QString &name : queue)
        name = name.left(kMaxFontNameLength);
      run.append(QJsonArray::fromStringList(queue));
      run.append(cf.property(FontMeta::English)
                     .toString()
                     .left(kMaxFontNameLength));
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
  QList<FontCleanup> blockCleanups;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    auto bcf = b.charFormat();
    if (bcf.property(FontMeta::AutoFamily).toBool()) {
      bcf.clearProperty(QTextFormat::FontFamilies);
      bcf.clearProperty(FontMeta::AutoFamily);
      blockCleanups.append({b.position(), 0, bcf});
    }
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
  htmlDoc->setProperty("guidanceZoomFactor", ZoomMeta::factor(doc));
  for (const auto &cleanup : cleanups) {
    QTextCursor fc(htmlDoc.get());
    fc.setPosition(cleanup.from);
    fc.setPosition(cleanup.to, QTextCursor::KeepAnchor);
    fc.setCharFormat(cleanup.format);
  }
  for (const auto &block : blockCleanups) {
    QTextCursor bc(htmlDoc.get());
    bc.setPosition(block.from);
    bc.setBlockCharFormat(block.format);
  }
  // The HTML carries the table widths, so restore the original
  // (stored) widths on the clone before writing: display-only
  // fitting must never shrink what gets saved. Image sizes get
  // the same restore-and-clear treatment.
  Markdown::restoreTableWidths(htmlDoc.get());
  Markdown::restoreImageSizes(htmlDoc.get());
  Markdown::stripZoomState(htmlDoc.get());
  // Write-side mirror of decodeGuidanceMetadata()'s cap: the
  // stored tail must never exceed what read() will accept.
  // Metadata is optional per block, so an over-cap document
  // drops trailing block entries (newest blocks lose their
  // optional metadata first) until the tail fits, instead of
  // storing a tail the next load would refuse wholesale.
  QByteArray metadataJson = QJsonDocument(blocks).toJson(QJsonDocument::Compact);
  QByteArray encodedMetadata = metadataJson.toBase64();
  if (encodedMetadata.size() > kMaxGuidanceMetadataEncodedSize) {
    const int totalBlocks = blocks.size();
    const qsizetype decodedLimit = kMaxGuidanceMetadataEncodedSize / 4 * 3;
    while (!blocks.isEmpty() && metadataJson.size() > decodedLimit) {
      const int remove = qMax(1, blocks.size() / 10);
      for (int i = 0; i < remove && !blocks.isEmpty(); ++i)
        blocks.removeAt(blocks.size() - 1);
      metadataJson = QJsonDocument(blocks).toJson(QJsonDocument::Compact);
    }
    encodedMetadata = metadataJson.toBase64();
    qWarning("Guidance: rich metadata exceeded the %lld-byte encoded "
             "limit; dropped %d of %d trailing block entries",
             qlonglong(kMaxGuidanceMetadataEncodedSize),
             totalBlocks - blocks.size(), totalBlocks);
  }
  QString html = htmlDoc->toHtml();
  // Drop Qt's body font attributes (the editor re-supplies them on
  // load), but keep whitespace preservation on the stored body
  // itself instead of relying only on the p/li rule in the head
  // style, so leading/trailing/repeated spaces and tabs survive
  // the round trip wherever they appear.
  html.replace(QRegularExpression("<body\\b[^>]*>"),
               "<body style=\"white-space: pre-wrap;\">");
  return html + "\n<!--Guidance:" +
         QString::fromLatin1(encodedMetadata) + "-->";
}

bool decodeGuidanceMetadata(const QString &html, QJsonArray *blocks,
                                   int *contentEnd) {
  if (!blocks)
    return false;
  const int pos = html.lastIndexOf("\n<!--Guidance:");
  if (pos < 0)
    return false;
  QString encoded = html.mid(pos + 14);
  if (encoded.endsWith("-->"))
    encoded.chop(3);
  if (encoded.size() > kMaxGuidanceMetadataEncodedSize)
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

bool read(QTextDocument *doc, const QString &html,
                 int *skippedMetadata) {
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
    // Block-level fields are validated as a group first: any
    // malformed one (heading 2e9, quote 1e9, task 999, a code
    // language carrying control characters, ...) discards the
    // whole block entry -- never a partial application -- so an
    // extreme value cannot reach layout code that trusts the
    // heading/quote levels.
    qint64 heading = 0, quote = 0, task = 0;
    QString codeLanguage;
    bool blockValid = true;
    if (meta.contains("heading"))
      blockValid = blockValid && metadataInt(meta["heading"], heading) &&
                   heading >= 0 && heading <= kMaxHeadingLevel;
    if (meta.contains("quote"))
      blockValid = blockValid && metadataInt(meta["quote"], quote) &&
                   quote >= 0 && quote <= kMaxQuoteLevel;
    if (meta.contains("task"))
      blockValid = blockValid && metadataInt(meta["task"], task) &&
                   (task ==
                        int(QTextBlockFormat::MarkerType::NoMarker) ||
                    task == int(QTextBlockFormat::MarkerType::Unchecked) ||
                    task == int(QTextBlockFormat::MarkerType::Checked));
    if (meta.contains("code")) {
      const bool codeOk = meta["code"].isString() &&
                          validCodeLanguageText(meta["code"].toString());
      blockValid = blockValid && codeOk;
      if (codeOk)
        codeLanguage = meta["code"].toString();
    }
    if (!blockValid) {
      ++skipped;
      continue;
    }
    QTextCursor c(b);
    auto f = b.blockFormat();
    if (meta.contains("code")) {
      f.setProperty(QTextFormat::BlockCodeLanguage, codeLanguage);
      f.setProperty(QTextFormat::BlockCodeFence, "`");
      f.setNonBreakableLines(true);
    }
    if (meta.contains("task"))
      f.setMarker(QTextBlockFormat::MarkerType(int(task)));
    if (meta.contains("quote"))
      f.setProperty(QTextFormat::BlockQuoteLevel, int(quote));
    if (meta.contains("heading"))
      f.setHeadingLevel(int(heading));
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
      // Extended run fields are validated as a group: a malformed
      // one (non-bool FamilySet, oversized family name, point size
      // 1e308) skips the whole run instead of half-applying it.
      // Point size 0 is the writer's "unset" sentinel
      // (fontPointSize() of a format without a size) and stays
      // valid; restoreInlineBase treats it as unset.
      bool familySet = false;
      QString family;
      double pointSize = 0.0;
      if (range.size() >= 5) {
        const bool valid =
            range.at(2).isBool() && range.at(3).isString() &&
            range.at(3).toString().size() <= kMaxFontNameLength &&
            metadataFiniteDouble(range.at(4), pointSize) && pointSize >= 0 &&
            pointSize <= kMaxInlinePointSize;
        if (!valid) {
          ++skipped;
          continue;
        }
        familySet = range.at(2).toBool();
        family = range.at(3).toString();
      }
      c.setPosition(b.position() + int(start));
      c.setPosition(c.position() + int(length), QTextCursor::KeepAnchor);
      QTextCharFormat fixed;
      fixed.setFontFixedPitch(true);
      if (range.size() >= 5) {
        fixed.setProperty(InlineMeta::FamilySet, familySet);
        fixed.setProperty(InlineMeta::Family, family);
        fixed.setProperty(InlineMeta::PointSize, pointSize);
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
      // The recorded original must stay inside assets/ (or be
      // empty when none was recorded) and the rotation must be a
      // finite, sane angle; either malformed skips the whole run.
      // The wanted display size is derived state: an out-of-range
      // pair (1e308, a denormal, ...) is simply not restored, the
      // run still applies without it.
      if (!range.at(1).isString()) {
        ++skipped;
        continue;
      }
      const QString original = range.at(1).toString();
      double rotation = 0.0;
      if ((!original.isEmpty() &&
           safeAssetRelativePath(original).isEmpty()) ||
          !metadataFiniteDouble(range.at(2), rotation) ||
          std::abs(rotation) > 3600.0) {
        ++skipped;
        continue;
      }
      imageFormat.setProperty(ImageMeta::Original, original);
      imageFormat.setProperty(ImageMeta::Rotation, rotation);
      if (range.size() >= 5) {
        double wantedW = 0.0, wantedH = 0.0;
        if (metadataFiniteDouble(range.at(3), wantedW) &&
            metadataFiniteDouble(range.at(4), wantedH) &&
            Markdown::storedImageSizeWithinBounds(wantedW, wantedH)) {
          imageFormat.setProperty(ImageMeta::WantedWidth, wantedW);
          imageFormat.setProperty(ImageMeta::WantedHeight, wantedH);
        }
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
      // Queue bounds: a bounded number of bounded names. Anything
      // else (non-array, huge queue, non-string or oversized
      // entries) skips the run.
      if (!range.at(2).isArray() ||
          range.at(2).toArray().size() > kMaxFontQueueLength ||
          !range.at(3).isString() ||
          range.at(3).toString().size() > kMaxFontNameLength) {
        ++skipped;
        continue;
      }
      bool queueValid = true;
      QStringList queue;
      for (const auto &value : range.at(2).toArray()) {
        if (!value.isString() ||
            value.toString().size() > kMaxFontNameLength) {
          queueValid = false;
          break;
        }
        queue << value.toString();
      }
      if (!queueValid) {
        ++skipped;
        continue;
      }
      c.setPosition(b.position() + int(start));
      c.setPosition(c.position() + int(length), QTextCursor::KeepAnchor);
      QTextCharFormat format;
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
