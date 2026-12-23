#include "formatting.h"
#include "document.h"
#include "image_utils.h"
#include "markdown.h"
#include "monometrics.h"
#include "path_utils.h"
#include "preferences.h"
#include "writing_page.h"
#include <QtWidgets>

namespace {
QVariant formatProperty(const QTextCharFormat &f, int key) {
  return f.hasProperty(key) ? f.property(key) : QVariant();
}

// The main document font fallback used by the body-font preferences when no
// explicit queue/custom name is configured: QApplication::font() as applied
// by Editor::mainDefaultFont(). Never derive dialog defaults from the live
// page document, which may be showing an external Markdown preview font.
QStringList mainDefaultFontFamilies() {
  const QFont appFont = QApplication::font();
  QStringList families = appFont.families();
  if (families.isEmpty() && !appFont.family().isEmpty())
    families << appFont.family();
  if (families.isEmpty())
    families << QApplication::font().family();
  return families;
}

// Mirror font family / point size changes applied to list item text onto the
// block char format, because Qt draws the list marker from it. Explicit user
// families are recorded with FontMeta::Queue so a later default-font refresh
// keeps the marker font instead of treating it as auto-derived.
void syncMarkerFontFromCharFormat(QTextCharFormat &marker,
                                  const QTextCharFormat &before,
                                  const QTextCharFormat &after, bool *changed) {
  const QStringList beforeFamilies = before.fontFamilies().toStringList();
  const QStringList afterFamilies = after.fontFamilies().toStringList();
  const bool familyChanged =
      beforeFamilies != afterFamilies ||
      formatProperty(before, FontMeta::AutoFamily) !=
          formatProperty(after, FontMeta::AutoFamily) ||
      formatProperty(before, FontMeta::Queue) !=
          formatProperty(after, FontMeta::Queue) ||
      formatProperty(before, FontMeta::English) !=
          formatProperty(after, FontMeta::English);
  if (familyChanged) {
    if (afterFamilies.isEmpty()) {
      marker.clearProperty(QTextFormat::FontFamilies);
      marker.clearProperty(FontMeta::Queue);
      marker.clearProperty(FontMeta::English);
      marker.clearProperty(FontMeta::AutoFamily);
    } else {
      marker.setFontFamilies(afterFamilies);
      if (after.property(FontMeta::AutoFamily).toBool()) {
        marker.setProperty(FontMeta::AutoFamily, true);
        marker.clearProperty(FontMeta::Queue);
        marker.clearProperty(FontMeta::English);
      } else if (after.hasProperty(FontMeta::Queue) ||
                 after.hasProperty(FontMeta::English)) {
        if (after.hasProperty(FontMeta::Queue))
          marker.setProperty(FontMeta::Queue, after.property(FontMeta::Queue));
        else
          marker.clearProperty(FontMeta::Queue);
        if (after.hasProperty(FontMeta::English))
          marker.setProperty(FontMeta::English,
                             after.property(FontMeta::English));
        else
          marker.clearProperty(FontMeta::English);
        marker.clearProperty(FontMeta::AutoFamily);
      } else {
        marker.setProperty(FontMeta::Queue, afterFamilies);
        marker.clearProperty(FontMeta::English);
        marker.clearProperty(FontMeta::AutoFamily);
      }
    }
    *changed = true;
  }
  const bool sizeChanged =
      qAbs(before.fontPointSize() - after.fontPointSize()) > 0.01 ||
      formatProperty(before, QTextFormat::FontSizeAdjustment) !=
          formatProperty(after, QTextFormat::FontSizeAdjustment);
  if (sizeChanged) {
    if (after.fontPointSize() > 0)
      marker.setFontPointSize(after.fontPointSize());
    else
      marker.clearProperty(QTextFormat::FontPointSize);
    if (after.hasProperty(ZoomMeta::PointSize))
      marker.setProperty(ZoomMeta::PointSize,
                         after.property(ZoomMeta::PointSize));
    else
      marker.clearProperty(ZoomMeta::PointSize);
    if (after.hasProperty(QTextFormat::FontSizeAdjustment))
      marker.setProperty(QTextFormat::FontSizeAdjustment,
                         after.property(QTextFormat::FontSizeAdjustment));
    else
      marker.clearProperty(QTextFormat::FontSizeAdjustment);
    *changed = true;
  }
}

bool listMarkerASCII(const QTextBlock &b) {
  if (!b.isValid() || !b.textList())
    return false;
  int style = b.textList()->format().style();
  if (b.blockFormat().hasProperty(QTextFormat::ListStyle))
    style = b.blockFormat().intProperty(QTextFormat::ListStyle);
  return style != QTextListFormat::ListDisc &&
         style != QTextListFormat::ListCircle &&
         style != QTextListFormat::ListSquare &&
         style != QTextListFormat::ListStyleUndefined;
}

void setMarkerFromFontConfig(QTextCharFormat &marker, const QTextBlock &b,
                             const QStringList &primary,
                             const QString &english, double points,
                             double zoomFactor) {
  if (!primary.isEmpty() || !english.isEmpty()) {
    marker.setProperty(FontMeta::Queue, primary);
    marker.setProperty(FontMeta::English, english);
    marker.clearProperty(FontMeta::AutoFamily);
    QStringList wanted =
        listMarkerASCII(b) && !english.isEmpty() ? QStringList{english}
                                                 : primary;
    if (wanted.isEmpty() && !english.isEmpty())
      wanted = QStringList{english};
    if (!wanted.isEmpty())
      marker.setFontFamilies(wanted);
    else
      marker.clearProperty(QTextFormat::FontFamilies);
  } else {
    marker.clearProperty(QTextFormat::FontFamilies);
    marker.clearProperty(FontMeta::Queue);
    marker.clearProperty(FontMeta::English);
    marker.clearProperty(FontMeta::AutoFamily);
  }
  if (points > 0) {
    ZoomMeta::setDisplayPointSize(marker, points, zoomFactor);
    marker.clearProperty(QTextFormat::FontSizeAdjustment);
  }
}

// Text a reader can see, ignoring image object characters: a paragraph
// holding only an image does not need to be split before another image.
bool blockHasVisibleText(const QTextBlock &block) {
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    const auto fragment = it.fragment();
    if (fragment.charFormat().isImageFormat())
      continue;
    if (!fragment.text().trimmed().isEmpty())
      return true;
  }
  return false;
}
} // namespace

QSpinBox *Formatting::number(int low, int high, int value, QString suffix) {
    auto *box = new QSpinBox;
    box->setRange(low, high);
    box->setValue(value);
    box->setSuffix(suffix);
    return box;
  }

QDialogButtonBox *Formatting::buttons(QDialog &dialog, QFormLayout *form) {
    auto *box =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QObject::connect(box, &QDialogButtonBox::accepted, &dialog,
                     &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &dialog,
                     &QDialog::reject);
    form->addRow(box);
    return box;
  }

Formatting::Formatting(WritingPage *view) : page(view) {}

QColor Formatting::textColor(bool highlight) {
    const QColor fallback(highlight ? PreferenceDefault::kHighlightColor
                                    : PreferenceDefault::kFontColor);
    const QColor color(
        preferences()
            .value(highlight ? PreferenceKey::kHighlightColor
                             : PreferenceKey::kFontColor,
                   fallback.name())
            .toString());
    return color.isValid() ? color : fallback;
}

