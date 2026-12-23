#include "test_support.h"
#include <QScopeGuard>
#include <QtTest>

// Undo-stack tests inspect QTextDocument internals directly.
#define private public
#include <QtGui/private/qtextdocument_p.h>
#undef private

class MonoUndoTests : public QObject {
  Q_OBJECT

private slots:


  void monoMetricsWideClassification() {
    QVERIFY(!MonoMetrics::isWideCodePoint(U'a'));
    QVERIFY(!MonoMetrics::isWideCodePoint(U'1'));
    QVERIFY(!MonoMetrics::isWideCodePoint(0x00E9)); // e-acute, narrow
    QVERIFY(!MonoMetrics::isWideCodePoint(0x00A1)); // inverted !, narrow
    QVERIFY(MonoMetrics::isWideCodePoint(0x4E2D));  // CJK ideograph
    QVERIFY(MonoMetrics::isWideCodePoint(0x3042));  // hiragana
    QVERIFY(MonoMetrics::isWideCodePoint(0x3000));  // ideographic space
    QVERIFY(MonoMetrics::isWideCodePoint(0x3002));  // fullwidth full stop
    QVERIFY(MonoMetrics::isWideCodePoint(0x1100));  // Hangul Jamo (W)
    QVERIFY(!MonoMetrics::isWideCodePoint(0x1160)); // Hangul Jamo medial (N)
    QVERIFY(MonoMetrics::isWideCodePoint(0xAC00));  // Hangul syllable
    QVERIFY(MonoMetrics::isWideCodePoint(0xFF21));  // fullwidth A
    QVERIFY(!MonoMetrics::isWideCodePoint(0xFF71)); // halfwidth kana
    QVERIFY(MonoMetrics::isWideCodePoint(0x1F600)); // emoji
    QVERIFY(MonoMetrics::isWideCodePoint(0x1F004)); // mahjong tile fallback
    QVERIFY(MonoMetrics::isWideCodePoint(0x1F1E6)); // regional indicator
    QVERIFY(MonoMetrics::isWideCodePoint(0x20000)); // CJK extension B
    QVERIFY(!MonoMetrics::isWideCodePoint(0x10FFFF)); // noncharacter
    QVERIFY(!MonoMetrics::isWideCodePoint(0));
    QVERIFY(!MonoMetrics::isWideCodePoint(0xD83D)); // lone surrogate half
  }

  void monoMetricsCombiningMarksJoinBase() {
    auto fromCps = [](std::initializer_list<char32_t> cps) {
      return QString::fromUcs4(cps.begin(), int(cps.size()));
    };
    // Spacing combining mark (Mc) and enclosing mark (Me) stay with
    // their base, matching the general categories Qt classifies.
    const auto spacing = MonoMetrics::clusters(fromCps({0x0915, 0x093E}));
    QCOMPARE(spacing.size(), 1);
    QCOMPARE(spacing.at(0).length, 2);
    QVERIFY(!spacing.at(0).wide);
    const auto enclosing = MonoMetrics::clusters(fromCps({U'a', 0x20DD}));
    QCOMPARE(enclosing.size(), 1);
    QCOMPARE(enclosing.at(0).length, 2);
    // Non-mark symbols are separate clusters.
    const auto symbols = MonoMetrics::clusters(QStringLiteral("a\u00A9"));
    QCOMPARE(symbols.size(), 2);
  }



  void monoMetricsClustersKeepSurrogatesAndCombining() {
    auto fromCps = [](std::initializer_list<char32_t> cps) {
      return QString::fromUcs4(cps.begin(), int(cps.size()));
    };
    // emoji is one surrogate pair, one wide cluster.
    const auto emoji = MonoMetrics::clusters(fromCps({0x1F600}));
    QCOMPARE(emoji.size(), 1);
    QCOMPARE(emoji.at(0).length, 2);
    QVERIFY(emoji.at(0).wide);
    // combining acute stays with its ASCII base, still one cell wide.
    const auto combined = MonoMetrics::clusters(QStringLiteral("e\u0301x"));
    QCOMPARE(combined.size(), 2);
    QCOMPARE(combined.at(0).start, 0);
    QCOMPARE(combined.at(0).length, 2);
    QVERIFY(!combined.at(0).wide);
    QCOMPARE(combined.at(1).start, 2);
    // skin-tone modifier joins the base emoji.
    const auto toned = MonoMetrics::clusters(fromCps({0x1F44D, 0x1F3FD}));
    QCOMPARE(toned.size(), 1);
    QVERIFY(toned.at(0).wide);
    // a regional-indicator pair is one flag glyph.
    const auto flag = MonoMetrics::clusters(fromCps({0x1F1E6, 0x1F1F7}));
    QCOMPARE(flag.size(), 1);
    QCOMPARE(flag.at(0).length, 4);
    QVERIFY(flag.at(0).wide);
    // ZWJ sequence is one glyph.
    const auto family =
        MonoMetrics::clusters(fromCps({0x1F468, 0x200D, 0x1F469, 0x200D,
                                       0x1F467}));
    QCOMPARE(family.size(), 1);
    QVERIFY(family.at(0).wide);
    // VS16 (and bare form) heart: presentation decides the width.
    const auto bareHeart = MonoMetrics::clusters(fromCps({0x2764}));
    QCOMPARE(bareHeart.size(), 1);
    QVERIFY(!bareHeart.at(0).wide);
    const auto emojiHeart = MonoMetrics::clusters(fromCps({0x2764, 0xFE0F}));
    QCOMPARE(emojiHeart.size(), 1);
    QVERIFY(emojiHeart.at(0).wide);
    // keycap sequence is one wide glyph.
    const auto keycap =
        MonoMetrics::clusters(fromCps({U'1', 0xFE0F, 0x20E3}));
    QCOMPARE(keycap.size(), 1);
    QVERIFY(keycap.at(0).wide);
  }



  void monoMetricsSegmentsGroupByWidth() {
    const char32_t cps[] = {U'a', U'b', 0x4E2D, 0xFF21, 0x3002,
                            U'x', 0x1F600, U'y'};
    const QString text = QString::fromUcs4(cps, 8);
    const auto segs = MonoMetrics::segments(text);
    QCOMPARE(segs.size(), 5);
    QVERIFY(!segs.at(0).wide);
    QCOMPARE(segs.at(0).start, 0);
    QCOMPARE(segs.at(0).length, 2);
    QVERIFY(segs.at(1).wide);
    QCOMPARE(segs.at(1).length, 3);
    QVERIFY(!segs.at(2).wide);
    QCOMPARE(segs.at(2).length, 1);
    QVERIFY(segs.at(3).wide);
    QCOMPARE(segs.at(3).length, 2); // surrogate pair, one glyph
    QVERIFY(!segs.at(4).wide);
    // A wide segment absorbs combining marks on its last glyph.
    const char32_t marked[] = {0x4E2D, 0x0301, U'x'};
    const auto withMark =
        MonoMetrics::segments(QString::fromUcs4(marked, 3));
    QCOMPARE(withMark.size(), 2);
    QVERIFY(withMark.at(0).wide);
    QCOMPARE(withMark.at(0).length, 2);
    QVERIFY(MonoMetrics::segments(QString()).isEmpty());
    QVERIFY(MonoMetrics::clusters(QString()).isEmpty());
  }



  void monoMetricsAdjustmentArithmetic() {
    const double ppi = 96.0 / 72.0;
    // cell 10px, wide glyph 16px at 12pt: spacing closes 4px.
    const auto adj = MonoMetrics::adjustmentFromAdvances(10, 16, 12, ppi);
    QVERIFY(adj.valid);
    QVERIFY(adj.needsAdjustment);
    QVERIFY(qAbs(adj.letterSpacingPixels - 4.0) < 1e-9);
    QVERIFY(qAbs(adj.letterSpacingPoints - 3.0) < 1e-9);
    QVERIFY(qAbs(adj.adjustedFontPointSize - 15.0) < 1e-9);
    QVERIFY(qAbs(16 + adj.letterSpacingPixels - 20) < 1e-9);
    // already two cells: nothing to do.
    const auto exact = MonoMetrics::adjustmentFromAdvances(10, 20, 12, ppi);
    QVERIFY(exact.valid);
    QVERIFY(!exact.needsAdjustment);
    QVERIFY(qAbs(exact.letterSpacingPixels) < 1e-9);
    QVERIFY(qAbs(exact.adjustedFontPointSize - 12.0) < 1e-9);
    // oversize wide glyph (emoji fallback): bounded negative spacing.
    const auto over = MonoMetrics::adjustmentFromAdvances(10, 22, 12, ppi);
    QVERIFY(over.valid);
    QVERIFY(over.needsAdjustment);
    QVERIFY(qAbs(over.letterSpacingPixels + 2.0) < 1e-9);
    QVERIFY(over.adjustedFontPointSize > 10.0 &&
            over.adjustedFontPointSize < 12.0);
    // absurd advances are capped, never amplified without bound.
    const auto tiny = MonoMetrics::adjustmentFromAdvances(10, 1, 12, ppi);
    QVERIFY(tiny.valid);
    QVERIFY(qAbs(tiny.letterSpacingPixels - 16.0) < 1e-9); // 1em cap
    QVERIFY(qAbs(tiny.adjustedFontPointSize - 24.0) < 1e-9); // 2x cap
    const auto huge = MonoMetrics::adjustmentFromAdvances(10, 1000, 12, ppi);
    QVERIFY(huge.valid);
    QVERIFY(qAbs(huge.letterSpacingPixels + 16.0) < 1e-9);
    QVERIFY(qAbs(huge.adjustedFontPointSize - 6.0) < 1e-9); // 0.5x cap
    // invariant: uncapped results land wide glyphs on two cells.
    for (double wide : {12.0, 16.0, 18.5, 20.0, 22.0}) {
      const auto a = MonoMetrics::adjustmentFromAdvances(10, wide, 12, ppi);
      QVERIFY(qAbs(wide + a.letterSpacingPixels - 20.0) < 1e-9);
    }
  }



