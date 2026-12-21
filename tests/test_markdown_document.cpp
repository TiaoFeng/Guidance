#include "test_support.h"
#include <QAbstractTextDocumentLayout>
#include <QPainter>
#include <QtTest>

class MarkdownDocumentTests : public QObject {
  Q_OBJECT

private slots:
  void malformedRichMetadataDoesNotCrash() {
    QTextDocument doc;
    const QJsonArray blocks = {
        QJsonObject{{"block", 0}, {"inline", QJsonArray{QJsonArray{0}}},
                    {"images", QJsonArray{QJsonArray{0, "assets/x.png"}}},
                    {"fontQueues", QJsonArray{QJsonArray{0, 1}}}},
        QJsonObject{{"block", 0},
                    {"inline", QJsonArray{QJsonArray{-5, 999999999}}},
                    {"images", QJsonArray{QJsonArray{99999, "a", 0.0}}},
                    {"fontQueues",
                     QJsonArray{QJsonArray{0, 999999999, QJsonArray{"X"},
                                           ""}}}}};
    const QString html =
        "<p>hello</p>\n<!--Guidance:" +
        QJsonDocument(blocks).toJson(QJsonDocument::Compact).toBase64() +
        "-->";
    QVERIFY(RichDocument::read(&doc, html));
    QCOMPARE(doc.toPlainText().trimmed(), QStringLiteral("hello"));
  }



  void malformedTableSizesDoNotCrash() {
    QTextDocument doc;
    Markdown::read(&doc, "# T\n\n| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                         "<!--guidance-tables:[[]]-->\n");
    QCOMPARE(Markdown::tables(&doc).size(), 1);

    QTextDocument empty;
    Markdown::read(&empty, "| A |\n|---|\n| 1 |\n\n"
                           "<!--guidance-tables:[]-->\n");
    QCOMPARE(Markdown::tables(&empty).size(), 1);
  }



  void nonAssetImagesAreStripped() {
    QTextDocument doc;
    Markdown::read(&doc, "![x](/etc/passwd.png)\n\n![y](assets/ok.png)\n\n"
                         "![z](assets/../secret.png)\n");
    int images = 0;
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        if (it.fragment().charFormat().isImageFormat())
          ++images;
    QCOMPARE(images, 1);
  }



  void invalidImageNamesAreStrippedFromDocument() {
    // Names containing '&', spaces, parent traversal or absolute
    // paths must not survive as image fragments, whatever entry
    // point produced them (Markdown, HTML or programmatic insert).
    QTextDocument doc;
    QTextCursor cursor(&doc);
    const QStringList invalid = {
        QStringLiteral("assets/a&b-desktop/secret.png"),
        QStringLiteral("/home/user/secret image.png"),
        QStringLiteral("assets/../secret.png"),
        QStringLiteral("C:\\secret.png"),
        QStringLiteral("assets/a b/../../secret.png")};
    for (const QString &name : invalid) {
      QTextImageFormat format;
      format.setName(name);
      cursor.insertImage(format);
      cursor.insertText(QStringLiteral(" "));
    }
    QTextImageFormat valid;
    valid.setName(QStringLiteral("assets/ok.png"));
    cursor.insertImage(valid);
    const auto removed = Markdown::stripInvalidImages(&doc);
    QCOMPARE(removed.size(), invalid.size());
    int images = 0;
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (!format.isImageFormat())
          continue;
        ++images;
        QCOMPARE(format.toImageFormat().name(),
                 QStringLiteral("assets/ok.png"));
      }
    QCOMPARE(images, 1);
  }



  void exportCloneDropsInvalidImagePaths() {
    // The export path clones the document and strips invalid images
    // before serializing; neither Markdown nor HTML output may then
    // contain the original local paths.
    QTextDocument doc;
    QTextCursor cursor(&doc);
    for (const QString &name :
         {QStringLiteral("/srv/private/a&b.png"),
          QStringLiteral("/srv/private/has space.png")}) {
      QTextImageFormat format;
      format.setName(name);
      cursor.insertImage(format);
      cursor.insertText(QStringLiteral(" "));
    }
    QTextImageFormat valid;
    valid.setName(QStringLiteral("assets/ok.png"));
    cursor.insertImage(valid);

    std::unique_ptr<QTextDocument> cleaned(doc.clone());
    Markdown::stripInvalidImages(cleaned.get());
    const QString markdown = Markdown::write(cleaned.get());
    QVERIFY(!markdown.contains(QStringLiteral("/srv/private")));
    QVERIFY(markdown.contains(QStringLiteral("assets/ok.png")));
    const QString html = cleaned->toHtml();
    QVERIFY(!html.contains(QStringLiteral("/srv/private")));
    QVERIFY(!html.contains(QStringLiteral("a&amp;b")));
  }



  void richMetadataRelocatesByHash() {
    // Recorded block numbers are swapped relative to the parsed HTML
    // (as happens when an HTML round trip renumbers blocks); the
    // text hash must route each entry to its own block.
    QTextDocument reference;
    reference.setHtml(QStringLiteral("<p>alpha</p><p>beta</p>"));
    const QString alphaHash = RichDocument::blockTextHash(
        reference.findBlockByNumber(0));
    const QString betaHash = RichDocument::blockTextHash(
        reference.findBlockByNumber(1));
    QJsonObject alphaMeta;
    alphaMeta["block"] = 1;
    alphaMeta["text"] = alphaHash;
    alphaMeta["heading"] = 3;
    QJsonObject betaMeta;
    betaMeta["block"] = 0;
    betaMeta["text"] = betaHash;
    betaMeta["heading"] = 2;
    QJsonArray blocks;
    blocks << alphaMeta << betaMeta;
    const QString rich = QStringLiteral("<p>alpha</p><p>beta</p>"
                                        "\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    QTextDocument doc;
    QVERIFY(RichDocument::read(&doc, rich));
    QCOMPARE(doc.findBlockByNumber(0).blockFormat().headingLevel(), 3);
    QCOMPARE(doc.findBlockByNumber(1).blockFormat().headingLevel(), 2);
  }



  void richMetadataHashPicksNearestUnusedBlock() {
    // Three identical blocks share one hash. Entries all claim block
    // 2; each must consume a distinct block, nearest first.
    QTextDocument reference;
    reference.setHtml(QStringLiteral("<p>same</p><p>same</p><p>same</p>"));
    const QString hash = RichDocument::blockTextHash(
        reference.findBlockByNumber(0));
    QJsonArray blocks;
    for (int heading = 2; heading <= 4; ++heading) {
      QJsonObject meta;
      meta["block"] = 2;
      meta["text"] = hash;
      meta["heading"] = heading;
      blocks << meta;
    }
    const QString rich =
        QStringLiteral("<p>same</p><p>same</p><p>same</p>"
                       "\n<!--Guidance:") +
        QJsonDocument(blocks).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    QTextDocument doc;
    QVERIFY(RichDocument::read(&doc, rich));
    QCOMPARE(doc.findBlockByNumber(2).blockFormat().headingLevel(), 2);
    QCOMPARE(doc.findBlockByNumber(1).blockFormat().headingLevel(), 3);
    QCOMPARE(doc.findBlockByNumber(0).blockFormat().headingLevel(), 4);
  }



  void richMetadataLegacyWithoutHashStillReadsByNumber() {
    QJsonObject meta;
    meta["block"] = 1;
    meta["heading"] = 2;
    QJsonObject outOfRange;
    outOfRange["block"] = 99;
    outOfRange["heading"] = 5;
    QJsonArray blocks;
    blocks << meta << outOfRange;
    const QString rich = QStringLiteral("<p>alpha</p><p>beta</p>"
                                        "\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    QTextDocument doc;
    QVERIFY(RichDocument::read(&doc, rich));
    QCOMPARE(doc.findBlockByNumber(0).blockFormat().headingLevel(), 0);
    QCOMPARE(doc.findBlockByNumber(1).blockFormat().headingLevel(), 2);
  }



  void richMetadataHashMismatchAndMaliciousRunsAreSkipped() {
    QJsonObject bogus;
    bogus["block"] = 0;
    bogus["text"] = QString(40, QChar('0'));
    bogus["heading"] = 5;
    QJsonArray inlineRuns;
    {
      QJsonArray run;
      run << 1e20 << 2;
      inlineRuns << run;
      QJsonArray stringRun;
      stringRun << QStringLiteral("0") << 2;
      inlineRuns << stringRun;
      QJsonArray negativeRun;
      negativeRun << 0 << -4;
      inlineRuns << negativeRun;
      QJsonArray truncated;
      truncated << 0;
      inlineRuns << truncated;
      QJsonArray hugeRun;
      hugeRun << 2 << 999999999;
      inlineRuns << hugeRun;
      QJsonArray fractionStart;
      fractionStart << 0.5 << 2;
      inlineRuns << fractionStart;
      QJsonArray fractionLength;
      fractionLength << 0 << 1.9;
      inlineRuns << fractionLength;
    }
    QJsonArray imageRuns;
    {
      QJsonArray run;
      run << 1e20 << QStringLiteral("assets/x.png") << 0.0;
      imageRuns << run;
      QJsonArray negativeRun;
      negativeRun << -1 << QStringLiteral("assets/x.png") << 0.0;
      imageRuns << negativeRun;
      QJsonArray truncated;
      truncated << 0;
      imageRuns << truncated;
      QJsonArray fractionRun;
      fractionRun << 0.5 << QStringLiteral("assets/x.png") << 0.0;
      imageRuns << fractionRun;
    }
    QJsonArray fontRuns;
    {
      QJsonArray truncated;
      truncated << 0 << 2;
      fontRuns << truncated;
      QJsonArray hugeRun;
      hugeRun << 1e20 << 1 << QJsonArray{QStringLiteral("X")}
              << QStringLiteral("");
      fontRuns << hugeRun;
      QJsonArray stringRun;
      stringRun << QStringLiteral("0") << 1 << QJsonArray()
                << QStringLiteral("");
      fontRuns << stringRun;
      QJsonArray fractionRun;
      fractionRun << 0.5 << 1.5 << QJsonArray{QStringLiteral("X")}
                  << QStringLiteral("");
      fontRuns << fractionRun;
    }
    QJsonObject meta;
    meta["block"] = 1;
    meta["heading"] = 2;
    meta["inline"] = inlineRuns;
    meta["images"] = imageRuns;
    meta["fontQueues"] = fontRuns;
    QJsonArray blocks;
    blocks << bogus << meta;
    const QString rich = QStringLiteral("<p>alpha</p><p>beta gamma</p>"
                                        "\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    QTextDocument doc;
    QVERIFY(RichDocument::read(&doc, rich));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("beta gamma")));
    // Hash matching nothing: entry skipped, not applied to block 0.
    QCOMPARE(doc.findBlockByNumber(0).blockFormat().headingLevel(), 0);
    // The valid entry applies; every malformed run inside it is
    // skipped without marking any text as inline code.
    QCOMPARE(doc.findBlockByNumber(1).blockFormat().headingLevel(), 2);
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        QVERIFY(!it.fragment().charFormat().fontFixedPitch());
        QVERIFY(!it.fragment().charFormat().isImageFormat());
        QVERIFY(!it.fragment().charFormat().hasProperty(FontMeta::Queue));
      }
  }



