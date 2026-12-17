#pragma once
#include "markdown.h"
#include <memory>

// HTML carries the rich formatting. A trailing comment preserves Qt properties
// which have no reliable HTML round trip (notably code fences and task
// markers).
namespace RichDocument {
inline QString write(QTextDocument *doc) {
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
        inlineCode.append(run);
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
      fontQueues.append(run);
    }
    if (!fontQueues.isEmpty())
      meta["fontQueues"] = fontQueues;
    if (!meta.isEmpty()) {
      meta["block"] = b.blockNumber();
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
      if (!cf.property(FontMeta::AutoFamily).toBool())
        continue;
      cf.clearProperty(QTextFormat::FontFamilies);
      cf.clearProperty(FontMeta::AutoFamily);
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
  QString html = htmlDoc->toHtml();
  html.replace(QRegularExpression("<body\\b[^>]*>"), "<body>");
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
inline bool read(QTextDocument *doc, const QString &html) {
  QJsonArray blocks;
  int contentEnd = 0;
  if (!decodeGuidanceMetadata(html, &blocks, &contentEnd))
    return false;
  doc->setHtml(html.left(contentEnd));
  for (const auto &entry : blocks) {
    auto meta = entry.toObject();
    auto b = doc->findBlockByNumber(meta["block"].toInt());
    if (!b.isValid())
      continue;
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
      if (range.size() < 2)
        continue;
      const qint64 start = range.at(0).toInt(), length = range.at(1).toInt();
      if (start < 0 || length < 1 || start + length > b.length() - 1)
        continue;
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
      if (range.size() < 3)
        continue;
      const qint64 start = range.at(0).toInt();
      if (start < 0 || start > b.length() - 2)
        continue;
      c.setPosition(b.position() + int(start));
      c.setPosition(c.position() + 1, QTextCursor::KeepAnchor);
      auto imageFormat = c.charFormat();
      if (!imageFormat.isImageFormat())
        continue;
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
      if (range.size() < 4)
        continue;
      const qint64 start = range.at(0).toInt(), length = range.at(1).toInt();
      if (start < 0 || length < 1 || start + length > b.length() - 1)
        continue;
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
  return true;
}
} // namespace RichDocument