  void monoMetricsAdjustmentRejectsDegenerateInputs() {
    const double ppi = 96.0 / 72.0;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    for (const auto &a : {
             MonoMetrics::adjustmentFromAdvances(0, 16, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 0, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 16, 0, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 16, 12, 0),
             MonoMetrics::adjustmentFromAdvances(-10, 16, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, -16, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 16, -12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 16, 12, -ppi),
             MonoMetrics::adjustmentFromAdvances(nan, 16, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, inf, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 16, nan, ppi),
         }) {
      QVERIFY(!a.valid);
      QVERIFY(!a.needsAdjustment);
      QCOMPARE(a.letterSpacingPoints, 0.0);
      QCOMPARE(a.adjustedFontPointSize, 0.0);
    }
  }



  void monoMetricsFontAdjustmentInvariants() {
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (font.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    font.setFixedPitch(true);
    font.setStyleHint(QFont::Monospace);
    font.setPointSizeF(12.0);
    const double cell = MonoMetrics::asciiAdvancePx(font);
    if (!(cell > 0))
      QSKIP("fixed-pitch font has no measurable ASCII advance");
    const double ppi = MonoMetrics::pixelsPerPointForFont(font);
    if (!(ppi > 0))
      QSKIP("fixed-pitch font has no usable point size");
    const double capPx = 12.0 * ppi * MonoMetrics::kMaxLetterSpacingEm;
    const char32_t emojiCp[] = {0x1F600};
    const QStringList glyphs = {
        QStringLiteral("中"), QStringLiteral("Ａ"), QStringLiteral("，"),
        QString::fromUcs4(emojiCp, 1)};
    for (const QString &glyph : glyphs) {
      const double wide = MonoMetrics::advancePx(font, glyph);
      QVERIFY(wide > 0);
      const auto adj = MonoMetrics::adjustmentForFont(font, glyph);
      QVERIFY(adj.valid);
      QVERIFY(adj.adjustedFontPointSize >= 12.0 * MonoMetrics::kMinFontScale &&
              adj.adjustedFontPointSize <=
                  12.0 * MonoMetrics::kMaxFontScale);
      QVERIFY(qAbs(adj.letterSpacingPixels) <= capPx + 1e-9);
      QVERIFY(qAbs(adj.letterSpacingPoints * ppi -
                   adj.letterSpacingPixels) < 1e-9);
      const double raw = 2.0 * cell - wide;
      if (qAbs(raw) <= capPx)
        QVERIFY2(qAbs(wide + adj.letterSpacingPixels - 2.0 * cell) < 1e-9,
                 qPrintable(glyph));
      else
        QCOMPARE(adj.letterSpacingPixels, raw > 0 ? capPx : -capPx);
    }
    QVERIFY(!MonoMetrics::adjustmentForFont(font, QString()).valid);
    QVERIFY(!MonoMetrics::adjustmentForCodePoint(font, 0).valid);
    QVERIFY(!MonoMetrics::adjustmentForCodePoint(font, 0xD800).valid);
    const auto byCp = MonoMetrics::adjustmentForCodePoint(font, 0x4E2D);
    const auto byText = MonoMetrics::adjustmentForFont(font, QStringLiteral("中"));
    QVERIFY(byCp.valid);
    QCOMPARE(byCp.letterSpacingPixels, byText.letterSpacingPixels);
  }



  void monoCodeBlockSpacingLayoutAndScope() {
    const char32_t emojiCp[] = {0x1F600};
    const QString emoji = QString::fromUcs4(emojiCp, 1);
    WritingPage page;
    page.resize(900, 400);
    page.show();
    QCoreApplication::processEvents();
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setStyleHint(QFont::Monospace);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0) ||
        !(MonoMetrics::pixelsPerPointForFont(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");

    const QString code0 =
        QStringLiteral("MM") + QStringLiteral("中") +
        QStringLiteral("Ａ") + emoji + QStringLiteral("，") +
        QStringLiteral("MM");
    doc->setPlainText(code0 + QStringLiteral("\n中\nx") +
                      QStringLiteral("中") + QStringLiteral("y") +
                      QStringLiteral("中") + QStringLiteral("z"));
    QTextCursor all(doc);
    all.setPosition(doc->findBlockByNumber(0).position());
    all.setPosition(doc->findBlockByNumber(0).position() + code0.length(),
                    QTextCursor::KeepAnchor);
    {
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      all.setCharFormat(codeFormat);
      QTextCursor block(doc->findBlockByNumber(0));
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QStringLiteral("cpp"));
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      block.setBlockFormat(bf);
    }
    {
      // inline code over "y中" in the third block only.
      const int base = doc->findBlockByNumber(2).position();
      QTextCursor inlinePart(doc);
      inlinePart.setPosition(base + 2);
      inlinePart.setPosition(base + 4, QTextCursor::KeepAnchor);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      inlinePart.setCharFormat(codeFormat);
    }
    doc->clearUndoRedoStacks();
    doc->setModified(false);
    page.applyMonoSpacing();

    const int b0 = doc->findBlockByNumber(0).position();
    const auto format0 = charFormatAt(doc, b0);
    const QFont expectedFont = MonoMetrics::codeFontFor(format0, doc->defaultFont());
    const double cell = MonoMetrics::asciiAdvancePx(expectedFont);
    QVERIFY(cell > 0);
    // ASCII cells carry no derived spacing.
    QVERIFY(!format0.hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(!charFormatAt(doc, b0 + 1).hasProperty(MonoMeta::CjkSpacing));
    // Every wide glyph carries exactly the MonoMetrics spacing.
    const struct {
      int offset;
      QString glyph;
    } wideGlyphs[] = {{2, QStringLiteral("中")},
                      {3, QStringLiteral("Ａ")},
                      {4, emoji},
                      {6, QStringLiteral("，")}};
    for (const auto &wide : wideGlyphs) {
      const auto f = charFormatAt(doc, b0 + wide.offset);
      QVERIFY2(f.hasProperty(MonoMeta::CjkSpacing), qPrintable(wide.glyph));
      QCOMPARE(f.fontLetterSpacingType(), QFont::AbsoluteSpacing);
      const auto adj =
          MonoMetrics::adjustmentForFont(expectedFont, wide.glyph);
      QVERIFY(adj.valid);
      QVERIFY(qAbs(f.fontLetterSpacing() - adj.letterSpacingPoints) < 1e-6);
    }
    // Layout: each wide glyph spans two ASCII cells.
    auto cursorX = [&page, doc](int position) {
      QTextCursor cursor(doc);
      cursor.setPosition(position);
      return page.cursorRect(cursor).x();
    };
    QCoreApplication::processEvents();
    // Cursor positions are whole pixels, so each measured span carries
    // up to a pixel of rounding at either end; a wide glyph may also
    // resolve to a fallback font whose advance differs slightly from
    // the measured one. Allow that plus a fifth of a cell, which keeps
    // the "spans two cells" property meaningful on every rasterizer
    // (the FreeType-based offscreen plugin differs from DirectWrite).
    auto spansTwoCells = [](int width, double cellWidth) {
      return qAbs(width - 2.0 * cellWidth) <= 2.0 + 0.2 * cellWidth;
    };
    const int widths[] = {cursorX(b0 + 3) - cursorX(b0 + 2),
                          cursorX(b0 + 4) - cursorX(b0 + 3),
                          cursorX(b0 + 6) - cursorX(b0 + 4),
                          cursorX(b0 + 7) - cursorX(b0 + 6)};
    for (int width : widths)
      QVERIFY2(spansTwoCells(width, cell),
               QStringLiteral("wide width %1 vs two cells %2")
                   .arg(width)
                   .arg(2.0 * cell)
                   .toLatin1());
    // Plain (non-code) text is untouched.
    const int b1 = doc->findBlockByNumber(1).position();
    QVERIFY(!charFormatAt(doc, b1).hasProperty(MonoMeta::CjkSpacing));
    // Inline code: only the inline segment is adjusted.
    const int b2 = doc->findBlockByNumber(2).position();
    QVERIFY(!charFormatAt(doc, b2 + 1).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(!charFormatAt(doc, b2 + 2).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(charFormatAt(doc, b2 + 3).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(!charFormatAt(doc, b2 + 4).hasProperty(MonoMeta::CjkSpacing));

    // A font-size change (the zoom path setDefaultFont + apply)
    // restabilises every wide glyph at the new size.
    QFont bigger = fixed;
    bigger.setPointSizeF(18.0);
    doc->setDefaultFont(bigger);
    page.applyMonoSpacing();
    const QFont expected18 =
        MonoMetrics::codeFontFor(charFormatAt(doc, b0), doc->defaultFont());
    const double cell18 = MonoMetrics::asciiAdvancePx(expected18);
    const auto adj18 =
        MonoMetrics::adjustmentForFont(expected18, QStringLiteral("中"));
    QVERIFY(adj18.valid);
    QVERIFY(qAbs(charFormatAt(doc, b0 + 2).fontLetterSpacing() -
                 adj18.letterSpacingPoints) < 1e-6);
    QCoreApplication::processEvents();
    QVERIFY(spansTwoCells(cursorX(b0 + 3) - cursorX(b0 + 2), cell18));
    QVERIFY(!doc->isModified());
  }



  void monoApplyPreservesUndoRedoModifiedAndSelection() {
    WritingPage page;
    page.resize(700, 300);
    page.show();
    QCoreApplication::processEvents();
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");
    doc->setPlainText(QStringLiteral("中a"));
    {
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      all.setCharFormat(codeFormat);
      QTextCursor block(doc->begin());
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      block.setBlockFormat(bf);
    }
    {
      QTextCursor selection(doc);
      selection.setPosition(0);
      selection.setPosition(2, QTextCursor::KeepAnchor);
      page.setTextCursor(selection);
    }
    doc->clearUndoRedoStacks();
    doc->setModified(false);
    page.applyMonoSpacing();
    QCOMPARE(doc->toPlainText(), QStringLiteral("中a"));
    QCOMPARE(page.textCursor().position(), 2);
    QCOMPARE(page.textCursor().anchor(), 0);
    QVERIFY(!doc->isModified());
    QCOMPARE(doc->availableUndoSteps(), 0);
    const auto first = charFormatAt(doc, 0);
    QVERIFY(first.hasProperty(MonoMeta::CjkSpacing));
    // Idempotent: a second pass changes nothing at all.
    page.applyMonoSpacing();
    QCOMPARE(charFormatAt(doc, 0).fontLetterSpacing(),
             first.fontLetterSpacing());
    QVERIFY(!doc->isModified());
    QCOMPARE(doc->availableUndoSteps(), 0);
    QCOMPARE(page.textCursor().position(), 2);
    QCOMPARE(page.textCursor().anchor(), 0);

    // Typing a wide glyph into the code block spaces it through the
    // contentsChanged hook, as a single undo step (typing), without
    // an extra step for the derived spacing.
    {
      QTextCursor cursor(doc);
      cursor.setPosition(2);
      page.setTextCursor(cursor);
      cursor.insertText(QStringLiteral("中"));
      page.setTextCursor(cursor);
    }
    QCoreApplication::processEvents();
    QCOMPARE(doc->toPlainText(), QStringLiteral("中a中"));
    QCOMPARE(doc->availableUndoSteps(), 1);
    QVERIFY(doc->isModified());
    QVERIFY(charFormatAt(doc, 2).hasProperty(MonoMeta::CjkSpacing));

    doc->undo();
    QCOMPARE(doc->toPlainText(), QStringLiteral("中a"));
    QVERIFY(doc->isRedoAvailable());
    // A zoom-style recompute while a redo tail exists must neither
    // consume nor truncate it.
    page.applyMonoSpacing();
    QVERIFY(doc->isRedoAvailable());
    doc->redo();
    QCoreApplication::processEvents();
    QCOMPARE(doc->toPlainText(), QStringLiteral("中a中"));
    QVERIFY(charFormatAt(doc, 2).hasProperty(MonoMeta::CjkSpacing));
  }



  void monoNoCjkNoChange() {
    WritingPage page;
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    doc->setPlainText(QStringLiteral("abc 123"));
    QTextCursor all(doc);
    all.select(QTextCursor::Document);
    QTextCharFormat codeFormat;
    codeFormat.setFontFamilies(fixed.families());
    codeFormat.setFontFixedPitch(true);
    all.setCharFormat(codeFormat);
    QTextCursor block(doc->begin());
    auto bf = block.blockFormat();
    bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
    bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
    block.setBlockFormat(bf);
    doc->clearUndoRedoStacks();
    doc->setModified(false);
    page.applyMonoSpacing();
    for (auto b = doc->begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        QVERIFY(!it.fragment().charFormat().hasProperty(
            MonoMeta::CjkSpacing));
    QVERIFY(!doc->isModified());
    QCOMPARE(doc->availableUndoSteps(), 0);
  }



  void monoEditorLoadZoomRestabilises() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    // Same rule as the table tests: showing may already emit
    // textChanged, so the edited callback must be in place first.
    QStringList edited;
    editor.edited = [&edited](const QString &body, const QString &) {
      edited << body;
    };
    editor.resize(900, 600);
    editor.show();
    QCoreApplication::processEvents();
    const QString body =
        QStringLiteral("普通中\n\n```\nMM中MM\n```\n\n行内 `x中y` 尾\n");
    editor.load(body, QString());
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    // code block 中 is spaced, plain 中 is not.
    int codePos = -1;
    int plainPos = -1;
    int inlinePos = -1;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      if (Markdown::code(b)) {
        const int at = b.text().indexOf(QStringLiteral("中"));
        if (at >= 0)
          codePos = b.position() + at;
      } else if (b.text().startsWith(QStringLiteral("普通"))) {
        plainPos = b.position() + 2;
      } else if (b.text().contains(QStringLiteral("x中y"))) {
        inlinePos = b.position() + b.text().indexOf(QStringLiteral("中"));
      }
    }
    QVERIFY(codePos >= 0);
    QVERIFY(plainPos >= 0);
    QVERIFY2(charFormatAt(doc, codePos).hasProperty(MonoMeta::CjkSpacing),
             "loaded code block was not mono-spaced");
    QVERIFY(!charFormatAt(doc, plainPos).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY2(inlinePos >= 0 &&
                 charFormatAt(doc, inlinePos).hasProperty(
                     MonoMeta::CjkSpacing),
             "loaded inline code was not mono-spaced");
    const double spacingAtLoad =
        charFormatAt(doc, codePos).fontLetterSpacing();

    // One real edit, so undo/modified have something to preserve.
    {
      QTextCursor cursor(doc);
      cursor.setPosition(doc->characterCount() - 1);
      cursor.insertText(QStringLiteral("字"));
      editor.setActiveCursor(cursor);
    }
    const int stepsBeforeZoom = doc->availableUndoSteps();
    QVERIFY(stepsBeforeZoom > 0);
    QVERIFY(doc->isModified());
    // Drain the edit's debounced serialization before watching for new
    // callbacks from zoom; otherwise the 120 ms timer can fire during
    // processEvents() below and make edited.clear() look ineffective.
    QVERIFY(editor.flushPendingEdits());
    edited.clear();

    auto triggerAction = [&editor](const QString &text) {
      for (auto *action : editor.findChildren<QAction *>())
        if (action->text() == text) {
          action->trigger();
          return true;
        }
      for (auto *bar : editor.toolbars() + editor.contextToolbars())
        for (auto *action : bar->actions())
          if (action->text() == text) {
            action->trigger();
            return true;
          }
      return false;
    };
    const double docPointAtLoad = doc->defaultFont().pointSizeF();
    QVERIFY(triggerAction(QStringLiteral("放大")));
    QCoreApplication::processEvents();
    const double spacingZoomed =
        charFormatAt(doc, codePos).fontLetterSpacing();
    // Zoom really happened at the document level...
    QVERIFY(doc->defaultFont().pointSizeF() != docPointAtLoad);
    // ...and the Markdown-loaded code fragment keeps its explicit
    // point size, so its spacing must still match that effective
    // font exactly (stability, not necessarily growth).
    const auto zoomedAdj = MonoMetrics::adjustmentForFont(
        MonoMetrics::codeFontFor(charFormatAt(doc, codePos),
                                   doc->defaultFont()), QStringLiteral("中"));
    QVERIFY(zoomedAdj.valid);
    QVERIFY(qAbs(spacingZoomed - zoomedAdj.letterSpacingPoints) < 1e-6);
    // Zoom preserves the user's undo step and dirty state, and does
    // not report an edit of its own.
    QCOMPARE(doc->availableUndoSteps(), stepsBeforeZoom);
    QVERIFY(doc->isModified());
    // Check synchronously instead of depending on the debounce timer.
    QVERIFY(!editor.flushPendingEdits());
    QVERIFY(edited.isEmpty());

    QVERIFY(triggerAction(QStringLiteral("恢复默认大小")));
    QCoreApplication::processEvents();
    QVERIFY(qFuzzyCompare(charFormatAt(doc, codePos).fontLetterSpacing(),
                          spacingAtLoad));
    QCOMPARE(doc->availableUndoSteps(), stepsBeforeZoom);

    // A toolbar-created code block inherits the document size, so
    // Editor zoom must visibly rescale its spacing (this proves the
    // zoom -> applyMonoSpacing wiring, not just stability).
    {
      QTextCursor selection(doc);
      selection.setPosition(0);
      selection.setPosition(3, QTextCursor::KeepAnchor);
      editor.setActiveCursor(selection);
    }
    QVERIFY(triggerAction(QStringLiteral("代码块")));
    QCoreApplication::processEvents();
    QVERIFY(charFormatAt(doc, 2).hasProperty(MonoMeta::CjkSpacing));
    const double toolbarSpacing =
        charFormatAt(doc, 2).fontLetterSpacing();
    const auto toolbarAdj = MonoMetrics::adjustmentForFont(
        MonoMetrics::codeFontFor(charFormatAt(doc, 2), doc->defaultFont()), QStringLiteral("中"));
    QVERIFY(toolbarAdj.valid);
    QVERIFY(qAbs(toolbarSpacing - toolbarAdj.letterSpacingPoints) < 1e-6);
    const int stepsAfterCodeBlock = doc->availableUndoSteps();
    QVERIFY(triggerAction(QStringLiteral("放大")));
    QCoreApplication::processEvents();
    QVERIFY(!qFuzzyCompare(charFormatAt(doc, 2).fontLetterSpacing(),
                           toolbarSpacing));
    const auto toolbarZoomAdj = MonoMetrics::adjustmentForFont(
        MonoMetrics::codeFontFor(charFormatAt(doc, 2), doc->defaultFont()), QStringLiteral("中"));
    QVERIFY(toolbarZoomAdj.valid);
    QVERIFY(qAbs(charFormatAt(doc, 2).fontLetterSpacing() -
                 toolbarZoomAdj.letterSpacingPoints) < 1e-6);
    QCOMPARE(doc->availableUndoSteps(), stepsAfterCodeBlock);
    QVERIFY(triggerAction(QStringLiteral("恢复默认大小")));
    QCoreApplication::processEvents();
    QVERIFY(qFuzzyCompare(charFormatAt(doc, 2).fontLetterSpacing(),
                          toolbarSpacing));

    // Toggling inline code on a plain wide glyph adds the derived
    // spacing; toggling it off clears it again.
    {
      int plainWide = -1;
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        if (b.text().contains(QStringLiteral("x中y")))
          plainWide = b.position() + b.text().indexOf(QStringLiteral("中"));
      QVERIFY(plainWide > 0);
      // (this 中 sits in the `x中y` span loaded as inline code, so
      // first turn that span off by exiting inline code on it)
      QTextCursor selection(doc);
      selection.setPosition(plainWide);
      selection.setPosition(plainWide + 1, QTextCursor::KeepAnchor);
      editor.setActiveCursor(selection);
      QVERIFY(triggerAction(QStringLiteral("退出行内代码")));
      QCoreApplication::processEvents();
      QVERIFY(!charFormatAt(doc, plainWide).hasProperty(
          MonoMeta::CjkSpacing));
      selection.setPosition(plainWide);
      selection.setPosition(plainWide + 1, QTextCursor::KeepAnchor);
      editor.setActiveCursor(selection);
      QVERIFY(triggerAction(QStringLiteral("行内代码")));
      QCoreApplication::processEvents();
      QVERIFY(charFormatAt(doc, plainWide).hasProperty(
          MonoMeta::CjkSpacing));
    }

    // Source -> rich round trip recomputes the same spacing.
    editor.setSourceMode(true);
    QVERIFY(editor.isSourceMode());
    editor.setSourceMode(false);
    QVERIFY(!editor.isSourceMode());
    doc = richDocumentOf(editor);
    int codePosAgain = -1;
    for (auto b = doc->begin(); b.isValid(); b = b.next())
      if (Markdown::code(b) && b.text().contains(QStringLiteral("MM中MM")))
        codePosAgain = b.position() + b.text().indexOf(QStringLiteral("中"));
    QVERIFY(codePosAgain >= 0);
    QVERIFY(charFormatAt(doc, codePosAgain).hasProperty(
        MonoMeta::CjkSpacing));
    QVERIFY(qFuzzyCompare(
        charFormatAt(doc, codePosAgain).fontLetterSpacing(), spacingAtLoad));
  }



  void monoExportsStripDerivedSpacingAndRoundTripStable() {
    const char32_t emojiCp[] = {0x1F600};
    const QString emoji = QString::fromUcs4(emojiCp, 1);
    const QString codeLine = QStringLiteral("MM") +
                             QStringLiteral("中") + emoji +
                             QStringLiteral("MM");
    const QString markdownText =
        QStringLiteral("普通中\n\n```cpp\n") + codeLine +
        QStringLiteral("\n```\n\n行内 `x") + QStringLiteral("中") +
        QStringLiteral("y` 尾\n");
    WritingPage page;
    page.resize(900, 400);
    page.show();
    QCoreApplication::processEvents();
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");
    Markdown::read(doc, markdownText);
    std::unique_ptr<QTextDocument> twin(doc->clone());
    page.applyMonoSpacing();
    QVERIFY(Markdown::hasMonoSpacing(doc));
    QVERIFY(!Markdown::hasMonoSpacing(twin.get()));

    auto codeWideWidth = [&page, doc](const QString &glyph) {
      for (auto b = doc->begin(); b.isValid(); b = b.next()) {
        if (!Markdown::code(b))
          continue;
        const int at = b.text().indexOf(glyph);
        if (at < 0)
          continue;
        QTextCursor from(doc), to(doc);
        from.setPosition(b.position() + at);
        to.setPosition(b.position() + at + glyph.length());
        return page.cursorRect(to).x() - page.cursorRect(from).x();
      }
      return -1;
    };
    QCoreApplication::processEvents();
    const int zhongWidth = codeWideWidth(QStringLiteral("中"));
    const int emojiWidth = codeWideWidth(emoji);
    QVERIFY(zhongWidth > 0 && emojiWidth > 0);

    // Exports from the spaced document are identical to exports
    // from its never-spaced twin: no derived state leaks.
    const QString markdownExport = Markdown::write(doc);
    QCOMPARE(markdownExport, Markdown::write(twin.get()));
    QString richExport = RichDocument::write(doc);
    const QString richTwin = RichDocument::write(twin.get());
    auto firstDifference = [](const QString &a, const QString &b) {
      const int n = qMin(a.size(), b.size());
      int at = 0;
      while (at < n && a.at(at) == b.at(at))
        ++at;
      return QStringLiteral("at %1: %2 !~= %3")
          .arg(at)
          .arg(a.mid(qMax(0, at - 20), 60))
          .arg(b.mid(qMax(0, at - 20), 60));
    };
    QVERIFY2(richExport == richTwin,
             qPrintable(firstDifference(richExport, richTwin)));
    QVERIFY(!richExport.contains(QStringLiteral("letter-spacing"),
                                  Qt::CaseInsensitive));

    // Repeated rich and Markdown round trips: loading drops the
    // derived spacing, applying recomputes it, and both the layout
    // width and the exported bytes are stable.
    for (int i = 0; i < 3; ++i) {
      QVERIFY(RichDocument::read(doc, richExport));
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        if (Markdown::code(b))
          for (auto it = b.begin(); !it.atEnd(); ++it)
            QVERIFY(!it.fragment().charFormat().hasProperty(
                MonoMeta::CjkSpacing));
      page.applyMonoSpacing();
      QCoreApplication::processEvents();
      QCOMPARE(codeWideWidth(QStringLiteral("中")), zhongWidth);
      QCOMPARE(codeWideWidth(emoji), emojiWidth);
      const QString richAgain = RichDocument::write(doc);
      // Qt's HTML writer normalises its own output on the first
      // reload (e.g. table attributes); from then on the round
      // trip is a byte fixed point, and the widths above stay put.
      if (i == 0)
        richExport = richAgain;
      else
        QVERIFY2(richAgain == richExport,
                 qPrintable(firstDifference(richAgain, richExport)));

      Markdown::read(doc, markdownExport);
      page.applyMonoSpacing();
      QCoreApplication::processEvents();
      QCOMPARE(codeWideWidth(QStringLiteral("中")), zhongWidth);
      QCOMPARE(codeWideWidth(emoji), emojiWidth);
      QCOMPARE(Markdown::write(doc), markdownExport);
    }
  }



  void monoClipboardRichStripsDerivedSpacing() {
    WritingPage page;
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");
    doc->setPlainText(QStringLiteral("中a中"));
    {
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      all.setCharFormat(codeFormat);
      QTextCursor block(doc->begin());
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      block.setBlockFormat(bf);
    }
    page.applyMonoSpacing();
    QVERIFY(charFormatAt(doc, 0).hasProperty(MonoMeta::CjkSpacing));
    {
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      page.setTextCursor(all);
    }
    page.copyRich();
    QCoreApplication::processEvents();
    const auto *mime = QApplication::clipboard()->mimeData();
    if (!mime ||
        !mime->hasFormat(QStringLiteral("application/x-guidance-rich")))
      QSKIP("native clipboard unavailable in this environment");
    QVERIFY(!mime->html().contains(QStringLiteral("letter-spacing"),
                                   Qt::CaseInsensitive));
    QTextDocument restored;
    QVERIFY(RichDocument::read(
        &restored,
        QString::fromUtf8(mime->data(
            QStringLiteral("application/x-guidance-rich")))));
    QVERIFY(restored.toPlainText().contains(QStringLiteral("中a中")));
    for (auto b = restored.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        QVERIFY(!it.fragment().charFormat().hasProperty(
            MonoMeta::CjkSpacing));
  }



  void monoMaliciousDerivedAttributesAreBounded() {
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    // Absurd point sizes are unmeasurable, never amplified.
    QFont absurd = fixed;
    absurd.setPointSizeF(100000.0);
    QVERIFY(!MonoMetrics::adjustmentForFont(absurd, QStringLiteral("中"))
                 .valid);

    WritingPage page;
    auto *doc = page.document();
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");
    doc->setPlainText(QStringLiteral("中a"));
    {
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      codeFormat.setFontPointSize(100000.0);
      all.setCharFormat(codeFormat);
      QTextCursor block(doc->begin());
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      block.setBlockFormat(bf);
    }
    page.applyMonoSpacing();
    QVERIFY(!charFormatAt(doc, 0).hasProperty(MonoMeta::CjkSpacing));

    // Invented mono metadata keys are ignored by the strict rich
    // reader, and an absurd stored inline point size stays inert.
    QJsonArray inlineRuns;
    {
      QJsonArray run;
      run << 0 << 1 << true << QStringLiteral("Courier New") << 1e20;
      inlineRuns << run;
    }
    QJsonObject meta;
    meta["block"] = 0;
    meta["monoSpacing"] = QJsonArray{0, 999999};
    meta["mono"] = QJsonArray{1e20};
    meta["inline"] = inlineRuns;
    QJsonArray blocks{meta};
    const QString rich = QStringLiteral("<p>") + QStringLiteral("中") +
                         QStringLiteral("x</p>\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    QTextDocument plain;
    QVERIFY(RichDocument::read(&plain, rich));
    QCOMPARE(plain.toPlainText(), QStringLiteral("中x"));
    for (auto b = plain.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        QVERIFY(!it.fragment().charFormat().hasProperty(
            MonoMeta::CjkSpacing));
        QVERIFY(!it.fragment().charFormat().hasProperty(
            QTextFormat::FontLetterSpacing));
      }

    // A huge letter-spacing coming from HTML on a code glyph is
    // replaced by the bounded derived spacing when the editor
    // recomputes it (it carries no derived marker of ours).
    const QString hostile =
        QStringLiteral("<p><span style=\"letter-spacing:9999pt\">") +
        QStringLiteral("中") + QStringLiteral("</span></p>\n<!--Guidance:") +
        QJsonDocument(QJsonArray{}).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    doc->setDefaultFont(fixed);
    QVERIFY(RichDocument::read(doc, hostile));
    {
      QTextCursor block(doc->begin());
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      block.setBlockFormat(bf);
      QTextCursor all(doc);
      all.setPosition(block.position());
      all.setPosition(block.position() + 1, QTextCursor::KeepAnchor);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      all.mergeCharFormat(codeFormat);
    }
    page.applyMonoSpacing();
    const auto applied = charFormatAt(doc, doc->begin().position());
    QVERIFY(applied.hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(qAbs(applied.fontLetterSpacing()) <= 12.0);
  }



  void monoSourceModeSyncSpacingAndUndoRedo() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    QStringList edited;
    editor.edited = [&edited](const QString &body, const QString &) {
      edited << body;
    };
    editor.resize(900, 600);
    editor.show();
    QCoreApplication::processEvents();
    QString body = QStringLiteral("普通中\n\n```\nMM中MM\n```\n\n行内 `x") +
                   QStringLiteral("中") +
                   QStringLiteral("y` 尾\n\n```\n");
    for (int i = 0; i < 120; ++i)
      body += QStringLiteral("中\n");
    body += QStringLiteral("```\n");
    editor.load(body, QString());
    editor.setSourceMode(true);
    QVERIFY(editor.isSourceMode());
    QCoreApplication::processEvents();
    auto *sourceEdit = editor.findChild<QMarkdownTextEdit *>();
    QVERIFY(sourceEdit && sourceEdit->highlighter());
    sourceEdit->highlighter()->rehighlight();
    QCoreApplication::processEvents();
    auto *srcDoc = sourceDocumentOf(editor);
    QVERIFY(srcDoc);

    // Widget font, document default and rich default size agree.
    const double richPoint =
        richDocumentOf(editor)->defaultFont().pointSizeF();
    QVERIFY(richPoint > 0);
    QVERIFY(qFuzzyCompare(sourceEdit->font().pointSizeF(), richPoint));
    QVERIFY(qFuzzyCompare(srcDoc->defaultFont().pointSizeF(), richPoint));
    // Normal source text follows the document default standard font; code
    // ranges use the monospace format configured by the highlighter.
    QCOMPARE(sourceEdit->font().families(),
             richDocumentOf(editor)->defaultFont().families());
    QCOMPARE(srcDoc->defaultFont().families(),
             richDocumentOf(editor)->defaultFont().families());

    auto forceSourceLayout = [&](int pos) {
      // The syntax highlighter formats a block when it is laid out;
      // cursorRect (and an explicit block layout for off-screen
      // lines) forces that like a paint would.
      QTextCursor cursor(srcDoc);
      cursor.setPosition(pos);
      sourceEdit->setTextCursor(cursor);
      sourceEdit->centerCursor();
      sourceEdit->cursorRect(cursor);
      const auto block = srcDoc->findBlock(pos);
      if (block.isValid() && block.layout())
        (void)block.layout()->boundingRect();
    };
    // Syntax-highlighter formats live in the block layout's
    // additional formats, not in document fragments.
    auto sourceFormatAt = [&](int pos) {
      forceSourceLayout(pos);
      const auto block = srcDoc->findBlock(pos);
      if (block.isValid() && block.layout()) {
        for (const auto &extra : block.layout()->formats()) {
          if (pos >= block.position() + extra.start &&
              pos < block.position() + extra.start + extra.length)
            return extra.format;
        }
      }
      return QTextCharFormat();
    };
    auto sourceSpacingMatches = [&](int pos, const QString &glyph) {
      const auto f = sourceFormatAt(pos);
      if (!f.hasProperty(MonoMeta::CjkSpacing))
        return false;
      const auto adj = MonoMetrics::adjustmentForFont(
          MonoMetrics::codeFontFor(f, srcDoc->defaultFont()), glyph);
      return adj.valid &&
             qAbs(f.fontLetterSpacing() - adj.letterSpacingPoints) < 1e-6;
    };
    int codeLinePos = -1;
    int plainPos = -1;
    int inlinePos = -1;
    int longLinePos = -1;
    int longLinesSeen = 0;
    for (auto b = srcDoc->begin(); b.isValid(); b = b.next()) {
      if (b.text() == QStringLiteral("MM中MM"))
        codeLinePos = b.position() + 2;
      else if (b.text().startsWith(QStringLiteral("普通")))
        plainPos = b.position() + 2;
      else if (b.text().contains(QStringLiteral("`x")))
        inlinePos = b.position() + b.text().indexOf(QStringLiteral("中"));
      else if (b.text() == QStringLiteral("中")) {
        ++longLinesSeen;
        if (longLinesSeen == 60)
          longLinePos = b.position();
      }
    }
    QVERIFY(codeLinePos > 0 && plainPos > 0 && inlinePos > 0 &&
            longLinePos > 0);
    QVERIFY(sourceSpacingMatches(codeLinePos, QStringLiteral("中")));
    QVERIFY(!sourceFormatAt(plainPos).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(sourceSpacingMatches(inlinePos, QStringLiteral("中")));
    QVERIFY(sourceSpacingMatches(longLinePos, QStringLiteral("中")));

    // Zoom in source mode resyncs font size and spacing together.
    bool zoomed = false;
    for (auto *action : editor.findChildren<QAction *>())
      if (action->text() == QStringLiteral("放大")) {
        action->trigger();
        zoomed = true;
        break;
      }
    QVERIFY(zoomed);
    QCoreApplication::processEvents();
    sourceEdit->highlighter()->rehighlight();
    QCoreApplication::processEvents();
    QVERIFY(qFuzzyCompare(sourceEdit->font().pointSizeF(),
                          richDocumentOf(editor)->defaultFont().pointSizeF()));
    QVERIFY(sourceSpacingMatches(codeLinePos, QStringLiteral("中")));

    // Typing a wide glyph in source code: one undo step, spacing
    // reapplied by the highlighter (also after a forced rehighlight).
    const int stepsBefore = srcDoc->availableUndoSteps();
    int codeLineEnd = -1;
    for (auto b = srcDoc->begin(); b.isValid(); b = b.next())
      if (b.text() == QStringLiteral("MM中MM"))
        codeLineEnd = b.position() + b.length() - 1;
    QVERIFY(codeLineEnd > 0);
    {
      QTextCursor cursor(srcDoc);
      cursor.setPosition(codeLineEnd);
      cursor.insertText(QStringLiteral("中"));
    }
    QCOMPARE(srcDoc->availableUndoSteps(), stepsBefore + 1);
    QCoreApplication::processEvents();
    sourceEdit->highlighter()->rehighlight();
    QCoreApplication::processEvents();
    QVERIFY(sourceSpacingMatches(codeLineEnd, QStringLiteral("中")));

    srcDoc->undo();
    QCoreApplication::processEvents();
    bool lineRestored = false;
    for (auto b = srcDoc->begin(); b.isValid(); b = b.next())
      if (b.text() == QStringLiteral("MM中MM"))
        lineRestored = true;
    QVERIFY(lineRestored);
    QVERIFY(srcDoc->isRedoAvailable());
    srcDoc->redo();
    QCoreApplication::processEvents();
    sourceEdit->highlighter()->rehighlight();
    QCoreApplication::processEvents();
    QVERIFY(sourceSpacingMatches(codeLineEnd, QStringLiteral("中")));

    // Back to rich: rendering recomputes the same spacing.
    editor.setSourceMode(false);
    QVERIFY(!editor.isSourceMode());
    auto *richDoc = richDocumentOf(editor);
    int richCodePos = -1;
    for (auto b = richDoc->begin(); b.isValid(); b = b.next())
      if (Markdown::code(b) && b.text().startsWith(QStringLiteral("MM")))
        richCodePos = b.position() + b.text().indexOf(QStringLiteral("中"));
    QVERIFY(richCodePos > 0);
    const auto richFormat = charFormatAt(richDoc, richCodePos);
    QVERIFY(richFormat.hasProperty(MonoMeta::CjkSpacing));
    const auto richAdj = MonoMetrics::adjustmentForFont(
        MonoMetrics::codeFontFor(richFormat, richDoc->defaultFont()), QStringLiteral("中"));
    QVERIFY(richAdj.valid);
    QVERIFY(qAbs(richFormat.fontLetterSpacing() -
                 richAdj.letterSpacingPoints) < 1e-6);
    // Undo/redo still operate on the rich document after the switch.
    richDoc->undo();
    richDoc->redo();
    QCoreApplication::processEvents();
    // Restore the persisted zoom this test changed so later suites
    // exercise the default 100% zoom.
    preferences().setValue("zoom", 0);
    preferences().sync();
  }



  void sourceModeFontsAreConfigurableByRole() {
    const QStringList standardQueue{
        QStringLiteral("SourceStandardTestFont"),
        QStringLiteral("SourceStandardFallbackFont")};
    const QStringList codeQueue{
        QStringLiteral("SourceCodeTestFont"),
        QStringLiteral("SourceCodeCJKFallbackFont")};
    auto clearPrefs = [] {
      preferences().remove(PreferenceKey::kSourceFontOverride);
      preferences().remove(PreferenceKey::kSourceFontQueue);
      preferences().remove(PreferenceKey::kSourceCodeFontOverride);
      preferences().remove(PreferenceKey::kSourceCodeFontQueue);
    };
    clearPrefs();
    auto cleanup = qScopeGuard([&] {
      clearPrefs();
      preferences().setValue(PreferenceKey::kZoom, 0);
      preferences().sync();
      // Restore the static highlighter formats used by other tests.
      Editor resetEditor;
      Q_UNUSED(resetEditor);
    });
    preferences().setValue(PreferenceKey::kSourceFontOverride, true);
    preferences().setValue(PreferenceKey::kSourceFontQueue, standardQueue);
    preferences().setValue(PreferenceKey::kSourceCodeFontOverride, true);
    preferences().setValue(PreferenceKey::kSourceCodeFontQueue, codeQueue);

    {
      Editor editor;
      editor.resize(900, 600);
      editor.show();
      QCoreApplication::processEvents();
      const QString body = QStringLiteral(
          "# 标题\n\n"
          "正文 `inline 中` 与 **强调**\n\n"
          "| 列A | 列B |\n"
          "|---|---|\n"
          "| 表格中 | 文 |\n\n"
          "```cpp\n"
          "int 中 = 1;\n"
          "```\n");
      editor.load(body, QString());
      editor.setSourceMode(true);
      QCoreApplication::processEvents();
      auto *source = editor.findChild<QMarkdownTextEdit *>();
      QVERIFY(source);
      QVERIFY(source->highlighter());
      source->highlighter()->rehighlight();
      QCoreApplication::processEvents();
      QTextDocument *doc = sourceDocumentOf(editor);
      QVERIFY(doc);
      QCOMPARE(source->font().families(), standardQueue);
      QCOMPARE(doc->defaultFont().families(), standardQueue);
      QVERIFY(!source->hangingIndentEnabled());

      auto formatAt = [&](int pos) {
        QTextCursor cursor(doc);
        cursor.setPosition(pos);
        source->setTextCursor(cursor);
        source->centerCursor();
        source->cursorRect(cursor);
        const QTextBlock block = doc->findBlock(pos);
        if (block.isValid() && block.layout()) {
          (void)block.layout()->boundingRect();
          for (const auto &extra : block.layout()->formats()) {
            if (pos >= block.position() + extra.start &&
                pos < block.position() + extra.start + extra.length)
              return extra.format;
          }
        }
        return QTextCharFormat();
      };

      int normalPos = -1, inlinePos = -1, tablePos = -1, codePos = -1;
      for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        if (b.text().startsWith(QStringLiteral("正文")))
          normalPos = b.position() + b.text().indexOf(QStringLiteral("正文"));
        if (b.text().contains(QStringLiteral("`inline 中`")))
          inlinePos =
              b.position() + b.text().indexOf(QStringLiteral("中"));
        if (b.text().contains(QStringLiteral("表格中")))
          tablePos =
              b.position() + b.text().indexOf(QStringLiteral("表格中"));
        if (b.text().startsWith(QStringLiteral("int 中")))
          codePos = b.position() + b.text().indexOf(QStringLiteral("中"));
      }
      QVERIFY(normalPos >= 0 && inlinePos >= 0 && tablePos >= 0 &&
              codePos >= 0);

      const QTextCharFormat normalFormat = formatAt(normalPos);
      const QTextCharFormat inlineFormat = formatAt(inlinePos);
      const QTextCharFormat tableFormat = formatAt(tablePos);
      const QTextCharFormat codeFormat = formatAt(codePos);
      QVERIFY(!normalFormat.fontFixedPitch());
      QVERIFY(!normalFormat.hasProperty(MonoMeta::CjkSpacing));
      QVERIFY(inlineFormat.fontFixedPitch());
      QCOMPARE(inlineFormat.fontFamilies().toStringList(), codeQueue);
      QVERIFY(inlineFormat.hasProperty(MonoMeta::CjkSpacing));
      QVERIFY(codeFormat.fontFixedPitch());
      QCOMPARE(codeFormat.fontFamilies().toStringList(), codeQueue);
      QVERIFY(codeFormat.hasProperty(MonoMeta::CjkSpacing));
      QVERIFY(!tableFormat.fontFixedPitch());
      QVERIFY(tableFormat.fontFamilies().toStringList() != codeQueue);
      QVERIFY(!tableFormat.hasProperty(MonoMeta::CjkSpacing));

      // Tab stops are computed from the configured monospace font.
      QFont expectedCode;
      expectedCode.setFamilies(codeQueue);
      expectedCode.setFixedPitch(true);
      expectedCode.setStyleHint(QFont::Monospace);
      expectedCode.setPointSizeF(doc->defaultFont().pointSizeF());
      const qreal expectedTab =
          4.0 * QFontMetricsF(expectedCode).horizontalAdvance(QLatin1Char(' '));
      QVERIFY(qAbs(source->tabStopDistance() - expectedTab) < 0.01);

      // Zoom keeps the configured families while updating the point size.
      const qreal beforeZoom =
          richDocumentOf(editor)->defaultFont().pointSizeF();
      bool zoomed = false;
      for (auto *action : editor.findChildren<QAction *>())
        if (action->text() == QStringLiteral("放大")) {
          action->trigger();
          zoomed = true;
          break;
        }
      QVERIFY(zoomed);
      QCoreApplication::processEvents();
      source->highlighter()->rehighlight();
      QCoreApplication::processEvents();
      QVERIFY(richDocumentOf(editor)->defaultFont().pointSizeF() >
              beforeZoom + 0.01);
      QCOMPARE(source->font().families(), standardQueue);
      QCOMPARE(formatAt(codePos).fontFamilies().toStringList(), codeQueue);
      QVERIFY(qFuzzyCompare(source->font().pointSizeF(),
                            richDocumentOf(editor)->defaultFont().pointSizeF()));
    }
  }

  void sourceViewDisablesTemporaryHangingIndentLayout() {
    Editor editor;
    editor.resize(360, 420);
    editor.show();
    QCoreApplication::processEvents();
    const QString longItem = QStringLiteral(
        "1. 这是一个很长的列表项，用来触发源码视图的自动换行，包含中文、"
        "English words 和 `inline code`，继续重复以避免只有一行。").repeated(4);
    const QString body = longItem + QStringLiteral("\n2. 第二项同样很长，") +
                         QStringLiteral("继续重复文本以触发多行换行。").repeated(4) +
                         QStringLiteral("\n\n普通段落结束。\n");
    editor.load(body, QString());
    editor.setSourceMode(true);
    QCoreApplication::processEvents();
    auto *source = editor.findChild<QMarkdownTextEdit *>();
    QVERIFY(source);
    QVERIFY(!source->hangingIndentEnabled());

    QTextDocument *doc = sourceDocumentOf(editor);
    const QTextBlock block = doc->firstBlock();
    QVERIFY(block.isValid());
    QVERIFY(block.layout());
    QVERIFY(block.layout()->lineCount() > 1);

    auto lineGeometry = [](const QTextBlock &b) {
      QVector<QPair<qreal, qreal>> result;
      for (int i = 0; i < b.layout()->lineCount(); ++i) {
        const QTextLine line = b.layout()->lineAt(i);
        result.append({line.position().x(), line.position().y()});
      }
      return result;
    };
    const int initialLineCount = block.layout()->lineCount();
    const auto initialGeometry = lineGeometry(block);
    const QRectF initialBounds = block.layout()->boundingRect();

    // Painting and clicking must not temporarily mutate the block layout
    // used by QPlainTextDocumentLayout.
    QVERIFY(!source->viewport()->grab().isNull());
    QCoreApplication::processEvents();
    QCOMPARE(block.layout()->lineCount(), initialLineCount);
    QCOMPARE(lineGeometry(block), initialGeometry);
    QCOMPARE(block.layout()->boundingRect(), initialBounds);

    const QRect firstLineRect = source->cursorRect(QTextCursor(block));
    QTest::mouseClick(source->viewport(), Qt::LeftButton, Qt::NoModifier,
                      firstLineRect.center());
    QCoreApplication::processEvents();
    QCOMPARE(block.layout()->lineCount(), initialLineCount);
    QCOMPARE(lineGeometry(block), initialGeometry);
    QCOMPARE(block.layout()->boundingRect(), initialBounds);
  }

  void monoRangeInvalidationKeepsSpacingCorrect() {
    WritingPage page;
    page.resize(900, 400);
    page.show();
    QCoreApplication::processEvents();
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setStyleHint(QFont::Monospace);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0) ||
        !(MonoMetrics::pixelsPerPointForFont(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");

    doc->setPlainText(QStringLiteral("MM中MM\nplain中\n中x"));
    auto makeCodeBlock = [&doc, &fixed](int number) {
      const auto block = doc->findBlockByNumber(number);
      QTextCursor all(block);
      all.setPosition(block.position());
      all.setPosition(block.position() + block.length() - 1,
                      QTextCursor::KeepAnchor);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      all.setCharFormat(codeFormat);
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QStringLiteral("cpp"));
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      QTextCursor cursor(block);
      cursor.setBlockFormat(bf);
    };
    makeCodeBlock(0);
    makeCodeBlock(2);
    doc->clearUndoRedoStacks();
    doc->setModified(false);
    page.applyMonoSpacing();
    QCoreApplication::processEvents();
    const int b0 = doc->findBlockByNumber(0).position();
    QVERIFY(charFormatAt(doc, b0 + 2).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(!charFormatAt(doc, doc->findBlockByNumber(1).position() + 5)
                 .hasProperty(MonoMeta::CjkSpacing));

    // Editing inside a code block: the pass is range-scheduled,
    // and the newly typed wide glyph gets its spacing.
    {
      QTextCursor cursor(doc);
      cursor.setPosition(b0 + 5);
      cursor.insertText(QStringLiteral("中"));
      QCoreApplication::processEvents();
      QVERIFY(charFormatAt(doc, b0 + 5).hasProperty(MonoMeta::CjkSpacing));
    }
    // Editing plain text stays unspaced.
    {
      const int b1 = doc->findBlockByNumber(1).position();
      QTextCursor cursor(doc);
      cursor.setPosition(b1 + 6);
      cursor.insertText(QStringLiteral("中"));
      QCoreApplication::processEvents();
      QVERIFY(!charFormatAt(doc, b1 + 6).hasProperty(MonoMeta::CjkSpacing));
    }
    // Switching the plain block to a code block (block-format
    // change) brings its wide glyphs under spacing.
    makeCodeBlock(1);
    QCoreApplication::processEvents();
    const int b1 = doc->findBlockByNumber(1).position();
    QVERIFY(charFormatAt(doc, b1 + 5).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(charFormatAt(doc, b1 + 6).hasProperty(MonoMeta::CjkSpacing));

    // Splitting a code block: the new block is processed too, and
    // blocks after it keep their (shifted) cached state.
    {
      QTextCursor cursor(doc);
      cursor.setPosition(b0 + 3);
      cursor.insertText(QStringLiteral("\n中"));
      QCoreApplication::processEvents();
      QCOMPARE(doc->blockCount(), 4);
      const int nb = doc->findBlockByNumber(1).position();
      QVERIFY(charFormatAt(doc, nb).hasProperty(MonoMeta::CjkSpacing));
      const int last = doc->findBlockByNumber(3).position();
      QVERIFY(charFormatAt(doc, last).hasProperty(MonoMeta::CjkSpacing));
    }
    // Undoing the split restores the earlier layout and spacing.
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(doc->blockCount(), 3);
    QVERIFY(charFormatAt(doc, b0 + 2).hasProperty(MonoMeta::CjkSpacing));

    // Zoom (default font size + forced pass) restabilises values.
    QFont bigger = fixed;
    bigger.setPointSizeF(18.0);
    doc->setDefaultFont(bigger);
    page.applyMonoSpacing();
    const QFont expected =
        MonoMetrics::codeFontFor(charFormatAt(doc, b0), doc->defaultFont());
    const auto adj =
        MonoMetrics::adjustmentForFont(expected, QStringLiteral("中"));
    QVERIFY(adj.valid);
    QVERIFY(qAbs(charFormatAt(doc, b0 + 2).fontLetterSpacing() -
                 adj.letterSpacingPoints) < 1e-6);
  }



  void undoTrimKeepsMultiCommandBlockIntact() {
    // The middle edit block holds three commands (insertions at
    // disjoint positions, so Qt cannot merge them into one). Trimming
    // to two steps must drop only the oldest whole block, leaving the
    // multi-command block undoable/redoable as a single step. The old
    // per-command trimming cut that block in half.
    QTextDocument doc;
    QTextCursor cursor(&doc);
    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral("A"));
    cursor.endEditBlock();
    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral("B"));
    cursor.setPosition(0);
    cursor.insertText(QStringLiteral("X"));
    cursor.setPosition(2);
    cursor.insertText(QStringLiteral("Y"));
    cursor.endEditBlock();
    cursor.setPosition(4);
    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral("E"));
    cursor.endEditBlock();
    QCOMPARE(doc.toPlainText(), QStringLiteral("XAYBE"));
    const int rawBefore =
        QTextDocumentPrivate::get(&doc)->undoStack.size();
    QVERIFY(rawBefore >= 5);

    trimUndoHistory(&doc, 2);
    // Only the oldest single-command block was removed.
    QCOMPARE(QTextDocumentPrivate::get(&doc)->undoStack.size(),
             rawBefore - 1);
    doc.undo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("XAYB"));
    QVERIFY(doc.isUndoAvailable());
    doc.undo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("A"));
    QVERIFY(!doc.isUndoAvailable());
    doc.redo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("XAYB"));
    doc.redo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("XAYBE"));
    QVERIFY(!doc.isRedoAvailable());
  }



  void undoTrimRemovesOldestWholeBlocks() {
    QTextDocument doc;
    QTextCursor cursor(&doc);
    for (const QString &text :
         {QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3")}) {
      cursor.setPosition(0);
      cursor.beginEditBlock();
      cursor.insertText(text);
      cursor.endEditBlock();
    }
    QCOMPARE(doc.toPlainText(), QStringLiteral("321"));
    doc.setModified(false);
    QVERIFY(!doc.isModified());

    trimUndoHistory(&doc, 2);
    QCOMPARE(doc.availableUndoSteps(), 2);
    QVERIFY(!doc.isModified());
    doc.undo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("21"));
    QVERIFY(doc.isModified());
    doc.undo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("1"));
    QVERIFY(!doc.isUndoAvailable());
    doc.redo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("21"));
    doc.redo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("321"));
    QVERIFY(!doc.isRedoAvailable());
  }



  void undoTrimEdgeCases() {
    trimUndoHistory(nullptr, 5);
    QTextDocument empty;
    trimUndoHistory(&empty, 5);
    trimUndoHistory(&empty, 0);
    trimUndoHistory(&empty, -1);
    QVERIFY(!empty.isUndoAvailable());
    QVERIFY(empty.toPlainText().isEmpty());

    // Zero/negative limits are a no-op, and an oversized limit keeps
    // every step.
    QTextDocument doc;
    QTextCursor cursor(&doc);
    cursor.insertText(QStringLiteral("hi"));
    trimUndoHistory(&doc, 0);
    trimUndoHistory(&doc, -3);
    trimUndoHistory(&doc, 100);
    doc.undo();
    QVERIFY(doc.toPlainText().isEmpty());
    doc.redo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("hi"));

    // Commands in the redo tail do not count towards the undo limit:
    // after undoing "C", trimming to one step drops only "A".
    QTextDocument redoDoc;
    QTextCursor redoCursor(&redoDoc);
    for (const QString &text :
         {QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")}) {
      redoCursor.setPosition(0);
      redoCursor.beginEditBlock();
      redoCursor.insertText(text);
      redoCursor.endEditBlock();
    }
    QCOMPARE(redoDoc.toPlainText(), QStringLiteral("CBA"));
    redoDoc.undo();
    QCOMPARE(redoDoc.toPlainText(), QStringLiteral("BA"));
    trimUndoHistory(&redoDoc, 1);
    QVERIFY(redoDoc.isUndoAvailable());
    QVERIFY(redoDoc.isRedoAvailable());
    redoDoc.undo();
    QCOMPARE(redoDoc.toPlainText(), QStringLiteral("A"));
    redoDoc.redo();
    QCOMPARE(redoDoc.toPlainText(), QStringLiteral("BA"));
    redoDoc.redo();
    QCOMPARE(redoDoc.toPlainText(), QStringLiteral("CBA"));
    QVERIFY(!redoDoc.isRedoAvailable());
  }



  void undoTrimSavedMarkerInsideRemovedPrefix() {
    auto insertBlock = [](QTextDocument &document, const QString &text) {
      QTextCursor cursor(&document);
      cursor.setPosition(0);
      cursor.beginEditBlock();
      cursor.insertText(text);
      cursor.endEditBlock();
    };
    // Initial saved marker (position 0): trimming the first block
    // makes the original empty state unreachable, so undoing the
    // retained block must still report the document as modified.
    {
      QTextDocument doc;
      insertBlock(doc, QStringLiteral("1"));
      insertBlock(doc, QStringLiteral("2"));
      QVERIFY(doc.isModified());
      trimUndoHistory(&doc, 1);
      doc.undo();
      QCOMPARE(doc.toPlainText(), QStringLiteral("1"));
      QVERIFY(doc.isModified());
    }
    // Marker saved after the first block, then two more blocks:
    // trimming to one step removes the marked state itself.
    {
      QTextDocument doc;
      insertBlock(doc, QStringLiteral("1"));
      doc.setModified(false);
      QVERIFY(!doc.isModified());
      insertBlock(doc, QStringLiteral("2"));
      insertBlock(doc, QStringLiteral("3"));
      trimUndoHistory(&doc, 1);
      doc.undo();
      QCOMPARE(doc.toPlainText(), QStringLiteral("21"));
      QVERIFY(doc.isModified());
    }
    // Boundary: the marked state is exactly at the end of the
    // removed prefix, so it becomes the new stack bottom and
    // undoing everything retained reaches it again.
    {
      QTextDocument doc;
      insertBlock(doc, QStringLiteral("1"));
      doc.setModified(false);
      insertBlock(doc, QStringLiteral("2"));
      insertBlock(doc, QStringLiteral("3"));
      trimUndoHistory(&doc, 2);
      doc.undo();
      QVERIFY(doc.isModified());
      doc.undo();
      QCOMPARE(doc.toPlainText(), QStringLiteral("1"));
      QVERIFY(!doc.isModified());
    }
  }



  void applyWithoutUndoPreservesRedoTailAndModifiedSignal() {
    struct CustomItem : QAbstractUndoItem {
      static int &undoCount() { static int n = 0; return n; }
      static int &redoCount() { static int n = 0; return n; }
      static int &destroyCount() { static int n = 0; return n; }
      ~CustomItem() override { ++destroyCount(); }
      void undo() override { ++undoCount(); }
      void redo() override { ++redoCount(); }
    };
    // Direct helper use: a custom undo item sitting in the redo
    // tail must survive a derived format edit, and the final
    // modificationChanged must report the restored (unmodified)
    // state rather than the derived edit's intermediate dirty mark.
    {
      CustomItem::undoCount() = CustomItem::redoCount() =
          CustomItem::destroyCount() = 0;
      QTextDocument doc;
      QTextCursor cursor(&doc);
      cursor.insertText(QStringLiteral("A"));
      QTextDocumentPrivate::get(&doc)->appendUndoItem(new CustomItem);
      cursor.setPosition(1);
      cursor.insertText(QStringLiteral("B"));
      doc.setModified(false);
      doc.undo();
      doc.undo();
      QCOMPARE(doc.toPlainText(), QStringLiteral("A"));
      QVERIFY(doc.isRedoAvailable());
      QVERIFY(doc.isModified());
      const int steps = doc.availableUndoSteps();
      // Listener state starts at the current value; a signal is
      // only owed when the derived edit flipped it mid-apply.
      bool listenerModified = doc.isModified();
      connect(&doc, &QTextDocument::modificationChanged, &doc,
              [&](bool m) { listenerModified = m; });
      applyWithoutUndo(&doc, [&] {
        QTextCursor edit(&doc);
        edit.beginEditBlock();
        edit.setPosition(0);
        edit.setPosition(1, QTextCursor::KeepAnchor);
        QTextCharFormat format;
        format.setFontWeight(QFont::Bold);
        edit.setCharFormat(format);
        edit.endEditBlock();
      });
      QCOMPARE(CustomItem::destroyCount(), 0);
      QCOMPARE(doc.availableUndoSteps(), steps);
      QVERIFY(doc.isRedoAvailable());
      QVERIFY(doc.isModified());
      QCOMPARE(listenerModified, doc.isModified());
      doc.redo();
      QCOMPARE(CustomItem::redoCount(), 1);
      doc.redo();
      QCOMPARE(doc.toPlainText(), QStringLiteral("AB"));
      QVERIFY(!doc.isRedoAvailable());
      QCOMPARE(CustomItem::destroyCount(), 0);
    }
    // Unmodified document: the terminal signal is false again.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("hi"));
      doc.clearUndoRedoStacks();
      doc.setModified(false);
      QList<bool> seen;
      connect(&doc, &QTextDocument::modificationChanged, &doc,
              [&seen](bool m) { seen << m; });
      applyWithoutUndo(&doc, [&] {
        QTextCursor edit(&doc);
        edit.setPosition(0);
        edit.setPosition(2, QTextCursor::KeepAnchor);
        QTextCharFormat format;
        format.setFontWeight(QFont::Bold);
        edit.setCharFormat(format);
      });
      QVERIFY(!doc.isModified());
      QCOMPARE(doc.availableUndoSteps(), 0);
      QVERIFY(!seen.isEmpty());
      QCOMPARE(seen.last(), false);
    }
    // The monospace derived-spacing pass goes through the same
    // helper: with a custom item in the redo tail, applying the
    // spacing must neither destroy it nor truncate the tail.
    {
      CustomItem::undoCount() = CustomItem::redoCount() =
          CustomItem::destroyCount() = 0;
      WritingPage page;
      auto *doc = page.document();
      QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
      if (fixed.families().isEmpty())
        QSKIP("no fixed-pitch system font on this machine");
      fixed.setFixedPitch(true);
      fixed.setPointSizeF(12.0);
      doc->setDefaultFont(fixed);
      if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
        QSKIP("fixed-pitch font cannot be measured on this machine");
      doc->setPlainText(QStringLiteral("中a"));
      {
        QTextCursor all(doc);
        all.select(QTextCursor::Document);
        QTextCharFormat codeFormat;
        codeFormat.setFontFamilies(fixed.families());
        codeFormat.setFontFixedPitch(true);
        all.setCharFormat(codeFormat);
        QTextCursor block(doc->begin());
        auto bf = block.blockFormat();
        bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
        bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
        block.setBlockFormat(bf);
      }
      doc->clearUndoRedoStacks();
      doc->setModified(false);
      {
        QTextCursor cursor(doc);
        cursor.setPosition(2);
        cursor.insertText(QStringLiteral("B"));
      }
      QTextDocumentPrivate::get(doc)->appendUndoItem(new CustomItem);
      {
        QTextCursor cursor(doc);
        cursor.setPosition(3);
        cursor.insertText(QStringLiteral("C"));
      }
      doc->undo();
      doc->undo();
      QVERIFY(doc->isRedoAvailable());
      bool listenerModified = doc->isModified();
      connect(doc, &QTextDocument::modificationChanged, doc,
              [&](bool m) { listenerModified = m; });
      page.applyMonoSpacing();
      QVERIFY(charFormatAt(doc, 0).hasProperty(MonoMeta::CjkSpacing));
      QCOMPARE(CustomItem::destroyCount(), 0);
      QVERIFY(doc->isRedoAvailable());
      QCOMPARE(listenerModified, doc->isModified());
      doc->redo();
      QCOMPARE(CustomItem::redoCount(), 1);
      doc->redo();
      QCOMPARE(doc->toPlainText(), QStringLiteral("中aBC"));
    }
  }



  void derivedSpacingAtUndoLimitKeepsUserSteps() {
    // Regression: at the undo limit, a derived spacing pass used
    // to fire undoCommandAdded, the trimmer then dropped the
    // oldest *user* step mid-apply, and the restored stack ended
    // up holding the derived format commands instead. The Editor
    // is required here (a bare WritingPage has no trimmer wired).
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    struct UndoLimitGuard {
      ~UndoLimitGuard() { preferences().remove("undoLimit"); }
    };
    UndoLimitGuard undoLimitGuard;
    preferences().setValue("undoLimit", 2);

    Editor editor;
    editor.edited = [](const QString &, const QString &) {};
    editor.resize(900, 600);
    editor.show();
    QCoreApplication::processEvents();
    editor.load(QStringLiteral("```cpp\n") + QStringLiteral("中a") +
                    QStringLiteral("\n```\n"),
                QString());
    QCoreApplication::processEvents();
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    auto codeBlock = [doc] {
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        if (Markdown::code(b))
          return b;
      return QTextBlock();
    };
    QVERIFY(codeBlock().isValid());
    QCOMPARE(doc->availableUndoSteps(), 0);
    auto appendInCode = [&codeBlock, doc](const QString &text) {
      const auto block = codeBlock();
      QTextCursor cursor(doc);
      cursor.setPosition(block.position() + block.length() - 1);
      cursor.beginEditBlock();
      cursor.insertText(text);
      cursor.endEditBlock();
    };
    appendInCode(QStringLiteral("1"));
    QCoreApplication::processEvents();
    appendInCode(QStringLiteral("2"));
    QCoreApplication::processEvents();
    QCOMPARE(doc->availableUndoSteps(), 2);

    // Typing a wide glyph queues a derived spacing pass; at the
    // undo limit that pass must not consume or replace user steps.
    appendInCode(QStringLiteral("中"));
    QCoreApplication::processEvents();
    QCOMPARE(codeBlock().text(),
             QStringLiteral("中a12") + QStringLiteral("中"));
    const int wideAt = codeBlock().text().lastIndexOf(QStringLiteral("中"));
    QVERIFY(wideAt > 0);
    QVERIFY(charFormatAt(doc, codeBlock().position() + wideAt)
                .hasProperty(MonoMeta::CjkSpacing));
    QCOMPARE(doc->availableUndoSteps(), 2);
    const auto *priv = QTextDocumentPrivate::get(doc);
    for (const auto &command : priv->undoStack) {
      QVERIFY(int(command.command) !=
              int(QTextUndoCommand::CharFormatChanged));
      QVERIFY(int(command.command) !=
              int(QTextUndoCommand::GroupFormatChange));
    }
    // The retained steps are the user's: undoing twice removes the
    // wide glyph and then "2", leaving the trimmed-away "1" edit
    // (the oldest) as the floor.
    doc->undo();
    QCOMPARE(codeBlock().text(), QStringLiteral("中a12"));
    doc->undo();
    QCOMPARE(codeBlock().text(), QStringLiteral("中a1"));
    QVERIFY(!doc->isUndoAvailable());
    doc->redo();
    doc->redo();
    QCOMPARE(codeBlock().text(),
             QStringLiteral("中a12") + QStringLiteral("中"));
  }

  void editorViewSwitchPreservesUndoHistory() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.resize(900, 600);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    editor.load(QStringLiteral("alpha\n\nbeta\n"), QString());
    QCoreApplication::processEvents();
    auto *rich = richDocumentOf(editor);
    QVERIFY(rich);
    {
      QTextCursor edit(rich);
      edit.movePosition(QTextCursor::End);
      edit.insertText(QStringLiteral("R"));
      editor.setActiveCursor(edit);
    }
    QCoreApplication::processEvents();
    QVERIFY(rich->availableUndoSteps() > 0);

    // A visit to the source view and back must not re-import the rich
    // document or wipe its undo history.
    editor.setSourceMode(true);
    QCoreApplication::processEvents();
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QCOMPARE(editor.activeDocument(), rich);
    QVERIFY2(rich->availableUndoSteps() > 0, "rich history lost on view round trip");
    QVERIFY(rich->toPlainText().endsWith(QStringLiteral("R")));
    rich->undo();
    QCoreApplication::processEvents();
    QVERIFY(!rich->toPlainText().endsWith(QStringLiteral("R")));
    rich->redo();
    QCoreApplication::processEvents();
    QVERIFY(rich->toPlainText().endsWith(QStringLiteral("R")));

    // Editing/undoing in source mode survives rich/source round trips.
    editor.setSourceMode(true);
    QCoreApplication::processEvents();
    auto *source = editor.findChild<QPlainTextEdit *>();
    QVERIFY(source);
    auto *sourceDoc = source->document();
    QVERIFY(sourceDoc->toPlainText().contains(QStringLiteral("R")));
    {
      QTextCursor edit(sourceDoc);
      edit.movePosition(QTextCursor::End);
      edit.insertText(QStringLiteral("S"));
      editor.setActiveCursor(edit);
    }
    QCoreApplication::processEvents();
    QVERIFY(sourceDoc->availableUndoSteps() > 0);
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    editor.setSourceMode(true);
    QCoreApplication::processEvents();
    QVERIFY2(sourceDoc->availableUndoSteps() > 0, "source history lost on view round trip");
    QVERIFY(sourceDoc->toPlainText().endsWith(QStringLiteral("S")));
    sourceDoc->undo();
    QCoreApplication::processEvents();
    QVERIFY(!sourceDoc->toPlainText().endsWith(QStringLiteral("S")));

    // Loading another entry starts with no undo history.
    editor.load(QStringLiteral("other"), QString());
    QCoreApplication::processEvents();
    QVERIFY(!richDocumentOf(editor)->isUndoAvailable());
    QVERIFY(!sourceDocumentOf(editor)->isUndoAvailable());
  }

  void richPasteOverRangeUndoesAtomically() {
    Editor editor;
    editor.edited = [](const QString &, const QString &) {};
    editor.resize(900, 600);
    editor.show();
    QCoreApplication::processEvents();
    editor.load(QStringLiteral("head\n\none **bold**\ntwo\nthree\n\nend"),
                QString());
    QCoreApplication::processEvents();
    auto *page = writingPageOf(editor);
    QVERIFY(page);
    auto *doc = page->document();
    const QString beforeText = page->toPlainText();
    const QString beforeMarkdown = Markdown::write(doc);
    const QTextCursor boldHit = doc->find(QStringLiteral("bold"));
    QVERIFY(!boldHit.isNull());
    QVERIFY(boldHit.charFormat().fontWeight() >= QFont::Bold);
    QTextCursor selection(doc);
    selection.setPosition(doc->find(QStringLiteral("one")).selectionStart());
    selection.setPosition(doc->find(QStringLiteral("three")).selectionEnd(),
                          QTextCursor::KeepAnchor);
    page->setTextCursor(selection);
    QApplication::clipboard()->setText(QStringLiteral("甲\n乙\n丙\n丁"));
    QTest::keyClick(page, Qt::Key_V, Qt::ControlModifier);
    QCoreApplication::processEvents();
    const QString pastedText = page->toPlainText();
    QVERIFY(pastedText.contains(QStringLiteral("甲")));
    QVERIFY(pastedText.contains(QStringLiteral("丁")));

    // The whole multi-paragraph paste is one undo step restoring the
    // original document and its emphasis; redo replays the paste.
    page->undo();
    QCoreApplication::processEvents();
    QCOMPARE(page->toPlainText(), beforeText);
    QCOMPARE(Markdown::write(doc), beforeMarkdown);
    QVERIFY(doc->find(QStringLiteral("bold")).charFormat().fontWeight() >=
            QFont::Bold);
    page->redo();
    QCoreApplication::processEvents();
    QVERIFY(page->toPlainText().contains(QStringLiteral("甲")));

    // A new edit after undo invalidates the redo tail.
    page->undo();
    QCoreApplication::processEvents();
    QVERIFY(doc->isRedoAvailable());
    QTextCursor edit(doc);
    edit.movePosition(QTextCursor::End);
    edit.insertText(QStringLiteral("Z"));
    QVERIFY(!doc->isRedoAvailable());
  }

};

QObject *createMonoUndoTests() { return new MonoUndoTests; }

#include "test_mono_undo.moc"