void Formatting::changeSelection(std::function<void(QTextCharFormat &)> update) {
    if (page->isReadOnly())
      return;
    auto c = page->textCursor();
    if (!c.hasSelection())
      return;
    const int start = c.selectionStart(), end = c.selectionEnd();
    struct Run {
      int a, b;
      QTextCharFormat format;
    };
    QList<Run> runs;
    QList<QPair<int, QTextCharFormat>> markerChanges;
    for (auto b = page->document()->findBlock(start);
         b.isValid() && b.position() < end; b = b.next()) {
      if (Markdown::code(b))
        continue;
      const bool listBlock = b.textList() != nullptr;
      QTextCharFormat marker =
          listBlock ? QTextCursor(b).blockCharFormat() : QTextCharFormat();
      bool markerChanged = false;
      for (auto i = b.begin(); !i.atEnd(); ++i) {
        auto frag = i.fragment();
        auto f = frag.charFormat();
        const bool inlineCode = f.fontFixedPitch();
        if (Markdown::special(f) && !inlineCode)
          continue;
        int from = qMax(start, frag.position()),
            to = qMin(end, frag.position() + frag.length());
        if (from >= to)
          continue;
        const auto before = f;
        update(f);
        if (inlineCode) {
          f.setFontFamilies(before.fontFamilies().toStringList());
          f.setFontFixedPitch(true);
        }
        if (f == before)
          continue;
        if (listBlock)
          syncMarkerFontFromCharFormat(marker, before, f, &markerChanged);
        runs.append({from, to, f});
      }
      if (markerChanged)
        markerChanges.append({b.position(), marker});
    }
    if (runs.isEmpty())
      return;
    c.beginEditBlock();
    for (const auto &run : runs) {
      c.setPosition(run.a);
      c.setPosition(run.b, QTextCursor::KeepAnchor);
      c.setCharFormat(run.format);
    }
    for (const auto &marker : markerChanges) {
      c.setPosition(marker.first);
      c.setBlockCharFormat(marker.second);
    }
    c.endEditBlock();
    if (!markerChanges.isEmpty())
      page->refreshListFormatting();
    page->viewport()->update();
  }

void Formatting::applyColor(bool highlight, const QColor &color, bool toggle) {
    if (page->isReadOnly())
      return;
    const int property = highlight ? QTextFormat::BackgroundBrush
                                   : QTextFormat::ForegroundBrush;
    auto matches = [property, color](const QTextCharFormat &f) {
      if (!color.isValid())
        return false;
      const QBrush brush = f.brushProperty(property);
      return brush.style() != Qt::NoBrush && brush.color() == color;
    };
    const QTextCursor original = page->textCursor();
    QTextCursor target = original;
    bool wordSelected = false;
    if (!target.hasSelection()) {
      if (Markdown::code(target.block()))
        return;
      const auto current = page->currentCharFormat();
      if (Markdown::special(current) && !current.fontFixedPitch())
        return;
      QTextCursor word = target;
      word.select(QTextCursor::WordUnderCursor);
      if (word.hasSelection()) {
        target = word;
        page->setTextCursor(target);
        wordSelected = true;
      } else {
        // No word to select: update the insertion format for later
        // typing, mirroring the old highlight fallback.
        QTextCharFormat f = current;
        const bool remove = !color.isValid() || (toggle && matches(f));
        if (remove)
          f.clearProperty(property);
        else
          f.setProperty(property, QBrush(color));
        if (f != current) {
          page->setCurrentCharFormat(f);
          page->viewport()->update();
        }
        return;
      }
    }
    const int start = target.selectionStart(), end = target.selectionEnd();
    bool any = false;
    bool allMatch = true;
    for (auto b = page->document()->findBlock(start);
         b.isValid() && b.position() < end; b = b.next()) {
      if (Markdown::code(b))
        continue;
      for (auto i = b.begin(); !i.atEnd(); ++i) {
        auto frag = i.fragment();
        auto f = frag.charFormat();
        const bool inlineCode = f.fontFixedPitch();
        if (Markdown::special(f) && !inlineCode)
          continue;
        const int from = qMax(start, frag.position()),
                  to = qMin(end, frag.position() + frag.length());
        if (from >= to)
          continue;
        any = true;
        if (!matches(f))
          allMatch = false;
      }
    }
    if (!any) {
      if (wordSelected)
        page->setTextCursor(original);
      return;
    }
    const bool remove = !color.isValid() || (toggle && allMatch);
    changeSelection([remove, color, property](QTextCharFormat &f) {
      if (remove)
        f.clearProperty(property);
      else
        f.setProperty(property, QBrush(color));
    });
    // Collapse to the end of the target so Qt's selection overlay no
    // longer hides the applied background when the action fires.
    QTextCursor collapsed = page->textCursor();
    collapsed.setPosition(end);
    page->setTextCursor(collapsed);
    page->ensureCursorVisible();
    page->viewport()->update();
  }

bool Formatting::isWesternCharacter(QChar ch) {
    const ushort u = ch.unicode();
    if (u < 0x0250)
      return true;
    return u >= 0x1E00 && u <= 0x1EFF;
  }

void Formatting::applyFontConfig(const QStringList &primary, const QString &english,
                       double points) {
    auto original = page->textCursor();
    if (!original.hasSelection())
      return;
    struct Change {
      int from, to;
      QTextCharFormat format;
    };
    QList<Change> changes;
    QList<QPair<int, QTextCharFormat>> markerChanges;
    auto *doc = page->document();
    const double factor = ZoomMeta::factor(doc);
    const int start = original.selectionStart(), end = original.selectionEnd();
    for (auto b = doc->findBlock(start); b.isValid() && b.position() < end;
         b = b.next()) {
      if (Markdown::code(b))
        continue;
      bool blockTouched = false;
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        auto frag = it.fragment();
        const bool inlineCode = frag.charFormat().fontFixedPitch();
        if (Markdown::special(frag.charFormat()) && !inlineCode)
          continue;
        const int from = qMax(start, frag.position());
        const int to = qMin(end, frag.position() + frag.length());
        if (from >= to)
          continue;
        const QString text = frag.text();
        const int base = frag.position();
        int i = from - base;
        const int stop = to - base;
        while (i < stop) {
          const bool western = isWesternCharacter(text.at(i));
          int j = i + 1;
          while (j < stop && isWesternCharacter(text.at(j)) == western)
            ++j;
          auto f = frag.charFormat();
          if (!inlineCode) {
            if (western && !english.isEmpty())
              f.setFontFamilies({english});
            else if (!primary.isEmpty())
              f.setFontFamilies(primary);
            else
              f.clearProperty(QTextFormat::FontFamilies);
          }
          if (points > 0) {
            ZoomMeta::setDisplayPointSize(f, points, factor);
            f.clearProperty(QTextFormat::FontSizeAdjustment);
            f.clearProperty(InlineMeta::HeadingSize);
          }
          f.clearProperty(FontMeta::AutoFamily);
          if (!primary.isEmpty() || !english.isEmpty()) {
            f.setProperty(FontMeta::Queue, primary);
            f.setProperty(FontMeta::English, english);
          } else {
            f.clearProperty(FontMeta::Queue);
            f.clearProperty(FontMeta::English);
          }
          changes.append({base + i, base + j, f});
          blockTouched = true;
          i = j;
        }
      }
      if (blockTouched && b.textList()) {
        auto marker = QTextCursor(b).blockCharFormat();
        setMarkerFromFontConfig(marker, b, primary, english, points, factor);
        markerChanges.append({b.position(), marker});
      }
    }
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (const auto &change : changes) {
      edit.setPosition(change.from);
      edit.setPosition(change.to, QTextCursor::KeepAnchor);
      edit.setCharFormat(change.format);
    }
    for (const auto &marker : markerChanges) {
      edit.setPosition(marker.first);
      edit.setBlockCharFormat(marker.second);
    }
    edit.endEditBlock();
    if (!markerChanges.isEmpty())
      page->refreshListFormatting();
    QTextCursor restored = page->textCursor();
    restored.setPosition(original.anchor());
    restored.setPosition(original.position(), QTextCursor::KeepAnchor);
    page->setTextCursor(restored);
  }