  void richReadStripsInvalidImages() {
    const QString rich =
        QStringLiteral("<p>hi</p><p><img "
                       "src=\"https://example.com/a.png\"></p>"
                       "\n<!--Guidance:") +
        QJsonDocument(QJsonArray{}).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    GuidanceDocument doc;
    QVERIFY(RichDocument::read(&doc, rich));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("hi")));
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        QVERIFY(!it.fragment().charFormat().isImageFormat());
  }



  void richWriteReadRoundTripKeepsHashAndHeading() {
    QTextDocument doc;
    doc.setPlainText(QStringLiteral("alpha\nbeta\n"));
    QTextCursor cursor(&doc);
    cursor.setPosition(doc.findBlockByNumber(1).position());
    QTextBlockFormat format;
    format.setHeadingLevel(2);
    cursor.setBlockFormat(format);

    const QString rich = RichDocument::write(&doc);
    QJsonArray blocks;
    QVERIFY(RichDocument::decodeGuidanceMetadata(rich, &blocks));
    QCOMPARE(blocks.size(), 1);
    QVERIFY(blocks.at(0).toObject().contains("text"));
    QCOMPARE(blocks.at(0).toObject()["block"].toInt(), 1);

    QTextDocument restored;
    QVERIFY(RichDocument::read(&restored, rich));
    QCOMPARE(restored.findBlockByNumber(1).blockFormat().headingLevel(), 2);
    QVERIFY(restored.toPlainText().contains(QStringLiteral("alpha")));
    QVERIFY(restored.toPlainText().contains(QStringLiteral("beta")));
  }



  void richWhitespaceHeavyRoundTripPreservesTextAndMetadata() {
    auto roundTrip = [](QTextDocument &doc, QTextDocument &out) {
      const QString rich = RichDocument::write(&doc);
      return RichDocument::read(&out, rich);
    };
    // Repeated spaces, tabs, leading/trailing spaces and
    // whitespace-only lines in plain paragraphs.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("a   b\t\tc\n  leading\ntrailing   \n"
                                      "   \n\ttab lead\n"));
      QTextDocument restored;
      QVERIFY(roundTrip(doc, restored));
      QCOMPARE(restored.toPlainText(), doc.toPlainText());
      QCOMPARE(restored.blockCount(), doc.blockCount());
      for (int i = 0; i < doc.blockCount(); ++i)
        QCOMPARE(restored.findBlockByNumber(i).text(),
                 doc.findBlockByNumber(i).text());
      // A second cycle is a fixed point as well.
      QTextDocument again;
      QVERIFY(roundTrip(restored, again));
      QCOMPARE(again.toPlainText(), doc.toPlainText());
    }
    // Soft line breaks (U+2028) inside one block, with spaces and a
    // tab around them.
    {
      QTextDocument doc;
      QTextCursor cursor(&doc);
      cursor.insertText(
          QStringLiteral("x\u2028  ind\ty  \u2028\u2028z"));
      QTextDocument restored;
      QVERIFY(roundTrip(doc, restored));
      QCOMPARE(restored.blockCount(), 1);
      QCOMPARE(restored.begin().text(), doc.begin().text());
      QCOMPARE(restored.toPlainText(), doc.toPlainText());
    }
    // Leading spaces, tabs and trailing spaces inside a code block.
    {
      QTextDocument doc;
      Markdown::read(&doc, "```cpp\n  int   x\t= 1;  \n\tTabbed  \n```\n");
      QVERIFY(!doc.begin().text().isEmpty());
      QTextDocument restored;
      QVERIFY(roundTrip(doc, restored));
      QCOMPARE(restored.toPlainText(), doc.toPlainText());
      QCOMPARE(restored.blockCount(), doc.blockCount());
      for (auto b = restored.begin(); b.isValid(); b = b.next())
        QVERIFY(Markdown::code(b));
    }
    // Metadata (heading and an inline-code run sitting on the
    // spaces) must still land on the right characters after the
    // round trip: block hashes and run offsets are computed over
    // the whitespace-heavy text.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("head   ing  x\nbody  text\n"));
      QTextCursor cursor(&doc);
      cursor.setPosition(0);
      QTextBlockFormat heading;
      heading.setHeadingLevel(2);
      cursor.setBlockFormat(heading);
      cursor.setPosition(4);
      cursor.setPosition(11, QTextCursor::KeepAnchor);
      QTextCharFormat code;
      code.setFontFixedPitch(true);
      code.setFontFamilies({QStringLiteral("Courier New")});
      cursor.setCharFormat(code);
      QTextDocument restored;
      QVERIFY(roundTrip(doc, restored));
      QCOMPARE(restored.toPlainText(), doc.toPlainText());
      QCOMPARE(restored.findBlockByNumber(0).blockFormat().headingLevel(), 2);
      const int base = restored.findBlockByNumber(0).position();
      QVERIFY(charFormatAt(&restored, base + 4).fontFixedPitch());
      QVERIFY(charFormatAt(&restored, base + 10).fontFixedPitch());
      QVERIFY(!charFormatAt(&restored, base + 0).fontFixedPitch());
      QVERIFY(!charFormatAt(&restored, base + 12).fontFixedPitch());
      QVERIFY(!charFormatAt(&restored, base + 12).hasProperty(
          InlineMeta::FamilySet));
    }
    // Whitespace inside table cells.
    {
      QTextDocument doc;
      Markdown::read(&doc, "| A  B | C |\n|---|---|\n|  1\t2  | 3 |\n");
      QTextDocument restored;
      QVERIFY(roundTrip(doc, restored));
      QCOMPARE(restored.toPlainText(), doc.toPlainText());
      QCOMPARE(Markdown::tables(&restored).size(),
               Markdown::tables(&doc).size());
    }
    // The stored body carries whitespace preservation itself.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("  spaced  \n"));
      QVERIFY(RichDocument::write(&doc)
                  .contains(QStringLiteral("<body style=\"white-space: "
                                           "pre-wrap;\">")));
    }
  }



  void richSkippedMetadataIsCountedAndReported() {
    // A clean round trip skips nothing.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("alpha\nbeta\n"));
      QTextCursor cursor(&doc);
      cursor.setPosition(doc.findBlockByNumber(1).position());
      QTextBlockFormat format;
      format.setHeadingLevel(2);
      cursor.setBlockFormat(format);
      QTextDocument restored;
      int skipped = -1;
      QVERIFY(RichDocument::read(&restored, RichDocument::write(&doc),
                                 &skipped));
      QCOMPARE(skipped, 0);
      QCOMPARE(restored.findBlockByNumber(1).blockFormat().headingLevel(), 2);
    }
    // One unmatched entry plus six malformed runs: every skip is
    // counted, a warning names the total, and no skipped run is
    // applied anywhere.
    QJsonObject bogus;
    bogus["block"] = 0;
    bogus["text"] = QString(40, QChar('0'));
    bogus["heading"] = 5;
    QJsonObject meta;
    meta["block"] = 1;
    meta["heading"] = 2;
    meta["inline"] = QJsonArray{QJsonArray{0}, QJsonArray{0.5, 2},
                                QJsonArray{0, 9999}};
    meta["images"] = QJsonArray{QJsonArray{0},
                                QJsonArray{-1, QStringLiteral("assets/x.png"),
                                           0.0}};
    {
      QJsonArray fontRuns;
      fontRuns << QJsonArray{0, 1};
      meta["fontQueues"] = fontRuns;
    }
    QJsonArray blocks{bogus, meta};
    const QString rich = QStringLiteral("<p>alpha</p><p>beta gamma</p>"
                                        "\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    static QStringList captured;
    captured.clear();
    const auto previous = qInstallMessageHandler(
        [](QtMsgType, const QMessageLogContext &, const QString &message) {
          captured << message;
        });
    QTextDocument doc;
    int skipped = -1;
    const bool ok = RichDocument::read(&doc, rich, &skipped);
    qInstallMessageHandler(previous);
    QVERIFY(ok);
    QCOMPARE(skipped, 7);
    bool reported = false;
    for (const QString &message : captured)
      if (message.contains(QStringLiteral("skipped 7")))
        reported = true;
    QVERIFY(reported);
    QCOMPARE(doc.findBlockByNumber(0).blockFormat().headingLevel(), 0);
    QCOMPARE(doc.findBlockByNumber(1).blockFormat().headingLevel(), 2);
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        QVERIFY(!it.fragment().charFormat().fontFixedPitch());
        QVERIFY(!it.fragment().charFormat().isImageFormat());
        QVERIFY(!it.fragment().charFormat().hasProperty(FontMeta::Queue));
      }
  }



  void richMetadataTruncatedAndOversizedDoNotCrash() {
    // Truncated JSON inside a valid Base64 tail: decodes to no
    // blocks, HTML is applied, no metadata is.
    const QString truncatedJson =
        QStringLiteral("<p>alpha</p>\n<!--Guidance:") +
        QByteArrayLiteral("[{\"block\":0,\"heading\":2").toBase64() +
        QStringLiteral("-->");
    QTextDocument truncated;
    QVERIFY(RichDocument::read(&truncated, truncatedJson));
    QVERIFY(truncated.toPlainText().contains(QStringLiteral("alpha")));
    QCOMPARE(truncated.findBlockByNumber(0).blockFormat().headingLevel(),
             0);
    // Invalid Base64: read refuses and leaves the document untouched.
    QTextDocument untouched;
    untouched.setPlainText(QStringLiteral("keep"));
    QVERIFY(!RichDocument::read(
        &untouched,
        QStringLiteral("<p>alpha</p>\n<!--Guidance:!!!abc-->"
                       )));
    QCOMPARE(untouched.toPlainText(), QStringLiteral("keep"));
    // Oversized encoded tail: refused by the 32 MiB cap, untouched.
    const QString oversized =
        QStringLiteral("<p>alpha</p>\n<!--Guidance:") +
        QString(32 * 1024 * 1024 + 1, QChar('A')) +
        QStringLiteral("-->");
    QVERIFY(!RichDocument::read(&untouched, oversized));
    QCOMPARE(untouched.toPlainText(), QStringLiteral("keep"));
  }



  void richHtmlBaseHrefStaysConfined() {
    // A <base href> in stored/clipboard HTML must not retarget image
    // resolution outside assets/: whatever survives parsing is
    // either the plain assets/ok.png fragment or nothing at all.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(QDir(dir.path()).filePath("assets/ok.png"), "PNG"));
    const QString rich =
        QStringLiteral("<base href=\"https://example.com/evil/\">"
                       "<p>hi</p><p><img src=\"assets/ok.png\"></p>"
                       "\n<!--Guidance:") +
        QJsonDocument(QJsonArray{}).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    GuidanceDocument doc;
    doc.setBaseUrl(QUrl::fromLocalFile(dir.path() + "/"));
    QVERIFY(RichDocument::read(&doc, rich));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("hi")));
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (!format.isImageFormat())
          continue;
        QCOMPARE(format.toImageFormat().name(),
                 QStringLiteral("assets/ok.png"));
      }
    QVERIFY(!doc.loadResource(QTextDocument::ImageResource,
                              QUrl(QStringLiteral("https://example.com/"
                                                  "evil/assets/ok.png")))
                 .isValid());
  }



  void richMetadataExtremeValuesAreRejected() {
    // Every bound read() enforces, in one document: out-of-range
    // block fields discard their whole entry; malformed run
    // fields discard only their run; an out-of-range wanted
    // display size is dropped without discarding the image run.
    // Valid neighbours in the same document must still apply.
    const QString img =
        QStringLiteral("<p><img src=\"assets/ok.png\" width=\"100\" "
                       "height=\"80\"></p>");
    const QString html =
        QStringLiteral("<p>alpha</p><p>beta</p><p>gamma</p><p>delta</p>"
                       "<p>eps</p><p>zeta</p><p>eta</p><p>theta</p>") +
        img + img + img + img +
        QStringLiteral("<p>iota</p><p>kappa</p>") + img + img;
    QJsonObject valid;
    valid["block"] = 5;
    valid["heading"] = 3;
    valid["quote"] = 2;
    valid["task"] = int(QTextBlockFormat::MarkerType::Unchecked);
    valid["code"] = QStringLiteral("cpp");
    QJsonArray blocks;
    const auto oneRun = [](const QJsonArray &run) {
      QJsonArray runs;
      runs.append(run);
      return runs;
    };
    // 0: heading 2e9 -- whole entry discarded (its valid inline
    // run must not apply either).
    blocks.append(QJsonObject{{"block", 0},
                              {"heading", 2000000000},
                              {"inline", oneRun(QJsonArray{0, 2})}});
    // 1: heading 1e9.
    blocks.append(QJsonObject{{"block", 1}, {"heading", 1e9}});
    // 2: quote 1e9.
    blocks.append(QJsonObject{{"block", 2}, {"quote", 1e9}});
    // 3: task 999 (not a MarkerType).
    blocks.append(QJsonObject{{"block", 3}, {"task", 999}});
    // 4: code language breaking out of the fence.
    blocks.append(QJsonObject{
        {"block", 4}, {"code", QStringLiteral("cp`p\nx")}});
    // 5: fully valid block fields.
    blocks.append(valid);
    // 6: inline run with point size 1e308 -- run skipped.
    {
      QJsonArray run{0, 3, true, QStringLiteral("Courier New"), 1e308};
      blocks.append(QJsonObject{
          {"block", 6}, {"inline", oneRun(run)}});
    }
    // 7: valid inline run.
    {
      QJsonArray run{0, 5, true, QStringLiteral("Courier New"), 12.5};
      blocks.append(QJsonObject{
          {"block", 7}, {"inline", oneRun(run)}});
    }
    // 8: image run with rotation 1e308 -- run skipped.
    {
      QJsonArray run{0, QStringLiteral("assets/ok.png"), 1e308};
      blocks.append(QJsonObject{{"block", 8}, {"images", oneRun(run)}});
    }
    // 9: image run whose original escapes assets/ -- run skipped.
    {
      QJsonArray run{0, QStringLiteral("../evil.png"), 0.0};
      blocks.append(QJsonObject{{"block", 9}, {"images", oneRun(run)}});
    }
    // 10: valid original/rotation, wanted width 1e308 -- wanted
    // pair dropped, the rest of the run applies.
    {
      QJsonArray run{0, QStringLiteral("assets/ok.png"), 45.0, 1e308, 80.0};
      blocks.append(QJsonObject{{"block", 10}, {"images", oneRun(run)}});
    }
    // 11: valid wanted pair.
    {
      QJsonArray run{0, QStringLiteral("assets/ok.png"), 0.0, 200.0, 100.0};
      blocks.append(QJsonObject{{"block", 11}, {"images", oneRun(run)}});
    }
    // 12: font queue over the length cap -- run skipped.
    {
      QJsonArray queue;
      for (int i = 0; i < RichDocument::kMaxFontQueueLength + 1; ++i)
        queue.append(QStringLiteral("F"));
      QJsonArray run{0, 4, queue, QStringLiteral("")};
      blocks.append(
          QJsonObject{{"block", 12}, {"fontQueues", oneRun(run)}});
    }
    // 13: valid font queue run.
    {
      QJsonArray run{0, 5, QJsonArray{QStringLiteral("Serif")},
                     QStringLiteral("Sans")};
      blocks.append(
          QJsonObject{{"block", 13}, {"fontQueues", oneRun(run)}});
    }
    // 14: wanted pair within the dimension bound but over the
    // pixel ceiling (16384x16384) -- dropped like any other
    // out-of-bounds pair, run still applies.
    {
      QJsonArray run{0, QStringLiteral("assets/ok.png"), 0.0, 16384.0,
                     16384.0};
      blocks.append(QJsonObject{{"block", 14}, {"images", oneRun(run)}});
    }
    // 15: wanted pair at the edge of both bounds -- kept.
    {
      QJsonArray run{0, QStringLiteral("assets/ok.png"), 0.0, 16383.0, 1.0};
      blocks.append(QJsonObject{{"block", 15}, {"images", oneRun(run)}});
    }
    const QString rich =
        html + QStringLiteral("\n<!--Guidance:") +
        QJsonDocument(blocks).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    QTextDocument doc;
    int skipped = -1;
    QVERIFY(RichDocument::read(&doc, rich, &skipped));
    // 5 bad block entries + point-size run + 2 bad image runs +
    // oversized font queue.
    QCOMPARE(skipped, 9);
    for (int n = 0; n < 5; ++n) {
      QCOMPARE(doc.findBlockByNumber(n).blockFormat().headingLevel(), 0);
      QVERIFY(!Markdown::code(doc.findBlockByNumber(n)));
    }
    // Block 0's inline run died with its entry.
    QVERIFY(!charFormatAt(&doc, doc.findBlockByNumber(0).position())
                 .fontFixedPitch());
    // The valid block applies fully.
    const auto zeta = doc.findBlockByNumber(5);
    QCOMPARE(zeta.blockFormat().headingLevel(), 3);
    QCOMPARE(zeta.blockFormat().intProperty(QTextFormat::BlockQuoteLevel),
             2);
    QCOMPARE(zeta.blockFormat().marker(),
             QTextBlockFormat::MarkerType::Unchecked);
    QVERIFY(Markdown::code(zeta));
    // Point-size run skipped; its neighbour applied.
    QVERIFY(!charFormatAt(&doc, doc.findBlockByNumber(6).position())
                 .fontFixedPitch());
    const auto etaFormat =
        charFormatAt(&doc, doc.findBlockByNumber(7).position());
    QVERIFY(etaFormat.fontFixedPitch());
    QCOMPARE(etaFormat.property(InlineMeta::PointSize).toDouble(), 12.5);
    // Image runs: 8 and 9 carry nothing; 10 keeps original and
    // rotation but no wanted size; 11 keeps the wanted pair.
    const auto imageFormatAt = [&doc](int blockNumber) {
      for (auto it = doc.findBlockByNumber(blockNumber).begin();
           !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (format.isImageFormat())
          return format;
      }
      return QTextCharFormat();
    };
    QVERIFY(!imageFormatAt(8).hasProperty(ImageMeta::Rotation));
    QVERIFY(!imageFormatAt(8).hasProperty(ImageMeta::Original));
    QVERIFY(!imageFormatAt(9).hasProperty(ImageMeta::Original));
    QCOMPARE(imageFormatAt(10).property(ImageMeta::Original).toString(),
             QStringLiteral("assets/ok.png"));
    QCOMPARE(imageFormatAt(10).property(ImageMeta::Rotation).toDouble(),
             45.0);
    QVERIFY(!imageFormatAt(10).hasProperty(ImageMeta::WantedWidth));
    QVERIFY(!imageFormatAt(10).hasProperty(ImageMeta::WantedHeight));
    QCOMPARE(imageFormatAt(11).property(ImageMeta::WantedWidth).toDouble(),
             200.0);
    QCOMPARE(imageFormatAt(11).property(ImageMeta::WantedHeight).toDouble(),
             100.0);
    // Pixel-product bound: 16384x16384 exceeds the shared ceiling
    // even though each dimension is within bounds.
    QVERIFY(imageFormatAt(14).hasProperty(ImageMeta::Original));
    QVERIFY(!imageFormatAt(14).hasProperty(ImageMeta::WantedWidth));
    QCOMPARE(imageFormatAt(15).property(ImageMeta::WantedWidth).toDouble(),
             16383.0);
    QCOMPARE(imageFormatAt(15).property(ImageMeta::WantedHeight).toDouble(),
             1.0);
    // Font queues: oversized skipped, valid applied.
    QVERIFY(!charFormatAt(&doc, doc.findBlockByNumber(12).position())
                 .hasProperty(FontMeta::Queue));
    QCOMPARE(charFormatAt(&doc, doc.findBlockByNumber(13).position())
                 .property(FontMeta::Queue)
                 .toStringList(),
             QStringList{QStringLiteral("Serif")});
  }



  void richPointSizeZeroSentinelRoundTrips() {
    // PointSize 0 is the writer's "unset" sentinel (a format
    // without an explicit size): it must survive a write/read
    // round trip as a valid run, not be skipped.
    QTextDocument doc;
    doc.setPlainText(QStringLiteral("alpha beta\n"));
    QTextCursor cursor(&doc);
    cursor.setPosition(0);
    cursor.setPosition(5, QTextCursor::KeepAnchor);
    QTextCharFormat code;
    code.setFontFixedPitch(true);
    code.setProperty(InlineMeta::FamilySet, true);
    code.setProperty(InlineMeta::Family, QStringLiteral("Courier New"));
    code.setProperty(InlineMeta::PointSize, 0.0);
    cursor.mergeCharFormat(code);
    QTextDocument restored;
    int skipped = -1;
    QVERIFY(RichDocument::read(&restored, RichDocument::write(&doc),
                               &skipped));
    QCOMPARE(skipped, 0);
    const auto format =
        charFormatAt(&restored, restored.findBlockByNumber(0).position());
    QVERIFY(format.fontFixedPitch());
    QVERIFY(format.hasProperty(InlineMeta::FamilySet));
    QCOMPARE(format.property(InlineMeta::Family).toString(),
             QStringLiteral("Courier New"));
    QVERIFY(format.hasProperty(InlineMeta::PointSize));
    QCOMPARE(format.property(InlineMeta::PointSize).toDouble(), 0.0);
  }



  void richWriteOmitsWantedSizeFromMetadata() {
    // Derived display sizes stay out of saved files: the rich
    // metadata tail carries no wanted pair (the HTML carries the
    // restored original size instead), and a reload recreates
    // no wanted properties from it.
    QTextDocument doc;
    QTextCursor cursor(&doc);
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/ok.png"));
    // Fitted display size on the fragment, original size wanted:
    format.setWidth(100);
    format.setHeight(50);
    format.setProperty(ImageMeta::Original,
                       QStringLiteral("assets/ok.png"));
    format.setProperty(ImageMeta::WantedWidth, 300.0);
    format.setProperty(ImageMeta::WantedHeight, 200.0);
    cursor.insertImage(format);
    const QString rich = RichDocument::write(&doc);
    QJsonArray blocks;
    QVERIFY(RichDocument::decodeGuidanceMetadata(rich, &blocks));
    int runs = 0;
    for (const auto &entry : blocks)
      for (const auto &run : entry.toObject()["images"].toArray()) {
        ++runs;
        QCOMPARE(run.toArray().size(), 3);
      }
    QCOMPARE(runs, 1);
    QTextDocument restored;
    QVERIFY(RichDocument::read(&restored, rich));
    const auto restoredFormat =
        charFormatAt(&restored, restored.findBlockByNumber(0).position())
            .toImageFormat();
    QVERIFY(restoredFormat.isImageFormat());
    QCOMPARE(restoredFormat.width(), 300.0);
    QVERIFY(!restoredFormat.hasProperty(ImageMeta::WantedWidth));
  }



  void markdownWriteIgnoresOutOfBoundsWantedSize() {
    // The wanted size wins only within the shared bounds:
    // 16384x16384 passes a dimension-only check but exceeds the
    // pixel ceiling, so the Markdown destination falls back to
    // the fragment's own size.
    QTextDocument doc;
    QTextCursor cursor(&doc);
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/ok.png"));
    format.setWidth(100);
    format.setHeight(80);
    format.setProperty(ImageMeta::WantedWidth, 16384.0);
    format.setProperty(ImageMeta::WantedHeight, 16384.0);
    cursor.insertImage(format);
    const QString markdown = Markdown::write(&doc);
    QVERIFY(markdown.contains(QStringLiteral("|100x80]")));
    QVERIFY(!markdown.contains(QStringLiteral("16384")));
  }



  void richWriteNormalizesIllegalOriginalMarkerAndRotation() {
    // Programmatically constructed values the reader would
    // reject are normalized on write: an out-of-assets original
    // degrades to empty, an insane rotation to 0, and a marker
    // outside the enum is omitted -- the block and run survive.
    QTextDocument doc;
    QTextCursor cursor(&doc);
    QTextBlockFormat blockFormat;
    blockFormat.setMarker(
        static_cast<QTextBlockFormat::MarkerType>(999));
    cursor.setBlockFormat(blockFormat);
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/ok.png"));
    format.setWidth(100);
    format.setHeight(80);
    format.setProperty(ImageMeta::Original,
                       QStringLiteral("../evil.png"));
    format.setProperty(ImageMeta::Rotation, 1e308);
    cursor.insertImage(format);
    const QString rich = RichDocument::write(&doc);
    QJsonArray blocks;
    QVERIFY(RichDocument::decodeGuidanceMetadata(rich, &blocks));
    QCOMPARE(blocks.size(), 1);
    const QJsonObject entry = blocks.at(0).toObject();
    QVERIFY(!entry.contains(QStringLiteral("task")));
    const QJsonArray runs = entry["images"].toArray();
    QCOMPARE(runs.size(), 1);
    QCOMPARE(runs.at(0).toArray().at(1).toString(), QString());
    QCOMPARE(runs.at(0).toArray().at(2).toDouble(), 0.0);
    QTextDocument restored;
    int skipped = -1;
    QVERIFY(RichDocument::read(&restored, rich, &skipped));
    QCOMPARE(skipped, 0);
    QCOMPARE(restored.findBlockByNumber(0).blockFormat().marker(),
             QTextBlockFormat::MarkerType::NoMarker);
  }



  void malformedTableMetadataDoesNotCrash() {
    // Two tables but a short, partly malformed sizes comment: fewer
    // widths than columns, non-array entries and wild numbers. The
    // tables parse with bounded/default layout and intact cells.
    QTextDocument doc;
    Markdown::read(&doc,
                   "| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                   "| C |\n|---|\n| 3 |\n\n"
                   "<!--guidance-tables:[[5],[999999,\"wide\",null,-3],7]"
                   "-->\n");
    const auto tables = Markdown::tables(&doc);
    QCOMPARE(tables.size(), 2);
    QCOMPARE(tables.at(0)->rows(), 2);
    QCOMPARE(tables.at(0)->columns(), 2);
    QCOMPARE(tables.at(0)->format().headerRowCount(), 1);
    // Headless read without a caller brush uses the gray default.
    QCOMPARE(tables.at(0)->format().borderBrush().color(),
             QColor(Qt::gray));
    QCOMPARE(tables.at(1)->rows(), 2);
    QCOMPARE(tables.at(1)->columns(), 1);
    for (int w : Markdown::widths(tables.at(0)))
      QVERIFY(w >= 0 && w <= 4000);
    QVERIFY(doc.toPlainText().contains(QStringLiteral("1")));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("3")));

    // Header-only table with no sizes entry at all.
    QTextDocument headerOnly;
    Markdown::read(&headerOnly, "| A | B |\n|---|---|\n\n"
                                "<!--guidance-tables:[]-->\n");
    const auto headerTables = Markdown::tables(&headerOnly);
    QCOMPARE(headerTables.size(), 1);
    QCOMPARE(headerTables.at(0)->columns(), 2);
    QCOMPARE(headerTables.at(0)->format().headerRowCount(), 1);
  }



  void markdownImageDestinationsRoundTrip() {
    auto imageNames = [](QTextDocument *doc) {
      QStringList names;
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        for (auto it = b.begin(); !it.atEnd(); ++it) {
          const auto format = it.fragment().charFormat();
          if (format.isImageFormat())
            names << format.toImageFormat().name();
        }
      return names;
    };
    auto docWithImage = [](const QString &name) {
      auto doc = std::unique_ptr<QTextDocument>(new QTextDocument);
      QTextCursor cursor(doc.get());
      QTextImageFormat format;
      format.setName(name);
      format.setProperty(QTextFormat::ImageAltText, QStringLiteral("x"));
      format.setWidth(42);
      cursor.insertImage(format);
      return doc;
    };

    const QStringList names = {
        QStringLiteral("assets/plain.png"),
        QStringLiteral("assets/a b.png"),
        QStringLiteral("assets/a(b).png"),
        QStringLiteral("assets/a&b.png"),
        QStringLiteral("assets/照片.png"),
        QStringLiteral("assets/a b(c)&照片.png"),
        QStringLiteral("assets/a<b>.png"),
        QStringLiteral("assets/a%20b.png"),
    };
    for (const QString &name : names) {
      const auto doc = docWithImage(name);
      const QString written = Markdown::write(doc.get());
      QTextDocument back;
      Markdown::read(&back, written);
      QCOMPARE(imageNames(&back), QStringList{name});
      // The |42 size comment in the alt text still parses.
      double width = 0;
      for (auto b = back.begin(); b.isValid(); b = b.next())
        for (auto it = b.begin(); !it.atEnd(); ++it)
          if (it.fragment().charFormat().isImageFormat())
            width = it.fragment().charFormat().toImageFormat().width();
      QCOMPARE(width, 42.0);
    }

    // Simple names keep the historical plain form; spaces and
    // parentheses use angle brackets; '&' and non-ASCII stay raw.
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/plain.png")).get())
                .contains(QStringLiteral("![x|42](assets/plain.png)")));
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/a b.png")).get())
                .contains(QStringLiteral("](<assets/a b.png>)")));
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/a(b).png")).get())
                .contains(QStringLiteral("](<assets/a(b).png>)")));
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/a&b.png")).get())
                .contains(QStringLiteral("](assets/a&b.png)")));
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/照片.png")).get())
                .contains(QStringLiteral("](assets/照片.png)")));
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/a<b>.png")).get())
                .contains(QStringLiteral("](assets/a%3Cb%3E.png)")));
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/a%20b.png")).get())
                .contains(QStringLiteral("](assets/a%2520b.png)")));

    // Percent escapes decode; angle destinations still read, and literal
    // percent characters are written as %25 so they round-trip.
    auto readOne = [&imageNames](const QString &source) {
      QTextDocument doc;
      Markdown::read(&doc, source + QStringLiteral("\n"));
      return imageNames(&doc);
    };
    QCOMPARE(readOne(QStringLiteral("![x|42](assets/a%20b.png)")),
             QStringList{QStringLiteral("assets/a b.png")});
    QCOMPARE(readOne(QStringLiteral("![x|42](assets/a%2520b.png)")),
             QStringList{QStringLiteral("assets/a%20b.png")});
    QCOMPARE(readOne(QStringLiteral("![x](<assets/a b.png>)")),
             QStringList{QStringLiteral("assets/a b.png")});
    QCOMPARE(readOne(QStringLiteral("![x](assets/a%3Cb%3E.png)")),
             QStringList{QStringLiteral("assets/a<b>.png")});
    QCOMPARE(readOne(QStringLiteral("![x|7](assets/plain.png)")),
             QStringList{QStringLiteral("assets/plain.png")});
  }


  void markdownWriteDoesNotLeakAutoFamilyFonts() {
    // Derived-only document: span() drops the family, so there are
    // no replacements at all and write() must still take the
    // cleaned-clone path instead of serializing the live document.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("Alpha 中文 tail\n"));
      QTextCursor cursor(&doc);
      cursor.setPosition(0);
      cursor.setPosition(5, QTextCursor::KeepAnchor);
      QTextCharFormat derived;
      derived.setFontFamilies({QStringLiteral("DerivedOnlyFont")});
      derived.setProperty(FontMeta::AutoFamily, true);
      cursor.setCharFormat(derived);
      QVERIFY(Markdown::hasDerivedFontFamilies(&doc));
      const QString written = Markdown::write(&doc);
      QVERIFY(written.contains(QStringLiteral("Alpha")));
      QVERIFY(written.contains(QStringLiteral("中文")));
      QVERIFY(!written.contains(QStringLiteral("DerivedOnlyFont")));
      QVERIFY(!written.contains(QStringLiteral("font-family")));
      // Writing never mutates the live document's derived state.
      QVERIFY(Markdown::hasDerivedFontFamilies(&doc));
    }
    // Mixed document: the derived fragment keeps its explicit
    // color span without the family, and an explicit user family
    // on a neighbouring fragment survives serialization.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("derived explicit\n"));
      QTextCursor cursor(&doc);
      cursor.setPosition(0);
      cursor.setPosition(7, QTextCursor::KeepAnchor);
      QTextCharFormat derived;
      derived.setFontFamilies({QStringLiteral("DerivedMixedFont")});
      derived.setProperty(FontMeta::AutoFamily, true);
      derived.setForeground(QColor(Qt::red));
      cursor.setCharFormat(derived);
      cursor.setPosition(8);
      cursor.setPosition(16, QTextCursor::KeepAnchor);
      QTextCharFormat explicitFormat;
      explicitFormat.setFontFamilies({QStringLiteral("ExplicitSerif")});
      explicitFormat.setForeground(QColor(Qt::blue));
      cursor.setCharFormat(explicitFormat);
      const QString written = Markdown::write(&doc);
      QVERIFY(written.contains(QStringLiteral("derived")));
      QVERIFY(written.contains(QStringLiteral("explicit")));
      QVERIFY(!written.contains(QStringLiteral("DerivedMixedFont")));
      QVERIFY(written.contains(QStringLiteral("color:")));
      QVERIFY(written.contains(QStringLiteral("font-family:ExplicitSerif")));
      QTextDocument restored;
      Markdown::read(&restored, written);
      QVERIFY(restored.toPlainText().contains(QStringLiteral("derived")));
      QVERIFY(restored.toPlainText().contains(QStringLiteral("explicit")));
    }
  }


  void tableConstraintDecodingIsStrictAndWidthsAreBounded() {
    const auto valid = Markdown::decodeConstraints(
        {QStringLiteral("F:100"), QStringLiteral("P:33.5")});
    QCOMPARE(valid.size(), 2);
    QCOMPARE(valid.at(0).type(), QTextLength::FixedLength);
    QCOMPARE(valid.at(0).rawValue(), 100.0);
    QCOMPARE(valid.at(1).type(), QTextLength::PercentageLength);
    QCOMPARE(valid.at(1).rawValue(), 33.5);
    QVERIFY(Markdown::decodeConstraints({}).isEmpty());
    const QStringList malformed = {
        QStringLiteral("X:50"),   QStringLiteral("f:50"),
        QStringLiteral("F:-1"),   QStringLiteral("P:-0.5"),
        QStringLiteral("F:4001"), QStringLiteral("P:101"),
        QStringLiteral("F:1e999"), QStringLiteral("F:"),
        QStringLiteral("F"),      QStringLiteral(":100"),
        QStringLiteral("F:abc"),  QStringLiteral("F100"),
        QStringLiteral("P:1000000000")};
    for (const QString &token : malformed)
      QVERIFY2(Markdown::decodeConstraints({token}).isEmpty(),
               qPrintable(token));
    // One bad token discards the whole list, never a partial one.
    QVERIFY(Markdown::decodeConstraints({QStringLiteral("F:100"),
                                         QStringLiteral("X:1")})
                .isEmpty());
    // Boundary values are accepted.
    QCOMPARE(Markdown::decodeConstraints({QStringLiteral("F:4000"),
                                          QStringLiteral("P:100")})
                 .size(),
             2);

    // Widths built from the accepted range stay in it.
    QCOMPARE(Markdown::encodeConstraints(
                 Markdown::constraintsFromWidths({9999, -3}, 2)),
             QStringList({QStringLiteral("F:4000"),
                          QStringLiteral("P:50")}));

    // Raw fixed lengths far outside the range (as HTML import
    // can produce) clamp to the accepted column range instead of
    // overflowing downstream int sums.
    QTextDocument doc;
    Markdown::read(&doc, "| A | B | C |\n|---|---|---|\n| 1 | 2 | 3 |\n");
    auto *table = Markdown::tables(&doc).at(0);
    const QList<QTextLength> huge{
        QTextLength(QTextLength::FixedLength, 2e9),
        QTextLength(QTextLength::FixedLength, -5.0),
        QTextLength(QTextLength::PercentageLength, 1e9)};
    Markdown::applyConstraints(table, huge);
    QCOMPARE(Markdown::widths(table), QList<int>({4000, 0, 0}));
    Markdown::setOriginalConstraints(table, huge);
    QCOMPARE(Markdown::storedWidths(table), QList<int>({4000, 0, 0}));

    // The fitter itself clamps its inputs the same way.
    const QList<int> fitted =
        Markdown::fitTableWidths({2000000000, 2000000000}, 300);
    QCOMPARE(fitted.size(), 2);
    qint64 fittedSum = 0;
    for (int w : fitted) {
      QVERIFY(w >= 30 && w <= 4000);
      fittedSum += w;
    }
    QCOMPARE(fittedSum, qint64(300));
  }


  void markdownTableSizesAreLimitedToColumnCount() {
    // Thousands of surplus size entries must not change the
    // layout (and, in the reader, are not even iterated over).
    QString extras;
    for (int i = 0; i < 5000; ++i)
      extras += QStringLiteral(",777");
    QTextDocument doc;
    Markdown::read(&doc,
                   "| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                   "<!--guidance-tables:[[5,111,222" +
                       extras + QStringLiteral("]]-->\n"));
    const auto tables = Markdown::tables(&doc);
    QCOMPARE(tables.size(), 1);
    QCOMPARE(Markdown::widths(tables.at(0)), QList<int>({111, 222}));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("1")));
  }


  void richWriteKeepsMetadataWithinEncodedLimit() {
    // 1300 blocks, each carrying a maximal font-queue run: the
    // metadata JSON alone is well over the decoded budget the
    // 32 MiB encoded cap allows. write() must trim trailing
    // entries to fit instead of emitting a tail read() refuses.
    constexpr int blockCount = 1300;
    QString text;
    for (int i = 0; i < blockCount; ++i)
      text += QStringLiteral("x%1\n").arg(i);
    QTextDocument doc;
    doc.setPlainText(text);
    const QString filler(200, QChar('B'));
    for (auto b = doc.begin(); b.isValid(); b = b.next()) {
      const int number = b.blockNumber();
      QStringList queue;
      queue << QStringLiteral("F%1").arg(number).rightJustified(200, QChar('A'));
      for (int i = 1; i < 128; ++i)
        queue << filler;
      QTextCursor cursor(&doc);
      cursor.setPosition(b.position());
      cursor.setPosition(b.position() + qMax(0, b.length() - 1),
                         QTextCursor::KeepAnchor);
      QTextCharFormat format;
      format.setProperty(FontMeta::Queue, queue);
      format.setProperty(FontMeta::English, QString());
      cursor.setCharFormat(format);
    }
    const QString rich = RichDocument::write(&doc);
    const int tailPos = rich.lastIndexOf(QStringLiteral("\n<!--Guidance:"));
    QVERIFY(tailPos >= 0);
    const qsizetype encodedSize =
        rich.size() - tailPos - 14 - 3;
    QVERIFY(encodedSize <= kMaxGuidanceMetadataEncodedSize);
    QJsonArray blocks;
    QVERIFY(RichDocument::decodeGuidanceMetadata(rich, &blocks));
    QVERIFY(!blocks.isEmpty());
    QVERIFY(blocks.size() < blockCount);
    QTextDocument restored;
    int skipped = -1;
    QVERIFY(RichDocument::read(&restored, rich, &skipped));
    QCOMPARE(skipped, 0);
    QCOMPARE(restored.blockCount(), doc.blockCount());
    // The retained head still carries its font queue.
    QVERIFY(charFormatAt(&restored, 0).hasProperty(FontMeta::Queue));
  }


  void markdownWritePlaceholderTokensDoNotCollideWithReplacements() {
    // Token-shaped private-use sequences in the raw text and in
    // an image's alt text must survive write() verbatim: the
    // placeholder prefix is chosen to occur in neither, so the
    // sequential token substitution cannot rewrite replacement
    // text that merely looks like a later token.
    const auto tokenPattern = [](int index) {
      return QString(QChar(0xe000)) + QString::number(index) +
             QChar(0xe002);
    };
    const QString rawPattern = tokenPattern(0);
    const QString altPattern = tokenPattern(1);
    QTextDocument doc;
    QTextCursor cursor(&doc);
    cursor.insertText(QStringLiteral("pre") + rawPattern +
                      QStringLiteral("post "));
    QTextImageFormat image;
    image.setName(QStringLiteral("assets/ok.png"));
    image.setProperty(QTextFormat::ImageAltText, altPattern);
    image.setWidth(10);
    cursor.insertImage(image);
    QTextCharFormat colored;
    colored.setForeground(QColor(Qt::red));
    cursor.insertText(QStringLiteral(" colored"), colored);

    const QString written = Markdown::write(&doc);
    QVERIFY(written.contains(QStringLiteral("pre") + rawPattern +
                             QStringLiteral("post")));
    QVERIFY2(written.contains(QStringLiteral("![") + altPattern +
                               QStringLiteral("|10](assets/ok.png)")),
             qPrintable(written));
    QCOMPARE(written.count(rawPattern), 1);
    QCOMPARE(written.count(altPattern), 1);
    QVERIFY(written.contains(QStringLiteral("color:")));

    QTextDocument restored;
    Markdown::read(&restored, written);
    QVERIFY(restored.toPlainText().contains(rawPattern));
    int images = 0;
    for (auto b = restored.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (!format.isImageFormat())
          continue;
        ++images;
        QCOMPARE(format.toImageFormat().name(),
                 QStringLiteral("assets/ok.png"));
        QVERIFY(format.toImageFormat().stringProperty(
                    QTextFormat::ImageAltText)
                    .contains(altPattern));
      }
    QCOMPARE(images, 1);
  }

  void colorPropertiesRoundTripIndependently() {
    auto setup = [](QTextDocument &doc, bool foreground, bool background) {
      doc.setPlainText(QStringLiteral("both plain\n"));
      QTextCursor cursor(&doc);
      cursor.setPosition(0);
      cursor.setPosition(4, QTextCursor::KeepAnchor);
      QTextCharFormat format;
      if (foreground)
        format.setForeground(QColor("#112233"));
      if (background)
        format.setBackground(QColor("#ffff00"));
      cursor.setCharFormat(format);
    };
    auto clearProperty = [](QTextDocument &doc, int property) {
      QTextCursor cursor(&doc);
      cursor.setPosition(0);
      cursor.setPosition(4, QTextCursor::KeepAnchor);
      QTextCharFormat format = cursor.charFormat();
      format.clearProperty(property);
      cursor.setCharFormat(format);
    };
    auto verify = [](QTextDocument &doc, bool expectForeground,
                     bool expectBackground) {
      QTextDocument markdown;
      Markdown::read(&markdown, Markdown::write(&doc));
      QTextDocument rich;
      QVERIFY(RichDocument::read(&rich, RichDocument::write(&doc)));
      for (QTextDocument *restored : {&markdown, &rich}) {
        const auto format = charFormatAt(restored, 0);
        if (expectForeground) {
          QCOMPARE(format.foreground().color(), QColor("#112233"));
          QCOMPARE(format.foreground().style(), Qt::SolidPattern);
        } else {
          QCOMPARE(format.foreground().style(), Qt::NoBrush);
        }
        if (expectBackground) {
          QCOMPARE(format.background().color(), QColor("#ffff00"));
          QCOMPARE(format.background().style(), Qt::SolidPattern);
        } else {
          QCOMPARE(format.background().style(), Qt::NoBrush);
        }
      }
    };

    {
      QTextDocument doc;
      setup(doc, true, true);
      const QString markdown = Markdown::write(&doc);
      QVERIFY(markdown.contains(QStringLiteral("color:#112233")));
      QVERIFY(markdown.contains(QStringLiteral("background-color:#ffff00")));
      verify(doc, true, true);
    }
    {
      // Removing foreground leaves background intact in both formats.
      QTextDocument doc;
      setup(doc, true, true);
      clearProperty(doc, QTextFormat::ForegroundBrush);
      const QString markdown = Markdown::write(&doc);
      QVERIFY(markdown.contains(QStringLiteral("background-color:#ffff00")));
      QVERIFY(!markdown.contains(QStringLiteral("#112233")));
      QVERIFY(!markdown.contains(QStringLiteral("; color:")));
      verify(doc, false, true);
    }
    {
      // Removing background leaves foreground intact in both formats.
      QTextDocument doc;
      setup(doc, true, true);
      clearProperty(doc, QTextFormat::BackgroundBrush);
      const QString markdown = Markdown::write(&doc);
      QVERIFY(markdown.contains(QStringLiteral("color:#112233")));
      QVERIFY(!markdown.contains(QStringLiteral("background-color")));
      verify(doc, true, false);
    }
  }

  void zoomMetaStripRestoresLogicalBaseSizes() {
    // ZoomMeta helpers keep logical sizes in format properties while
    // display sizes are scaled, and stripZoomState() restores a clean
    // logical clone (and is a pure no-op on an unzoomed document).
    QTextDocument fresh;
    QFont freshFont = fresh.defaultFont();
    if (!(freshFont.pointSizeF() > 0))
      freshFont.setPointSizeF(12.0);
    fresh.setDefaultFont(freshFont);
    QTextCursor freshCursor(&fresh);
    freshCursor.insertText(QStringLiteral("plain "));
    QTextCharFormat explicitFresh;
    explicitFresh.setFontPointSize(20);
    freshCursor.insertText(QStringLiteral("sized"), explicitFresh);
    QTextImageFormat freshImage;
    freshImage.setName(QStringLiteral("assets/ok.png"));
    freshImage.setWidth(80);
    freshImage.setHeight(40);
    freshCursor.insertBlock();
    freshCursor.insertImage(freshImage);
    const QString freshBefore = Markdown::write(&fresh);
    const QString freshRichBefore = RichDocument::write(&fresh);
    ZoomMeta::stripZoomState(&fresh);
    QCOMPARE(Markdown::write(&fresh), freshBefore);
    QCOMPARE(RichDocument::write(&fresh), freshRichBefore);
    QCOMPARE(ZoomMeta::factor(&fresh), 1.0);
    QVERIFY(!ZoomMeta::hasZoomState(&fresh));

    // Build a logically unzoomed document at 12pt with explicit-text,
    // block-char (list marker), zoomed and fitted image metadata.
    QTextDocument doc;
    QFont base = doc.defaultFont();
    base.setPointSizeF(12.0);
    doc.setDefaultFont(base);
    QTextCursor cursor(&doc);
    cursor.insertText(QStringLiteral("plain "));
    QTextCharFormat sized;
    sized.setFontPointSize(24);
    cursor.insertText(QStringLiteral("explicit"), sized);
    cursor.insertBlock();
    cursor.insertBlock();
    QTextImageFormat plainImage;
    plainImage.setName(QStringLiteral("assets/ok.png"));
    plainImage.setProperty(QTextFormat::ImageAltText, QStringLiteral("a"));
    plainImage.setWidth(200);
    plainImage.setHeight(100);
    cursor.insertImage(plainImage);
    cursor.insertBlock();
    QTextImageFormat fittedImage;
    fittedImage.setName(QStringLiteral("assets/ok.png"));
    fittedImage.setProperty(QTextFormat::ImageAltText, QStringLiteral("b"));
    fittedImage.setWidth(400);
    fittedImage.setHeight(200);
    cursor.insertImage(fittedImage);

    const QTextBlock sizedBlock = doc.findBlockByNumber(0);
    const int explicitPos =
        sizedBlock.position() + sizedBlock.text().indexOf(
                                    QStringLiteral("explicit"));
    QCOMPARE(ZoomMeta::basePointSize(charFormatAt(&doc, explicitPos)),
             24.0);
    const double factor = 1.5;
    doc.setProperty("guidanceZoomFactor", factor);
    QFont displayFont = doc.defaultFont();
    displayFont.setPointSizeF(12.0 * factor);
    doc.setDefaultFont(displayFont);
    auto setFormatAt = [&doc](int pos, int length,
                              const QTextCharFormat &format) {
      QTextCursor edit(&doc);
      edit.setPosition(pos);
      edit.setPosition(pos + length, QTextCursor::KeepAnchor);
      edit.setCharFormat(format);
    };
    auto formatAt = [&doc](int pos, int length) {
      QTextCursor read(&doc);
      read.setPosition(pos);
      read.setPosition(pos + length, QTextCursor::KeepAnchor);
      return read.charFormat();
    };
    // Explicit text fragment scaled to 36pt, logical base 24pt.
    auto explicitDisplay = charFormatAt(&doc, explicitPos);
    ZoomMeta::setDisplayPointSize(explicitDisplay, 24.0, factor);
    QCOMPARE(explicitDisplay.fontPointSize(), 36.0);
    QCOMPARE(ZoomMeta::basePointSize(explicitDisplay), 24.0);
    setFormatAt(explicitPos, QStringLiteral("explicit").size(),
                explicitDisplay);
    // Empty block's block char format (list marker) scaled 18 -> 27pt.
    const int emptyBlockPos = doc.findBlockByNumber(1).position();
    QTextBlockFormat listFormat;
    listFormat.setObjectIndex(-1);
    QTextCursor blockCursor(doc.findBlockByNumber(1));
    QTextCharFormat blockChar;
    blockChar.setFontPointSize(18);
    blockCursor.setBlockCharFormat(blockChar);
    auto displayBlock = doc.findBlockByNumber(1).charFormat();
    ZoomMeta::setDisplayPointSize(displayBlock, 18.0, factor);
    QCOMPARE(displayBlock.fontPointSize(), 27.0);
    blockCursor.setBlockCharFormat(displayBlock);
    // Plain 200x100 image scaled to 300x150, logical base remembered.
    const int plainImagePos = doc.findBlockByNumber(2).position();
    auto plainFmt = charFormatAt(&doc, plainImagePos);
    QVERIFY(plainFmt.isImageFormat());
    ZoomMeta::setDisplayImageSize(plainFmt, 200.0, 100.0, factor);
    QCOMPARE(plainFmt.toImageFormat().width(), 300.0);
    QCOMPARE(plainFmt.toImageFormat().height(), 150.0);
    QCOMPARE(ZoomMeta::baseImageWidth(plainFmt), 200.0);
    QCOMPARE(ZoomMeta::baseImageHeight(plainFmt), 100.0);
    setFormatAt(plainImagePos, 1, plainFmt);
    // Fitted 400x200 image: display 100x50, Wanted pair keeps the
    // logical original; a conflicting zoom base must not win.
    const int fittedImagePos = doc.findBlockByNumber(3).position();
    auto fittedFmt = charFormatAt(&doc, fittedImagePos).toImageFormat();
    QVERIFY(fittedFmt.isImageFormat());
    fittedFmt.setWidth(100);
    fittedFmt.setHeight(50);
    fittedFmt.setProperty(ImageMeta::WantedWidth, 400.0);
    fittedFmt.setProperty(ImageMeta::WantedHeight, 200.0);
    fittedFmt.setProperty(ZoomMeta::ImageWidth, 500.0);
    fittedFmt.setProperty(ZoomMeta::ImageHeight, 250.0);
    QCOMPARE(ZoomMeta::baseImageWidth(fittedFmt), 400.0);
    QCOMPARE(ZoomMeta::baseImageHeight(fittedFmt), 200.0);
    setFormatAt(fittedImagePos, 1, fittedFmt);

    // Serializers never leak zoomed display sizes.
    const QString markdown = Markdown::write(&doc);
    QVERIFY2(markdown.contains(QStringLiteral("font-size:24pt")),
             qPrintable(markdown));
    QVERIFY2(!markdown.contains(QStringLiteral("font-size:36")),
             qPrintable(markdown));
    QVERIFY2(markdown.contains(QStringLiteral("|200x100]")),
             qPrintable(markdown));
    QVERIFY2(markdown.contains(QStringLiteral("|400x200]")),
             qPrintable(markdown));
    QVERIFY2(!markdown.contains(QStringLiteral("|300x150]")),
             qPrintable(markdown));
    const QString rich = RichDocument::write(&doc);
    QVERIFY2(rich.contains(QStringLiteral("font-size:24pt")),
             qPrintable(rich));
    QVERIFY2(!rich.contains(QStringLiteral("font-size:36")),
             qPrintable(rich));
    QVERIFY2(rich.contains(QStringLiteral("width=\"200\"")),
             qPrintable(rich));
    QVERIFY2(!rich.contains(QStringLiteral("width=\"300\"")),
             qPrintable(rich));
    QVERIFY2(rich.contains(QStringLiteral("width=\"400\"")),
             qPrintable(rich));
    QVERIFY2(!rich.contains(QStringLiteral("width=\"100\"")),
             qPrintable(rich));
    // The live zoomed document was not mutated by writing.
    QCOMPARE(ZoomMeta::factor(&doc), factor);
    // Cloning loses the dynamic document property but keeps the root
    // frame mirror; cleanup still restores the default font logically.
    {
      std::unique_ptr<QTextDocument> cloned(doc.clone());
      QCOMPARE(ZoomMeta::factor(cloned.get()), factor);
      ZoomMeta::stripZoomState(cloned.get());
      QCOMPARE(ZoomMeta::factor(cloned.get()), 1.0);
      QVERIFY(qAbs(cloned->defaultFont().pointSizeF() - 12.0) < 1e-3);
      QVERIFY(!cloned->rootFrame()->frameFormat().hasProperty(
          ZoomMeta::DocumentFactor));
    }

    ZoomMeta::stripZoomState(&doc);
    QCOMPARE(ZoomMeta::factor(&doc), 1.0);
    QCOMPARE(doc.defaultFont().pointSizeF(), 12.0);
    QVERIFY(!ZoomMeta::hasZoomState(&doc));
    const auto strippedExplicit = charFormatAt(&doc, explicitPos);
    QCOMPARE(strippedExplicit.fontPointSize(), 24.0);
    QVERIFY(!strippedExplicit.hasProperty(ZoomMeta::PointSize));
    const auto strippedBlock = doc.findBlockByNumber(1).charFormat();
    QCOMPARE(strippedBlock.fontPointSize(), 18.0);
    QVERIFY(!strippedBlock.hasProperty(ZoomMeta::PointSize));
    const auto strippedPlain =
        charFormatAt(&doc, plainImagePos).toImageFormat();
    QCOMPARE(strippedPlain.width(), 200.0);
    QCOMPARE(strippedPlain.height(), 100.0);
    QVERIFY(!strippedPlain.hasProperty(ZoomMeta::ImageWidth));
    QVERIFY(!strippedPlain.hasProperty(ZoomMeta::ImageHeight));
    const auto strippedFitted =
        charFormatAt(&doc, fittedImagePos).toImageFormat();
    QCOMPARE(strippedFitted.width(), 400.0);
    QCOMPARE(strippedFitted.height(), 200.0);
    QVERIFY(!strippedFitted.hasProperty(ImageMeta::WantedWidth));
    QVERIFY(!strippedFitted.hasProperty(ImageMeta::WantedHeight));
    QVERIFY(!strippedFitted.hasProperty(ZoomMeta::ImageWidth));
    QVERIFY(!strippedFitted.hasProperty(ZoomMeta::ImageHeight));
    Q_UNUSED(emptyBlockPos);
    Q_UNUSED(listFormat);
    (void)formatAt;

    // Inline-code metadata keeps its logical point size while the
    // HTML clone is cleaned of the zoomed display size.
    {
      QTextDocument inlineDoc;
      QFont f = inlineDoc.defaultFont();
      f.setPointSizeF(12.0);
      inlineDoc.setDefaultFont(f);
      QTextCursor inlineCursor(&inlineDoc);
      QTextCharFormat code;
      code.setFontFixedPitch(true);
      code.setProperty(InlineMeta::FamilySet, false);
      code.setProperty(InlineMeta::Family, QString());
      code.setProperty(InlineMeta::PointSize, 20.0);
      ZoomMeta::setDisplayPointSize(code, 20.0, 1.5);
      code.setFontFixedPitch(true);
      QCOMPARE(code.fontPointSize(), 30.0);
      inlineCursor.insertText(QStringLiteral("code"), code);
      ZoomMeta::setDocumentZoomFactor(&inlineDoc, 1.5);
      const QString inlineRich = RichDocument::write(&inlineDoc);
      QJsonArray blocks;
      QVERIFY(RichDocument::decodeGuidanceMetadata(inlineRich, &blocks));
      bool foundRun = false;
      for (const auto &entry : blocks) {
        for (const auto &run : entry.toObject()["inline"].toArray()) {
          const auto values = run.toArray();
          if (values.size() >= 5) {
            foundRun = true;
            QCOMPARE(values.at(4).toDouble(), 20.0);
          }
        }
      }
      QVERIFY(foundRun);
      QVERIFY2(inlineRich.contains(QStringLiteral("font-size:20pt")),
               qPrintable(inlineRich));
      QVERIFY2(!inlineRich.contains(QStringLiteral("font-size:30pt")),
               qPrintable(inlineRich));
    }

    // A document with only default-font text still restores its
    // default font size when cloned and cleaned.
    {
      QTextDocument defaultOnly;
      QFont f = defaultOnly.defaultFont();
      f.setPointSizeF(18.0);
      defaultOnly.setDefaultFont(f);
      QTextCursor defaultCursor(&defaultOnly);
      defaultCursor.insertText(QStringLiteral("default text"));
      ZoomMeta::setDocumentZoomFactor(&defaultOnly, 1.5);
      std::unique_ptr<QTextDocument> clone(defaultOnly.clone());
      QCOMPARE(ZoomMeta::factor(clone.get()), 1.5);
      ZoomMeta::stripZoomState(clone.get());
      QCOMPARE(ZoomMeta::factor(clone.get()), 1.0);
      QVERIFY(qAbs(clone->defaultFont().pointSizeF() - 12.0) < 1e-3);
      QVERIFY(!clone->rootFrame()->frameFormat().hasProperty(
          ZoomMeta::DocumentFactor));
    }
  }

  void tableBordersFormSingleCollapsedGrid() {
    // Localized from upstream tests/probes/table-grid-probe.cpp: a
    // collapsed table grid must draw one continuous black line per
    // shared edge instead of doubled or gapped split borders.
    QTextDocument doc;
    Markdown::read(&doc,
                   QStringLiteral("| 科目 | 日期 |\n|---|---|\n"
                                  "| 操作系统原理 | 2027-1-3 |\n"
                                  "| 模拟集成电路设计 | 2027-1-6 |\n"),
                   QBrush(Qt::black));
    const auto tables = Markdown::tables(&doc);
    QCOMPARE(tables.size(), 1);
    QTextTable *table = tables.first();
    QCOMPARE(table->rows(), 3);
    QCOMPARE(table->columns(), 2);
    const auto format = table->format();
    QVERIFY2(format.borderCollapse(), "collapsed grid");
    QCOMPARE(format.cellSpacing(), 0.0);
    QCOMPARE(format.borderBrush().color(), QColor(Qt::black));
    QCOMPARE(format.borderStyle(), QTextFrameFormat::BorderStyle_Solid);

    doc.setTextWidth(460);
    QCoreApplication::processEvents();
    const QSizeF docSize = doc.documentLayout()->documentSize();
    QImage shot(qMax(480, qCeil(docSize.width()) + 8),
                qCeil(docSize.height()) + 8, QImage::Format_ARGB32_Premultiplied);
    shot.fill(Qt::white);
    {
      QPainter painter(&shot);
      QAbstractTextDocumentLayout::PaintContext context;
      context.palette.setColor(QPalette::Text, Qt::black);
      context.clip = QRectF(0, 0, shot.width(), shot.height());
      doc.documentLayout()->draw(&painter, context);
    }
    QList<int> ys, xs;
    for (int y = 0; y < shot.height(); ++y) {
      int count = 0;
      for (int x = 0; x < shot.width(); ++x)
        count += shot.pixel(x, y) == qRgb(0, 0, 0);
      if (count > 200)
        ys << y;
    }
    QCOMPARE(ys.size(), 4); // three rows: four horizontal borders
    for (int x = 0; x < shot.width(); ++x) {
      int count = 0;
      for (int y = ys.first(); y <= ys.last(); ++y)
        count += shot.pixel(x, y) == qRgb(0, 0, 0);
      if (count > (ys.last() - ys.first()) * 0.95)
        xs << x;
    }
    QCOMPARE(xs.size(), 3); // two columns: three vertical borders
    for (int x : xs)
      for (int y = ys.first(); y <= ys.last(); ++y)
        QVERIFY2(shot.pixel(x, y) == qRgb(0, 0, 0),
                 qPrintable(QStringLiteral("vertical gap at %1,%2").arg(x).arg(y)));
    for (int y : ys)
      for (int x = xs.first(); x <= xs.last(); ++x)
        QVERIFY2(shot.pixel(x, y) == qRgb(0, 0, 0),
                 qPrintable(QStringLiteral("horizontal gap at %1,%2").arg(x).arg(y)));
  }

  void richWritePreservesEmptyFirstParagraphBlockFormat() {
    // QTextDocument::clone() drops the block format of an empty first
    // paragraph. Writing the rich cache must restore it (upstream
    // f13480c fixed the same clone loss in its save clone).
    QTextDocument doc;
    QTextCursor cursor(&doc);
    auto format = cursor.blockFormat();
    format.setHeadingLevel(2);
    format.setBottomMargin(0);
    format.setLineHeight(155, QTextBlockFormat::ProportionalHeight);
    cursor.setBlockFormat(format);
    const QString rich = RichDocument::write(&doc);

    QTextDocument reload;
    QVERIFY(RichDocument::read(&reload, rich));
    const auto restored = reload.begin().blockFormat();
    QCOMPARE(restored.headingLevel(), 2);
    QCOMPARE(restored.bottomMargin(), 0.0);
    QCOMPARE(restored.lineHeight(), 155.0);
  }

  void markdownImageDimensionsUseSharedStoredBound() {
    QTextDocument doc;
    Markdown::read(
        &doc,
        QStringLiteral("![x|12000x4000](assets/ok.png)\n\n"
                       "![y|16000x16000](assets/ok.png)\n\n"
                       "![z|16384x3000](assets/ok.png)\n\n"
                       "![w|99999x10](assets/ok.png)\n"));
    QList<QTextImageFormat> images;
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        if (it.fragment().charFormat().isImageFormat())
          images << it.fragment().charFormat().toImageFormat();
    QCOMPARE(images.size(), 4);
    QCOMPARE(images.at(0).width(), 12000.0);
    QCOMPARE(images.at(0).height(), 4000.0);
    QCOMPARE(images.at(0).stringProperty(QTextFormat::ImageAltText),
             QStringLiteral("x"));
    // Shared dimension and pixel-product bound: 16000x16000 exceeds
    // 50 MP and falls back to the natural size (dimensions cleared).
    QCOMPARE(images.at(1).width(), 0.0);
    QCOMPARE(images.at(1).height(), 0.0);
    QCOMPARE(images.at(1).stringProperty(QTextFormat::ImageAltText),
             QStringLiteral("y"));
    QCOMPARE(images.at(2).width(), 16384.0);
    QCOMPARE(images.at(2).height(), 3000.0);
    QCOMPARE(images.at(3).width(), 16384.0);
    QCOMPARE(images.at(3).height(), 10.0);

    QTextDocument roundTrip;
    Markdown::read(&roundTrip, Markdown::write(&doc));
    QList<QTextImageFormat> reread;
    for (auto b = roundTrip.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        if (it.fragment().charFormat().isImageFormat())
          reread << it.fragment().charFormat().toImageFormat();
    QCOMPARE(reread.size(), 4);
    QCOMPARE(reread.at(0).width(), 12000.0);
    QCOMPARE(reread.at(0).height(), 4000.0);
    QCOMPARE(reread.at(2).width(), 16384.0);
    QCOMPARE(reread.at(2).height(), 3000.0);
  }

};

QObject *createMarkdownDocumentTests() { return new MarkdownDocumentTests; }

#include "test_markdown_document.moc"