void Formatting::fonts(std::function<void()> applyGlobal) {
    if (page->isReadOnly())
      return;
    auto all = QFontDatabase::families();
    if (!all.contains(QApplication::font().family()))
      all.prepend(QApplication::font().family());
    auto cursor = page->textCursor();
    const bool selected = cursor.hasSelection();
    const auto currentFormat = cursor.charFormat();
    QStringList queue;
    QString english;
    if (currentFormat.hasProperty(FontMeta::Queue) ||
        currentFormat.hasProperty(FontMeta::English)) {
      queue = currentFormat.property(FontMeta::Queue).toStringList();
      english = currentFormat.property(FontMeta::English).toString();
    } else {
      queue = preferences().value(PreferenceKey::kFontQueue).toStringList();
      english = preferences().value(PreferenceKey::kEnglishFontOverride).toString();
    }
    if (queue.isEmpty()) {
      const auto families = currentFormat.fontFamilies().toStringList();
      if (!families.isEmpty() && !Markdown::special(currentFormat))
        queue = families;
      else if (preferences().contains(PreferenceKey::kFont))
        queue << preferences().value(PreferenceKey::kFont).toString();
      else {
        const auto defaults = page->document()->defaultFont().families();
        if (!defaults.isEmpty())
          queue = defaults;
        else
          queue << QApplication::font().family();
      }
    }
    queue.removeIf([&](const QString &s) { return !all.contains(s); });
    if (queue.isEmpty())
      queue << QApplication::font().family();
    double initialSize =
        preferences()
            .value(PreferenceKey::kFontSize, QFontInfo(QApplication::font()).pointSizeF())
            .toDouble();
    if (selected) {
      const double logicalSize = ZoomMeta::basePointSize(currentFormat);
      if (logicalSize > 0)
        initialSize = logicalSize;
    }

    QDialog dialog(page);
    dialog.setWindowTitle("字体选项");
    dialog.resize(500, 420);
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    layout->addLayout(form);

    auto *fontField = new QWidget;
    auto *fontFieldLayout = new QVBoxLayout(fontField);
    fontFieldLayout->setContentsMargins(0, 0, 0, 0);
    auto *useDefaultFont = new QCheckBox("使用默认字体");
    fontFieldLayout->addWidget(useDefaultFont);
    auto *useQueue = new QCheckBox("使用字体队列");
    fontFieldLayout->addWidget(useQueue);

    auto *singleFont = new QComboBox;
    singleFont->setEditable(true);
    singleFont->setInsertPolicy(QComboBox::NoInsert);
    singleFont->addItems(all);
    singleFont->completer()->setFilterMode(Qt::MatchContains);
    singleFont->setCurrentText(queue.value(0));
    fontFieldLayout->addWidget(singleFont);

    auto *queueContainer = new QWidget;
    auto *queueLayout = new QVBoxLayout(queueContainer);
    queueLayout->setContentsMargins(0, 0, 0, 0);
    auto *queueList = new QListWidget;
    queueList->setMinimumHeight(110);
    queueList->setSelectionMode(QAbstractItemView::SingleSelection);
    queueLayout->addWidget(queueList);
    for (const auto &name : queue)
      queueList->addItem(name);

    auto *row = new QHBoxLayout;
    auto *addCombo = new QComboBox;
    addCombo->setEditable(true);
    addCombo->addItems(all);
    addCombo->completer()->setFilterMode(Qt::MatchContains);
    addCombo->setInsertPolicy(QComboBox::NoInsert);
    auto *addButton = new QPushButton("添加");
    auto *removeButton = new QPushButton("移除");
    auto *upButton = new QPushButton("上移");
    auto *downButton = new QPushButton("下移");
    row->addWidget(addCombo, 1);
    row->addWidget(addButton);
    row->addWidget(removeButton);
    row->addWidget(upButton);
    row->addWidget(downButton);
    queueLayout->addLayout(row);
    fontFieldLayout->addWidget(queueContainer);
    form->addRow("字体", fontField);

    const bool savedQueueMode =
        preferences().contains(PreferenceKey::kUseFontQueue)
            ? preferences().value(PreferenceKey::kUseFontQueue).toBool()
            : queue.size() > 1;
    useQueue->setChecked(savedQueueMode);

    auto *englishCombo = new QComboBox;
    englishCombo->addItem("<不设置>");
    englishCombo->addItems(all);
    if (!english.isEmpty()) {
      const int index = englishCombo->findText(english);
      if (index >= 0)
        englishCombo->setCurrentIndex(index);
    }
    form->addRow("英文字体覆盖", englishCombo);
    englishCombo->setEnabled(!useDefaultFont->isChecked());
    QObject::connect(useDefaultFont, &QCheckBox::toggled, &dialog,
                     [&](bool checked) { englishCombo->setEnabled(!checked); });
    auto *points = new QDoubleSpinBox;
    points->setRange(5.0, 200.0);
    points->setDecimals(1);
    points->setSingleStep(1.0);
    points->setSuffix(" pt");
    points->setValue(initialSize);
    form->addRow("字号", points);

    auto *preview = new QLabel("关于 今天...... Aa 123");
    preview->setMinimumHeight(46);
    layout->addWidget(preview);
    auto currentQueue = [&] {
      QStringList result;
      for (int i = 0; i < queueList->count(); ++i)
        result << queueList->item(i)->text();
      return result;
    };
    const bool usingDefault =
        !currentFormat.hasProperty(FontMeta::Queue) &&
        !currentFormat.hasProperty(FontMeta::English) &&
        !preferences().contains(PreferenceKey::kFontQueue) &&
        !preferences().contains(PreferenceKey::kFont) &&
        !preferences().contains(PreferenceKey::kEnglishFontOverride) &&
        currentFormat.fontFamilies().toStringList().isEmpty();
    useDefaultFont->setChecked(usingDefault);
    auto refreshPreview = [&] {
      QFont font = QApplication::font();
      if (!useDefaultFont->isChecked()) {
        QStringList q;
        if (useQueue->isChecked()) {
          q = currentQueue();
        } else {
          const QString name = singleFont->currentText().trimmed();
          if (!name.isEmpty())
            q << name;
        }
        if (!q.isEmpty())
          font.setFamilies(q);
      }
      font.setPointSizeF(points->value());
      preview->setFont(font);
    };
    auto refreshModes = [&] {
      const bool defaultMode = useDefaultFont->isChecked();
      const bool queueMode = useQueue->isChecked() && !defaultMode;
      useQueue->setEnabled(!defaultMode);
      singleFont->setEnabled(!defaultMode);
      queueContainer->setEnabled(!defaultMode);
      queueContainer->setVisible(queueMode);
      singleFont->setVisible(!defaultMode && !queueMode);
      if (queueMode && queueList->count() == 0) {
        const QString name = singleFont->currentText().trimmed();
        if (!name.isEmpty())
          queueList->addItem(name);
      }
      refreshPreview();
    };
    QObject::connect(useDefaultFont, &QCheckBox::toggled, &dialog,
                     [&](bool) { refreshModes(); });
    QObject::connect(useQueue, &QCheckBox::toggled, &dialog,
                     [&](bool) { refreshModes(); });
    QObject::connect(singleFont, &QComboBox::currentTextChanged, &dialog,
                     [&](const QString &) {
                       if (!useQueue->isChecked())
                         refreshPreview();
                     });
    refreshModes();
    QObject::connect(queueList, &QListWidget::currentRowChanged, &dialog,
                     [&] { refreshPreview(); });
    QObject::connect(points, &QDoubleSpinBox::valueChanged, &dialog,
                     [&](double) { refreshPreview(); });
    QObject::connect(addButton, &QPushButton::clicked, &dialog, [&] {
      const QString name = addCombo->currentText().trimmed();
      if (name.isEmpty())
        return;
      if (!all.contains(name)) {
        QMessageBox::warning(&dialog, "字体", "请选择已安装的字体。");
        return;
      }
      if (queueList->findItems(name, Qt::MatchExactly).isEmpty())
        queueList->addItem(name);
      refreshPreview();
    });
    QObject::connect(addCombo->lineEdit(), &QLineEdit::returnPressed, addButton,
                     &QPushButton::click);
    QObject::connect(removeButton, &QPushButton::clicked, &dialog, [&] {
      delete queueList->takeItem(queueList->currentRow());
      refreshPreview();
    });
    QObject::connect(upButton, &QPushButton::clicked, &dialog, [&] {
      const int rowIndex = queueList->currentRow();
      if (rowIndex <= 0)
        return;
      auto *item = queueList->takeItem(rowIndex);
      queueList->insertItem(rowIndex - 1, item);
      queueList->setCurrentRow(rowIndex - 1);
      refreshPreview();
    });
    QObject::connect(downButton, &QPushButton::clicked, &dialog, [&] {
      const int rowIndex = queueList->currentRow();
      if (rowIndex < 0 || rowIndex >= queueList->count() - 1)
        return;
      auto *item = queueList->takeItem(rowIndex);
      queueList->insertItem(rowIndex + 1, item);
      queueList->setCurrentRow(rowIndex + 1);
      refreshPreview();
    });
    auto *actions = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *saveButton = actions->addButton("保存", QDialogButtonBox::ActionRole);
    auto *globalButton =
        actions->addButton("设置为默认", QDialogButtonBox::ActionRole);
    layout->addWidget(actions);
    QObject::connect(actions, &QDialogButtonBox::rejected, &dialog,
                     &QDialog::reject);
    QObject::connect(saveButton, &QPushButton::clicked, &dialog,
                     [&] { dialog.done(selected ? 2 : 1); });
    QObject::connect(globalButton, &QPushButton::clicked, &dialog,
                     [&] { dialog.done(1); });
    refreshPreview();
    const int result = dialog.exec();
    if (!result)
      return;
    const bool defaultFontMode = useDefaultFont->isChecked();
    QStringList finalQueue;
    QString finalEnglish;
    if (!defaultFontMode) {
      if (useQueue->isChecked()) {
        finalQueue = currentQueue();
        if (finalQueue.isEmpty()) {
          QMessageBox::warning(page, "字体", "请至少保留一个字体。");
          return;
        }
      } else {
        const QString name = singleFont->currentText().trimmed();
        if (!all.contains(name)) {
          QMessageBox::warning(page, "字体", "请选择已安装的字体。");
          return;
        }
        finalQueue << name;
      }
      finalEnglish = englishCombo->currentIndex() <= 0
                         ? QString()
                         : englishCombo->currentText();
    }
    const double finalSize = points->value();
    if (!defaultFontMode) {
      preferences().setValue(PreferenceKey::kUseFontQueue, useQueue->isChecked());
      QStringList recent = preferences().value(PreferenceKey::kRecentFonts).toStringList();
      for (auto it = finalQueue.crbegin(); it != finalQueue.crend(); ++it) {
        recent.removeAll(*it);
        recent.prepend(*it);
      }
      preferences().setValue(PreferenceKey::kRecentFonts, recent.mid(0, PreferenceDefault::kRecentFontsLimit));
    }
    if (result == 1) {
      if (defaultFontMode) {
        preferences().remove(PreferenceKey::kFontQueue);
        preferences().remove(PreferenceKey::kEnglishFontOverride);
        preferences().remove(PreferenceKey::kFont);
        preferences().setValue(PreferenceKey::kUseFontQueue, false);
      } else {
        preferences().setValue(PreferenceKey::kFontQueue, finalQueue);
        preferences().setValue(PreferenceKey::kEnglishFontOverride, finalEnglish);
        preferences().remove(PreferenceKey::kFont);
      }
      preferences().setValue(PreferenceKey::kFontSize, finalSize);
      preferences().sync();
      if (applyGlobal)
        applyGlobal();
    } else {
      // Saving a selection without changing the size spin must not bake
      // the displayed default into an explicit size on inherited text,
      // clear a derived heading marker, or unify mixed explicit sizes.
      const double selectionSize =
          qAbs(finalSize - initialSize) < 1e-6 ? 0.0 : finalSize;
      if (defaultFontMode)
        applyFontConfig(QStringList(), QString(), selectionSize);
      else
        applyFontConfig(finalQueue, finalEnglish, selectionSize);
    }
    page->setFocus();
  }

void Formatting::previewFonts(std::function<void()> applyPreviewFont) {
    auto all = QFontDatabase::families();
    if (!all.contains(QApplication::font().family()))
      all.prepend(QApplication::font().family());
    const bool hasOverride =
        preferences()
            .value(PreferenceKey::kMarkdownPreviewFontOverride, false)
            .toBool();
    QStringList queue;
    QString english;
    if (hasOverride) {
      queue = preferences()
                  .value(PreferenceKey::kMarkdownPreviewFontQueue)
                  .toStringList();
      english = preferences()
                    .value(PreferenceKey::kMarkdownPreviewEnglishFontOverride)
                    .toString();
    } else {
      queue = preferences().value(PreferenceKey::kFontQueue).toStringList();
      if (queue.isEmpty() && preferences().contains(PreferenceKey::kFont))
        queue << preferences().value(PreferenceKey::kFont).toString();
      english = preferences()
                    .value(PreferenceKey::kEnglishFontOverride)
                    .toString();
    }
    if (queue.isEmpty())
      queue = mainDefaultFontFamilies();
    queue.removeIf([&](const QString &s) { return !all.contains(s); });
    if (queue.isEmpty())
      queue << QApplication::font().family();

    QDialog dialog(page);
    dialog.setWindowTitle(QStringLiteral("Markdown 预览字体"));
    dialog.resize(500, 420);
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    auto *codeHint = new QLabel(QStringLiteral(
        "代码块和行内代码使用「源码模式字体…」中配置的代码/等宽字体。"));
    codeHint->setWordWrap(true);
    layout->addWidget(codeHint);

    auto *followMain = new QCheckBox(QStringLiteral("跟随正文默认字体"));
    followMain->setChecked(!hasOverride);
    form->addRow(QString(), followMain);

    auto *fontField = new QWidget;
    auto *fontFieldLayout = new QVBoxLayout(fontField);
    fontFieldLayout->setContentsMargins(0, 0, 0, 0);
    auto *useQueue = new QCheckBox(QStringLiteral("使用字体队列"));
    fontFieldLayout->addWidget(useQueue);

    auto *singleFont = new QComboBox;
    singleFont->setEditable(true);
    singleFont->setInsertPolicy(QComboBox::NoInsert);
    singleFont->addItems(all);
    singleFont->completer()->setFilterMode(Qt::MatchContains);
    singleFont->setCurrentText(queue.value(0));
    fontFieldLayout->addWidget(singleFont);

    auto *queueContainer = new QWidget;
    auto *queueLayout = new QVBoxLayout(queueContainer);
    queueLayout->setContentsMargins(0, 0, 0, 0);
    auto *queueList = new QListWidget;
    queueList->setMinimumHeight(110);
    queueList->setSelectionMode(QAbstractItemView::SingleSelection);
    queueLayout->addWidget(queueList);
    for (const auto &name : queue)
      queueList->addItem(name);

    auto *row = new QHBoxLayout;
    auto *addCombo = new QComboBox;
    addCombo->setEditable(true);
    addCombo->addItems(all);
    addCombo->completer()->setFilterMode(Qt::MatchContains);
    addCombo->setInsertPolicy(QComboBox::NoInsert);
    auto *addButton = new QPushButton(QStringLiteral("添加"));
    auto *removeButton = new QPushButton(QStringLiteral("移除"));
    auto *upButton = new QPushButton(QStringLiteral("上移"));
    auto *downButton = new QPushButton(QStringLiteral("下移"));
    row->addWidget(addCombo, 1);
    row->addWidget(addButton);
    row->addWidget(removeButton);
    row->addWidget(upButton);
    row->addWidget(downButton);
    queueLayout->addLayout(row);
    fontFieldLayout->addWidget(queueContainer);
    form->addRow(QStringLiteral("字体"), fontField);

    const bool savedQueueMode =
        preferences()
            .value(hasOverride ? PreferenceKey::kMarkdownPreviewUseFontQueue
                               : PreferenceKey::kUseFontQueue,
                   queue.size() > 1)
            .toBool();
    useQueue->setChecked(savedQueueMode);

    auto *englishCombo = new QComboBox;
    englishCombo->addItem(QStringLiteral("<不设置>"));
    englishCombo->addItems(all);
    if (!english.isEmpty()) {
      const int index = englishCombo->findText(english);
      if (index >= 0)
        englishCombo->setCurrentIndex(index);
    }
    form->addRow(QStringLiteral("英文字体覆盖"), englishCombo);

    auto currentQueue = [&] {
      QStringList result;
      for (int i = 0; i < queueList->count(); ++i)
        result << queueList->item(i)->text();
      return result;
    };
    auto refreshModes = [&] {
      const bool follow = followMain->isChecked();
      const bool queueMode = useQueue->isChecked() && !follow;
      fontField->setEnabled(!follow);
      englishCombo->setEnabled(!follow);
      useQueue->setEnabled(!follow);
      singleFont->setEnabled(!follow);
      queueContainer->setEnabled(!follow);
      queueContainer->setVisible(queueMode);
      singleFont->setVisible(!follow && !queueMode);
      if (queueMode && queueList->count() == 0) {
        const QString name = singleFont->currentText().trimmed();
        if (!name.isEmpty())
          queueList->addItem(name);
      }
    };
    QObject::connect(followMain, &QCheckBox::toggled, &dialog,
                     [&](bool) { refreshModes(); });
    QObject::connect(useQueue, &QCheckBox::toggled, &dialog,
                     [&](bool) { refreshModes(); });
    QObject::connect(addButton, &QPushButton::clicked, &dialog, [&] {
      const QString name = addCombo->currentText().trimmed();
      if (name.isEmpty())
        return;
      if (!all.contains(name)) {
        QMessageBox::warning(&dialog, QStringLiteral("字体"),
                             QStringLiteral("请选择已安装的字体。"));
        return;
      }
      if (queueList->findItems(name, Qt::MatchExactly).isEmpty())
        queueList->addItem(name);
    });
    QObject::connect(addCombo->lineEdit(), &QLineEdit::returnPressed,
                     addButton, &QPushButton::click);
    QObject::connect(removeButton, &QPushButton::clicked, &dialog, [&] {
      delete queueList->takeItem(queueList->currentRow());
    });
    QObject::connect(upButton, &QPushButton::clicked, &dialog, [&] {
      const int rowIndex = queueList->currentRow();
      if (rowIndex <= 0)
        return;
      auto *item = queueList->takeItem(rowIndex);
      queueList->insertItem(rowIndex - 1, item);
      queueList->setCurrentRow(rowIndex - 1);
    });
    QObject::connect(downButton, &QPushButton::clicked, &dialog, [&] {
      const int rowIndex = queueList->currentRow();
      if (rowIndex < 0 || rowIndex >= queueList->count() - 1)
        return;
      auto *item = queueList->takeItem(rowIndex);
      queueList->insertItem(rowIndex + 1, item);
      queueList->setCurrentRow(rowIndex + 1);
    });
    auto *actions = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *saveButton =
        actions->addButton(QStringLiteral("保存"), QDialogButtonBox::ActionRole);
    layout->addWidget(actions);
    QObject::connect(actions, &QDialogButtonBox::rejected, &dialog,
                     &QDialog::reject);
    QObject::connect(saveButton, &QPushButton::clicked, &dialog, [&] {
      if (followMain->isChecked()) {
        dialog.accept();
        return;
      }
      if (useQueue->isChecked()) {
        if (currentQueue().isEmpty()) {
          QMessageBox::warning(&dialog, QStringLiteral("字体"),
                               QStringLiteral("请至少保留一个字体。"));
          return;
        }
      } else if (!all.contains(singleFont->currentText().trimmed())) {
        QMessageBox::warning(&dialog, QStringLiteral("字体"),
                             QStringLiteral("请选择已安装的字体。"));
        return;
      }
      dialog.accept();
    });
    refreshModes();
    if (dialog.exec() != QDialog::Accepted)
      return;
    if (followMain->isChecked()) {
      preferences().remove(PreferenceKey::kMarkdownPreviewFontOverride);
      preferences().remove(PreferenceKey::kMarkdownPreviewFontQueue);
      preferences().remove(
          PreferenceKey::kMarkdownPreviewEnglishFontOverride);
      preferences().remove(PreferenceKey::kMarkdownPreviewUseFontQueue);
    } else {
      QStringList finalQueue;
      if (useQueue->isChecked()) {
        finalQueue = currentQueue();
      } else {
        finalQueue << singleFont->currentText().trimmed();
      }
      const QString finalEnglish =
          englishCombo->currentIndex() <= 0 ? QString()
                                            : englishCombo->currentText();
      preferences().setValue(PreferenceKey::kMarkdownPreviewFontOverride,
                             true);
      preferences().setValue(PreferenceKey::kMarkdownPreviewFontQueue,
                             finalQueue);
      preferences().setValue(
          PreferenceKey::kMarkdownPreviewEnglishFontOverride, finalEnglish);
      preferences().setValue(PreferenceKey::kMarkdownPreviewUseFontQueue,
                             useQueue->isChecked());
    }
    preferences().sync();
    if (applyPreviewFont)
      applyPreviewFont();
  }

namespace {
class FontQueueEditor : public QWidget {
public:
  FontQueueEditor(const QStringList &initial, const QStringList &all,
                  QWidget *parent = nullptr)
      : QWidget(parent), allFonts(all) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    list = new QListWidget(this);
    list->setMinimumHeight(90);
    list->setSelectionMode(QAbstractItemView::SingleSelection);
    layout->addWidget(list);
    for (const QString &name : initial)
      list->addItem(name);
    auto *row = new QHBoxLayout;
    addCombo = new QComboBox(this);
    addCombo->setEditable(true);
    addCombo->setInsertPolicy(QComboBox::NoInsert);
    addCombo->addItems(allFonts);
    addCombo->completer()->setFilterMode(Qt::MatchContains);
    auto *addButton = new QPushButton(QStringLiteral("添加"), this);
    auto *removeButton = new QPushButton(QStringLiteral("移除"), this);
    auto *upButton = new QPushButton(QStringLiteral("上移"), this);
    auto *downButton = new QPushButton(QStringLiteral("下移"), this);
    row->addWidget(addCombo, 1);
    row->addWidget(addButton);
    row->addWidget(removeButton);
    row->addWidget(upButton);
    row->addWidget(downButton);
    layout->addLayout(row);
    QObject::connect(addButton, &QPushButton::clicked, this, [this] {
      const QString name = addCombo->currentText().trimmed();
      if (name.isEmpty())
        return;
      if (!allFonts.contains(name)) {
        QMessageBox::warning(this, QStringLiteral("字体"),
                             QStringLiteral("请选择已安装的字体。"));
        return;
      }
      if (list->findItems(name, Qt::MatchExactly).isEmpty())
        list->addItem(name);
    });
    QObject::connect(addCombo->lineEdit(), &QLineEdit::returnPressed,
                     addButton, &QPushButton::click);
    QObject::connect(removeButton, &QPushButton::clicked, this, [this] {
      delete list->takeItem(list->currentRow());
    });
    QObject::connect(upButton, &QPushButton::clicked, this,
                     [this] { moveCurrent(-1); });
    QObject::connect(downButton, &QPushButton::clicked, this,
                     [this] { moveCurrent(1); });
  }

  QStringList queue() const {
    QStringList result;
    for (int i = 0; i < list->count(); ++i)
      result << list->item(i)->text();
    return result;
  }

private:
  void moveCurrent(int delta) {
    const int row = list->currentRow();
    const int target = row + delta;
    if (row < 0 || target < 0 || target >= list->count())
      return;
    QListWidgetItem *item = list->takeItem(row);
    list->insertItem(target, item);
    list->setCurrentRow(target);
  }

  QListWidget *list = nullptr;
  QComboBox *addCombo = nullptr;
  QStringList allFonts;
};
} // namespace

void Formatting::sourceFonts(std::function<void()> applySourceFont) {
    auto all = QFontDatabase::families();
    if (!all.contains(QApplication::font().family()))
      all.prepend(QApplication::font().family());
    const bool standardOverride =
        preferences().value(PreferenceKey::kSourceFontOverride, false).toBool();
    const bool codeOverride =
        preferences()
            .value(PreferenceKey::kSourceCodeFontOverride, false)
            .toBool();
    QStringList standardQueue;
    if (standardOverride) {
      standardQueue =
          preferences().value(PreferenceKey::kSourceFontQueue).toStringList();
    } else {
      standardQueue =
          preferences().value(PreferenceKey::kFontQueue).toStringList();
      if (standardQueue.isEmpty() &&
          preferences().contains(PreferenceKey::kFont))
        standardQueue << preferences().value(PreferenceKey::kFont).toString();
    }
    if (standardQueue.isEmpty())
      standardQueue = mainDefaultFontFamilies();
    standardQueue.removeIf([&](const QString &s) { return !all.contains(s); });
    if (standardQueue.isEmpty())
      standardQueue << QApplication::font().family();

    QStringList codeQueue;
    if (codeOverride) {
      codeQueue = preferences()
                      .value(PreferenceKey::kSourceCodeFontQueue)
                      .toStringList();
    } else {
      const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
      codeQueue = fixed.families();
      if (codeQueue.isEmpty() && !fixed.family().isEmpty())
        codeQueue << fixed.family();
    }
    codeQueue.removeIf([&](const QString &s) { return !all.contains(s); });
    if (codeQueue.isEmpty())
      codeQueue << QApplication::font().family();

    QDialog dialog(page);
    dialog.setWindowTitle(QStringLiteral("源码模式字体"));
    dialog.resize(560, 560);
    auto *layout = new QVBoxLayout(&dialog);
    auto *hint = new QLabel(QStringLiteral(
        "源码标准字体用于正文、标题、列表、引用、表格和 Markdown 语法；"
        "代码/等宽字体用于源码和 Markdown 预览中的围栏/缩进代码块及行内代码。"));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *form = new QFormLayout;
    layout->addLayout(form);

    auto *standardOverrideBox =
        new QCheckBox(QStringLiteral("自定义源码标准字体（默认跟随正文默认字体）"));
    standardOverrideBox->setChecked(standardOverride);
    form->addRow(QString(), standardOverrideBox);
    auto *standardEditor = new FontQueueEditor(standardQueue, all, &dialog);
    standardEditor->setEnabled(standardOverride);
    form->addRow(QStringLiteral("标准字体队列"), standardEditor);
    QObject::connect(standardOverrideBox, &QCheckBox::toggled, standardEditor,
                     &QWidget::setEnabled);

    auto *codeOverrideBox =
        new QCheckBox(QStringLiteral("自定义代码/等宽字体（默认跟随系统等宽字体）"));
    codeOverrideBox->setChecked(codeOverride);
    form->addRow(QString(), codeOverrideBox);
    auto *codeEditor = new FontQueueEditor(codeQueue, all, &dialog);
    codeEditor->setEnabled(codeOverride);
    form->addRow(QStringLiteral("代码字体队列（源码与预览）"), codeEditor);
    QObject::connect(codeOverrideBox, &QCheckBox::toggled, codeEditor,
                     &QWidget::setEnabled);

    auto *actions = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *saveButton =
        actions->addButton(QStringLiteral("保存"), QDialogButtonBox::ActionRole);
    layout->addWidget(actions);
    QObject::connect(actions, &QDialogButtonBox::rejected, &dialog,
                     &QDialog::reject);
    QObject::connect(saveButton, &QPushButton::clicked, &dialog, [&] {
      if (standardOverrideBox->isChecked() &&
          standardEditor->queue().isEmpty()) {
        QMessageBox::warning(&dialog, QStringLiteral("字体"),
                             QStringLiteral("请至少保留一个标准字体。"));
        return;
      }
      if (codeOverrideBox->isChecked() && codeEditor->queue().isEmpty()) {
        QMessageBox::warning(&dialog, QStringLiteral("字体"),
                             QStringLiteral("请至少保留一个代码字体。"));
        return;
      }
      dialog.accept();
    });
    if (dialog.exec() != QDialog::Accepted)
      return;
    if (standardOverrideBox->isChecked()) {
      preferences().setValue(PreferenceKey::kSourceFontOverride, true);
      preferences().setValue(PreferenceKey::kSourceFontQueue,
                             standardEditor->queue());
    } else {
      preferences().remove(PreferenceKey::kSourceFontOverride);
      preferences().remove(PreferenceKey::kSourceFontQueue);
    }
    if (codeOverrideBox->isChecked()) {
      preferences().setValue(PreferenceKey::kSourceCodeFontOverride, true);
      preferences().setValue(PreferenceKey::kSourceCodeFontQueue,
                             codeEditor->queue());
    } else {
      preferences().remove(PreferenceKey::kSourceCodeFontOverride);
      preferences().remove(PreferenceKey::kSourceCodeFontQueue);
    }
    preferences().sync();
    if (applySourceFont)
      applySourceFont();
  }

void Formatting::picture(QImage image, QTextCursor target) {
    if (page->isReadOnly())
      return;
    bool editing = !target.isNull();
    if (!editing)
      target = page->textCursor();
    if (Markdown::code(target.block()))
      return;
    QTextImageFormat format =
        editing ? target.charFormat().toImageFormat() : QTextImageFormat();
    QString name = format.name();
    QString originalName = format.property(ImageMeta::Original).toString();
    if (originalName.isEmpty())
      originalName = name;
    double initialAngle = format.property(ImageMeta::Rotation).toDouble();
    QImage originalImage;
    auto choose = [&] {
      auto path = QFileDialog::getOpenFileName(
          page, "选择图片", {},
          "图片 (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.svg);;所有文件 (*)");
      if (path.isEmpty())
        return false;
      // File-based bounded decode applies the byte cap (and the
      // svgz rejection) that the header-only reader check cannot
      // see -- for the initial pick and for "更换图片" alike.
      QImage next;
      if (!decodeBoundedImageFile(path, true, next)) {
        QMessageBox::warning(
            page, "图片",
            "无法读取图片（文件过大、格式不支持或尺寸超出上限）。");
        return false;
      }
      if (exceedsImagePixelLimit(next)) {
        QMessageBox::warning(page, "图片", "图片像素尺寸过大。");
        return false;
      }
      image = next;
      originalImage = next;
      originalName.clear();
      name.clear();
      return true;
    };
    if (editing) {
      QString assetPath = resolveAssetFile(originalName);
      if (assetPath.isEmpty())
        assetPath = resolveAssetFile(name);
      if (!assetPath.isEmpty())
        decodeBoundedImageFile(assetPath, true, originalImage);
      if (originalImage.isNull()) {
        QMessageBox::warning(page, "图片", "图片文件不在素材目录中，无法编辑。");
        return;
      }
      image = originalImage;
    } else {
      if (image.isNull() && !choose())
        return;
      if (exceedsImagePixelLimit(image)) {
        QMessageBox::warning(page, "图片", "图片像素尺寸过大。");
        return;
      }
      originalImage = image;
    }
    QDialog dialog(page);
    dialog.setWindowTitle(editing ? "编辑图片" : "插入图片");
    auto *form = new QFormLayout(&dialog);
    auto *alt = new QLineEdit(format.stringProperty(QTextFormat::ImageAltText));
    auto *angle = new QDoubleSpinBox;
    angle->setRange(0.0, 359.9);
    angle->setDecimals(1);
    angle->setSingleStep(15.0);
    angle->setSuffix(" °");
    angle->setValue(std::fmod(std::fmod(initialAngle, 360.0) + 360.0, 360.0));
    // Aspect from the rotated bounding rect only: spinning the
    // angle dial must not transform the full-resolution original
    // on every step. The single real transform happens below,
    // once, when the dialog is confirmed.
    auto rotatedAspect = [&](double degrees) {
      return rotatedImageAspect(originalImage.size(), degrees);
    };
    const double factor = ZoomMeta::factor(page->document());
    const bool zoomed = factor > 0.01 && qAbs(factor - 1.0) > 1e-6;
    double aspect = rotatedAspect(angle->value());
    int initial;
    if (editing && zoomed) {
      // Dialog values are logical dimensions: the live fragment holds
      // display-scaled dimensions.
      const double logical = format.width() > 0
                                 ? format.width() / factor
                                 : ZoomMeta::baseImageWidth(format);
      initial = logical > 0
                    ? qRound(logical)
                    : qMin(originalImage.width(),
                           qMax(100, qRound((page->viewport()->width() - 12) /
                                            factor)));
    } else {
      initial =
          format.width() > 0
              ? qRound(format.width())
              : qMin(originalImage.width(),
                     qMax(100, page->viewport()->width() - 12));
    }
    auto *w = number(1, 8192, initial, " px");
    double initialHeight = aspect > 0 ? initial / aspect : 1.0;
    if (editing && zoomed) {
      const double logicalH = format.height() > 0
                                  ? format.height() / factor
                                  : ZoomMeta::baseImageHeight(format);
      if (logicalH > 0)
        initialHeight = logicalH;
    } else if (format.height() > 0) {
      initialHeight = format.height();
    }
    auto *h = number(1, 8192, qRound(initialHeight), " px");
    auto *ratio = new QCheckBox("保持宽高比");
    ratio->setChecked(true);
    auto *restoreAspect = new QPushButton("恢复长宽比");
    auto *restoreSize = new QPushButton("恢复默认尺寸");
    auto *replace = new QPushButton("更换图片");
    form->addRow("替代文字", alt);
    form->addRow("宽度", w);
    form->addRow("高度", h);
    form->addRow("旋转", angle);
    auto *optionsRow = new QWidget;
    auto *optionsLayout = new QHBoxLayout(optionsRow);
    optionsLayout->setContentsMargins(0, 0, 0, 0);
    optionsLayout->addWidget(ratio);
    optionsLayout->addStretch();
    optionsLayout->addWidget(restoreAspect);
    optionsLayout->addWidget(restoreSize);
    optionsLayout->addWidget(replace);
    form->addRow(optionsRow);
    QObject::connect(restoreAspect, &QPushButton::clicked, &dialog, [&] {
      ratio->setChecked(true);
      aspect = rotatedAspect(angle->value());
      QSignalBlocker block(h);
      h->setValue(qRound(w->value() / aspect));
    });
    QObject::connect(restoreSize, &QPushButton::clicked, &dialog, [&] {
      const QSize rotatedSize =
          rotatedImageSize(originalImage.size(), angle->value());
      ratio->setChecked(true);
      aspect = rotatedAspect(angle->value());
      QSignalBlocker blockW(w);
      QSignalBlocker blockH(h);
      w->setValue(qMax(1, rotatedSize.width()));
      h->setValue(qMax(1, rotatedSize.height()));
    });
    QObject::connect(w, &QSpinBox::valueChanged, &dialog, [&](int x) {
      if (ratio->isChecked()) {
        QSignalBlocker block(h);
        h->setValue(qRound(x / aspect));
      }
    });
    QObject::connect(h, &QSpinBox::valueChanged, &dialog, [&](int y) {
      if (ratio->isChecked()) {
        QSignalBlocker block(w);
        w->setValue(qRound(y * aspect));
      }
    });
    QObject::connect(angle, &QDoubleSpinBox::valueChanged, &dialog,
                     [&](double degrees) {
                       aspect = rotatedAspect(degrees);
                       if (ratio->isChecked()) {
                         QSignalBlocker block(h);
                         h->setValue(qRound(w->value() / aspect));
                       }
                     });
    QObject::connect(replace, &QPushButton::clicked, &dialog, [&] {
      if (choose()) {
        QSignalBlocker block(angle);
        angle->setValue(0.0);
        aspect = rotatedAspect(0.0);
        h->setValue(qRound(w->value() / aspect));
      }
    });
    buttons(dialog, form);
    if (!dialog.exec())
      return;
    double finalAngle = std::fmod(angle->value(), 360.0);
    if (finalAngle < 0)
      finalAngle += 360.0;
    if (finalAngle > 359.95 || finalAngle < 0.05)
      finalAngle = 0.0;
    QImage finalImage = originalImage;
    bool rotated = finalAngle > 0.0;
    if (rotated)
      finalImage = originalImage.transformed(QTransform().rotate(finalAngle),
                                             Qt::SmoothTransformation);
    if (originalName.isEmpty())
      originalName = storeImageAsset(originalImage);
    if (originalName.isEmpty()) {
      QMessageBox::warning(page, "图片", "无法保存图片。");
      return;
    }
    QString finalName = rotated ? storeImageAsset(finalImage) : originalName;
    if (finalName.isEmpty()) {
      QMessageBox::warning(page, "图片", "无法保存图片。");
      return;
    }
    format.setName(finalName);
    if (rotated) {
      format.setProperty(ImageMeta::Original, originalName);
      format.setProperty(ImageMeta::Rotation, finalAngle);
    } else {
      format.clearProperty(ImageMeta::Original);
      format.clearProperty(ImageMeta::Rotation);
    }
    format.setProperty(QTextFormat::ImageAltText, alt->text());
    format.clearProperty(ImageMeta::WantedWidth);
    format.clearProperty(ImageMeta::WantedHeight);
    target.beginEditBlock();
    format.clearProperty(ZoomMeta::NaturalImage);
    ZoomMeta::setDisplayImageSize(format, w->value(), h->value(), factor);
    const bool atBlockEnd = !editing && target.atBlockEnd();
    // Appending an image after a text line would put both in the same
    // paragraph: give the image its own paragraph first so the text
    // keeps its formatting and the image gets an uninflated line box.
    if (atBlockEnd && blockHasVisibleText(target.block()))
      target.insertBlock(Markdown::standardParagraphFormat(),
                         QTextCharFormat());
    target.insertImage(format);
    // The image paragraph must not keep the 155% body line height; the
    // marker lets the derived pass restore the body height once the
    // image is gone.
    auto imageParagraph = target.blockFormat();
    imageParagraph.setLineHeight(100, QTextBlockFormat::ProportionalHeight);
    imageParagraph.setProperty(BlockMeta::ImageLineHeight, true);
    target.setBlockFormat(imageParagraph);
    // A newly inserted image at the end of a block (standalone/empty
    // paragraph, or appended to trailing text) gets a paragraph after
    // it so the caret is already in a writable line below the image.
    // Inline insertion before existing text stays inline; editing an
    // existing image keeps the block structure untouched.
    if (atBlockEnd)
      target.insertBlock(Markdown::standardParagraphFormat(),
                         QTextCharFormat());
    target.endEditBlock();
    page->setTextCursor(target);
  }

bool Formatting::applyTableChoice(QTextCursor &cursor, QTextTable *table,
                                  int rows, int columns, int uniformWidth,
                                  int padding, int currentColumn,
                                  int currentWidth, int autoColumnWidth) {
    if (!table)
      return false;
    // Everything is computed from the stored original widths:
    // the display widths may be compressed by fitting, and
    // writing those back would permanently shrink the table.
    const QList<int> stored = Markdown::storedWidths(table);
    QList<int> widths = stored;
    const bool uniform = uniformWidth != widths.value(0) || widths.isEmpty();
    if (uniform)
      widths.fill(uniformWidth, columns);
    while (widths.size() < columns)
      widths << uniformWidth;
    // The current-column override applies only when the user
    // actually changed it away from the stored width. In
    // particular an unchanged dialog (uniform untouched, current
    // column still showing its stored width) must not rewrite
    // mixed fixed/auto tables: with stored {800, 0} and the
    // cursor in the auto column, applying widths[current] =
    // uniformWidth here would turn the auto column into a fixed
    // 800 on a no-op confirm.
    if (currentWidth >= 0 && currentColumn >= 0 &&
        currentColumn < columns &&
        currentWidth != stored.value(currentColumn)) {
      if (currentWidth > 0 && currentWidth != uniformWidth) {
        for (int &w : widths)
          if (!w)
            w = autoColumnWidth;
        widths[currentColumn] = currentWidth;
      } else {
        widths[currentColumn] = uniformWidth;
      }
    }
    // Effective widths at the target column count, for the
    // changed comparison; constraintsFromWidths reads the list
    // the same way below (widths is already padded to the target
    // count above, so this only truncates overshoot).
    QList<int> effective = widths;
    effective.resize(columns);
    const QList<int> storedEffective =
        QList<int>(stored).mid(0, qMin(stored.size(), columns));
    const bool changed = rows != table->rows() ||
                         columns != table->columns() ||
                         padding != qRound(table->format().cellPadding()) ||
                         effective != storedEffective ||
                         (columns == table->columns() &&
                          effective.size() != stored.size());
    if (!changed)
      return false;
    cursor.beginEditBlock();
    table->resize(rows, columns);
    // Dialog widths are user edits, so they become the stored
    // originals before the table is laid out with them.
    Markdown::setOriginalConstraints(
        table, Markdown::constraintsFromWidths(widths, table->columns()));
    // Static helper: no page widget, so the application palette.
    Markdown::layoutTable(table, widths, padding,
                          QApplication::palette().mid());
    cursor.endEditBlock();
    return true;
  }

void Formatting::table() {
    if (page->isReadOnly())
      return;
    auto cursor = page->textCursor();
    if (Markdown::code(cursor.block()))
      return;
    auto *table = cursor.currentTable();
    QDialog dialog(page);
    dialog.setWindowTitle(table ? "编辑表格" : "插入表格");
    auto *form = new QFormLayout(&dialog);
    auto *rows = number(1, 500, table ? table->rows() : 3);
    auto *columns = number(1, 50, table ? table->columns() : 3);
    auto *padding =
        number(0, 60, table ? qRound(table->format().cellPadding()) : 5, " px");
    // The dialog opens on the stored original widths: the
    // display widths may currently be fitted narrower, and
    // showing (let alone re-committing) those would shrink the
    // table's originals.
    auto widths = table ? Markdown::storedWidths(table) : QList<int>();
    auto *width = number(0, 4000, widths.value(0), " px");
    width->setSpecialValueText("自适应");
    form->addRow("行数（含表头）", rows);
    form->addRow("列数", columns);
    form->addRow("每列宽度", width);
    form->addRow("单元格边距", padding);
    QSpinBox *single = nullptr;
    int current = 0;
    if (table) {
      current = table->cellAt(cursor).column();
      single = number(0, 4000, widths.value(current), " px");
      single->setSpecialValueText("同其他列");
      form->addRow("当前列宽", single);
    }
    buttons(dialog, form);
    if (!dialog.exec())
      return;
    if (table &&
        (rows->value() < table->rows() ||
         columns->value() < table->columns()) &&
        QMessageBox::question(page, "缩小表格",
                              "将删除末尾超出范围的单元格，继续？",
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) != QMessageBox::Yes)
      return;
    if (table) {
      // Existing table: applyTableChoice no-ops (no undo step)
      // when the dialog was confirmed unchanged.
      const int autoColumnWidth =
          qMax(30, page->viewport()->width() /
                       qMax(1, columns->value()));
      if (!applyTableChoice(cursor, table, rows->value(),
                            columns->value(), width->value(),
                            padding->value(), current,
                            single ? single->value() : -1, autoColumnWidth)) {
        // Unchanged confirm: nothing was edited, but focus should
        // still return to the page like the changed path below.
        page->setFocus();
        return;
      }
    } else {
      cursor.beginEditBlock();
      table = cursor.insertTable(rows->value(), columns->value());
      widths.fill(width->value(), columns->value());
      // Dialog widths are user edits, so they become the stored
      // originals before the table is laid out with them.
      Markdown::setOriginalConstraints(
          table, Markdown::constraintsFromWidths(widths, table->columns()));
      Markdown::layoutTable(table, widths, padding->value(),
                            page->palette().mid());
      cursor.endEditBlock();
    }
    page->setTextCursor(table->cellAt(0, 0).firstCursorPosition());
    page->setFocus();
  }
