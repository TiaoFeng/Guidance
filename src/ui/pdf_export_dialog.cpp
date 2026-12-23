#include "pdf_export_dialog.h"
#include "preference_keys.h"
#include "preferences.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPageSize>
#include <QPushButton>
#include <QVBoxLayout>
#include <cmath>

namespace {
constexpr double kMinCustomPageMm = 50.0;
constexpr double kMaxCustomPageMm = 2000.0;
constexpr double kMinBaseSizePx = 6.0;
constexpr double kMaxBaseSizePx = 96.0;
constexpr double kMinLineHeight = 0.8;
constexpr double kMaxLineHeight = 3.0;
constexpr double kDefaultLineHeight = 1.55;
// Matches QTextDocument::print()'s 2 cm document margin on each side.
constexpr double kDocumentPrintMarginMm = 2.0 * 2.0 * 10.0;
constexpr double kMinPrintableContentMm = 10.0;

double clampFinite(double value, double low, double high, double fallback) {
  return std::isfinite(value) ? qBound(low, value, high) : fallback;
}

QStringList stringListValue(const QJsonValue &value, const QStringList &fallback) {
  if (!value.isArray())
    return fallback;
  QStringList result;
  for (const QJsonValue &item : value.toArray()) {
    if (!item.isString())
      continue;
    const QString name = item.toString().trimmed();
    if (!name.isEmpty())
      result << name;
  }
  return result;
}

QStringList defaultFontFamilies() {
  QStringList families = QFontDatabase::families();
  if (families.isEmpty()) {
    const QString family = QApplication::font().family();
    if (!family.isEmpty())
      families << family;
  }
  return families;
}

QString previewBodyFamily() {
  QStringList queue;
  if (preferences()
          .value(PreferenceKey::kMarkdownPreviewFontOverride, false)
          .toBool())
    queue = preferences()
                .value(PreferenceKey::kMarkdownPreviewFontQueue)
                .toStringList();
  else {
    queue = preferences().value(PreferenceKey::kFontQueue).toStringList();
    if (queue.isEmpty() && preferences().contains(PreferenceKey::kFont))
      queue << preferences().value(PreferenceKey::kFont).toString();
  }
  queue.removeAll(QString());
  if (!queue.isEmpty())
    return queue.first();
  return QApplication::font().family();
}

QString previewEnglishFamily() {
  const bool previewOverride =
      preferences()
          .value(PreferenceKey::kMarkdownPreviewFontOverride, false)
          .toBool();
  return preferences()
      .value(previewOverride
                 ? PreferenceKey::kMarkdownPreviewEnglishFontOverride
                 : PreferenceKey::kEnglishFontOverride)
      .toString();
}

QString previewCodeFamily() {
  if (preferences()
          .value(PreferenceKey::kSourceCodeFontOverride, false)
          .toBool()) {
    QStringList queue = preferences()
                            .value(PreferenceKey::kSourceCodeFontQueue)
                            .toStringList();
    queue.removeAll(QString());
    if (!queue.isEmpty())
      return queue.first();
  }
  const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  return fixed.family();
}

double previewBaseSizePx() {
  const double points = preferences()
                            .value(PreferenceKey::kFontSize,
                                   PreferenceDefault::kFontSizeFallback)
                            .toDouble();
  return qBound(kMinBaseSizePx, (points > 0 ? points : 11.0) * 96.0 / 72.0,
                kMaxBaseSizePx);
}

void ensureSelectable(QComboBox *combo, const QString &current,
                      bool allowEmpty = false) {
  if (current.isEmpty())
    return;
  if (combo->findText(current) < 0)
    combo->addItem(current);
  if (allowEmpty && current.isEmpty())
    combo->setCurrentIndex(0);
  else
    combo->setCurrentIndex(combo->findText(current));
}

void addFontChoices(QComboBox *combo) {
  for (const QString &family : defaultFontFamilies())
    combo->addItem(family);
}

QPageSize presetPageSize(int preset, double widthMm, double heightMm) {
  switch (preset) {
  case 0:
    return QPageSize(QPageSize::A3);
  case 1:
    return QPageSize(QPageSize::A4);
  case 2:
    return QPageSize(QPageSize::A5);
  default: {
    const double width =
        clampFinite(widthMm, kMinCustomPageMm, kMaxCustomPageMm, 210.0);
    const double height =
        clampFinite(heightMm, kMinCustomPageMm, kMaxCustomPageMm, 297.0);
    return QPageSize(QSizeF(width, height), QPageSize::Millimeter,
                     QStringLiteral("Custom"), QPageSize::ExactMatch);
  }
  }
}

} // namespace

QPageLayout PdfExportSettings::buildPageLayout(const QPageLayout &fallback) const {
  const QPageLayout::Orientation pageOrientation =
      landscape ? QPageLayout::Landscape : QPageLayout::Portrait;
  const QPageSize size =
      presetPageSize(pageSizePreset, customWidthMm, customHeightMm);
  QMarginsF margins = fallback.isValid()
                           ? fallback.margins(QPageLayout::Millimeter)
                           : QMarginsF(20.0, 20.0, 20.0, 20.0);
  const QSizeF pageMm = pageOrientation == QPageLayout::Landscape
                            ? size.size(QPageSize::Millimeter).transposed()
                            : size.size(QPageSize::Millimeter);
  // QTextDocument::print() adds a 2 cm document margin on each side, so a
  // layout only has usable content when one page dimension exceeds 40 mm plus
  // printer margins. Prefer the historical 20 mm margins when they fit, then
  // shrink inherited margins (down to zero) for small custom pages instead of
  // accepting a layout whose printable content width is zero.
  auto fitMargins = [](double pageMmValue, double *before, double *after) {
    const double allowed =
        pageMmValue - kDocumentPrintMarginMm - kMinPrintableContentMm;
    if (*before + *after <= allowed + 1e-6)
      return;
    if (40.0 <= allowed + 1e-6) {
      *before = 20.0;
      *after = 20.0;
      return;
    }
    const double total = *before + *after;
    if (total > 0.0 && allowed > 0.0) {
      const double scale = allowed / total;
      *before *= scale;
      *after *= scale;
    } else {
      *before = 0.0;
      *after = 0.0;
    }
  };
  double left = qMax(0.0, margins.left());
  double right = qMax(0.0, margins.right());
  double top = qMax(0.0, margins.top());
  double bottom = qMax(0.0, margins.bottom());
  fitMargins(pageMm.width(), &left, &right);
  fitMargins(pageMm.height(), &top, &bottom);
  margins = QMarginsF(left, top, right, bottom);
  return QPageLayout(size, pageOrientation, margins, QPageLayout::Millimeter);
}

PdfExportSettings PdfExportSettings::withFontOverridesFrom(
    const PdfExportSettings &previous) const {
  PdfExportSettings result = *this;
  result.overrideFonts = previous.overrideFonts;
  result.bodyFamilies = previous.bodyFamilies;
  result.englishFamily = previous.englishFamily;
  result.codeFamilies = previous.codeFamilies;
  result.overrideBaseSize = previous.overrideBaseSize;
  result.baseSizePx = previous.baseSizePx;
  result.overrideLineHeight = previous.overrideLineHeight;
  result.lineHeight = previous.lineHeight;
  return result;
}

ExternalMarkdownExportStyle PdfExportSettings::toExternalStyle() const {
  ExternalMarkdownExportStyle style;
  style.overrideFonts = overrideFonts;
  if (overrideFonts) {
    style.bodyFamilies = bodyFamilies;
    style.englishFamily = englishFamily;
    style.codeFamilies = codeFamilies;
  }
  style.overrideBaseSize = overrideBaseSize;
  if (overrideBaseSize)
    style.baseSizePx =
        clampFinite(baseSizePx, kMinBaseSizePx, kMaxBaseSizePx, 14.0);
  style.overrideLineHeight = overrideLineHeight;
  if (overrideLineHeight)
    style.lineHeight =
        clampFinite(lineHeight, kMinLineHeight, kMaxLineHeight,
                    kDefaultLineHeight);
  return style;
}

QJsonObject PdfExportSettings::toJson() const {
  QJsonObject object;
  object.insert(QStringLiteral("pageSizePreset"), pageSizePreset);
  object.insert(QStringLiteral("landscape"), landscape);
  object.insert(QStringLiteral("customWidthMm"), customWidthMm);
  object.insert(QStringLiteral("customHeightMm"), customHeightMm);
  object.insert(QStringLiteral("overrideFonts"), overrideFonts);
  object.insert(QStringLiteral("bodyFamilies"), QJsonArray::fromStringList(bodyFamilies));
  object.insert(QStringLiteral("englishFamily"), englishFamily);
  object.insert(QStringLiteral("codeFamilies"), QJsonArray::fromStringList(codeFamilies));
  object.insert(QStringLiteral("overrideBaseSize"), overrideBaseSize);
  object.insert(QStringLiteral("baseSizePx"), baseSizePx);
  object.insert(QStringLiteral("overrideLineHeight"), overrideLineHeight);
  object.insert(QStringLiteral("lineHeight"), lineHeight);
  return object;
}

PdfExportSettings PdfExportSettings::fromJson(const QJsonObject &object,
                                              const PdfExportSettings &fallback) {
  PdfExportSettings result = fallback;
  const QJsonValue preset = object.value(QStringLiteral("pageSizePreset"));
  if (preset.isDouble()) {
    const int value = preset.toInt(fallback.pageSizePreset);
    if (value >= 0 && value <= 3)
      result.pageSizePreset = value;
  }
  if (object.value(QStringLiteral("landscape")).isBool())
    result.landscape = object.value(QStringLiteral("landscape")).toBool();
  result.customWidthMm = clampFinite(
      object.value(QStringLiteral("customWidthMm")).toDouble(fallback.customWidthMm),
      kMinCustomPageMm, kMaxCustomPageMm, fallback.customWidthMm);
  result.customHeightMm = clampFinite(
      object.value(QStringLiteral("customHeightMm")).toDouble(fallback.customHeightMm),
      kMinCustomPageMm, kMaxCustomPageMm, fallback.customHeightMm);
  if (object.value(QStringLiteral("overrideFonts")).isBool())
    result.overrideFonts = object.value(QStringLiteral("overrideFonts")).toBool();
  result.bodyFamilies = stringListValue(object.value(QStringLiteral("bodyFamilies")),
                                        fallback.bodyFamilies);
  if (object.value(QStringLiteral("englishFamily")).isString())
    result.englishFamily =
        object.value(QStringLiteral("englishFamily")).toString().trimmed();
  result.codeFamilies = stringListValue(object.value(QStringLiteral("codeFamilies")),
                                        fallback.codeFamilies);
  if (result.overrideFonts) {
    if (result.bodyFamilies.isEmpty())
      result.bodyFamilies = fallback.bodyFamilies;
    if (result.codeFamilies.isEmpty())
      result.codeFamilies = fallback.codeFamilies;
  }
  if (object.value(QStringLiteral("overrideBaseSize")).isBool())
    result.overrideBaseSize =
        object.value(QStringLiteral("overrideBaseSize")).toBool();
  result.baseSizePx = clampFinite(
      object.value(QStringLiteral("baseSizePx")).toDouble(fallback.baseSizePx),
      kMinBaseSizePx, kMaxBaseSizePx, fallback.baseSizePx);
  if (object.value(QStringLiteral("overrideLineHeight")).isBool())
    result.overrideLineHeight =
        object.value(QStringLiteral("overrideLineHeight")).toBool();
  result.lineHeight = clampFinite(
      object.value(QStringLiteral("lineHeight")).toDouble(fallback.lineHeight),
      kMinLineHeight, kMaxLineHeight, fallback.lineHeight);
  return result;
}

PdfExportSettings defaultPdfExportSettings(const QPageLayout &currentPageLayout) {
  PdfExportSettings settings;
  const QPageSize::PageSizeId id = currentPageLayout.pageSize().id();
  if (id == QPageSize::A3)
    settings.pageSizePreset = 0;
  else if (id == QPageSize::A4)
    settings.pageSizePreset = 1;
  else if (id == QPageSize::A5)
    settings.pageSizePreset = 2;
  else {
    settings.pageSizePreset = 3;
    const QSizeF size = currentPageLayout.pageSize().size(QPageSize::Millimeter);
    if (size.isValid()) {
      settings.customWidthMm = clampFinite(size.width(), kMinCustomPageMm,
                                           kMaxCustomPageMm, 210.0);
      settings.customHeightMm = clampFinite(size.height(), kMinCustomPageMm,
                                            kMaxCustomPageMm, 297.0);
    }
  }
  settings.landscape =
      currentPageLayout.orientation() == QPageLayout::Landscape;
  settings.bodyFamilies = QStringList{previewBodyFamily()};
  settings.englishFamily = previewEnglishFamily();
  settings.codeFamilies = QStringList{previewCodeFamily()};
  settings.baseSizePx = previewBaseSizePx();
  settings.lineHeight = kDefaultLineHeight;
  return settings;
}

PdfExportSettings loadPdfExportSettings(const QPageLayout &currentPageLayout) {
  const PdfExportSettings defaults = defaultPdfExportSettings(currentPageLayout);
  const QString raw =
      preferences().value(PreferenceKey::kPdfExportOptions).toString();
  if (raw.trimmed().isEmpty())
    return defaults;
  const QJsonDocument document = QJsonDocument::fromJson(raw.toUtf8());
  if (!document.isObject())
    return defaults;
  return PdfExportSettings::fromJson(document.object(), defaults);
}

void savePdfExportSettings(const PdfExportSettings &settings) {
  preferences().setValue(
      PreferenceKey::kPdfExportOptions,
      QString::fromUtf8(QJsonDocument(settings.toJson()).toJson(QJsonDocument::Compact)));
  preferences().sync();
}

PdfExportDialog::PdfExportDialog(QWidget *parent, bool isMarkdownDocument,
                                 const QPageLayout &currentPageLayout,
                                 const PdfExportSettings &initial)
    : QDialog(parent), markdownDocument(isMarkdownDocument) {
  setWindowTitle(QStringLiteral("导出 PDF"));
  const PdfExportSettings defaults =
      defaultPdfExportSettings(currentPageLayout);
  PdfExportSettings values = initial;
  if (!values.overrideFonts) {
    values.bodyFamilies = defaults.bodyFamilies;
    values.englishFamily = defaults.englishFamily;
    values.codeFamilies = defaults.codeFamilies;
  }
  if (!values.overrideBaseSize)
    values.baseSizePx = defaults.baseSizePx;
  if (!values.overrideLineHeight)
    values.lineHeight = defaults.lineHeight;

  auto *root = new QVBoxLayout(this);
  auto *pageForm = new QFormLayout;
  root->addLayout(pageForm);

  pagePreset = new QComboBox(this);
  pagePreset->addItems({QStringLiteral("A3（297 × 420 mm）"),
                        QStringLiteral("A4（210 × 297 mm）"),
                        QStringLiteral("A5（148 × 210 mm）"),
                        QStringLiteral("自定义")});
  pagePreset->setCurrentIndex(qBound(0, values.pageSizePreset, 3));
  pageForm->addRow(QStringLiteral("页面大小"), pagePreset);
  orientation = new QComboBox(this);
  orientation->addItems({QStringLiteral("纵向"), QStringLiteral("横向")});
  orientation->setCurrentIndex(values.landscape ? 1 : 0);
  pageForm->addRow(QStringLiteral("方向"), orientation);
  customWidth = new QDoubleSpinBox(this);
  customWidth->setRange(kMinCustomPageMm, kMaxCustomPageMm);
  customWidth->setDecimals(1);
  customWidth->setSuffix(QStringLiteral(" mm"));
  customWidth->setValue(values.customWidthMm);
  pageForm->addRow(QStringLiteral("自定义宽度"), customWidth);
  customHeight = new QDoubleSpinBox(this);
  customHeight->setRange(kMinCustomPageMm, kMaxCustomPageMm);
  customHeight->setDecimals(1);
  customHeight->setSuffix(QStringLiteral(" mm"));
  customHeight->setValue(values.customHeightMm);
  pageForm->addRow(QStringLiteral("自定义高度"), customHeight);

  auto *styleGroup = new QGroupBox(QStringLiteral("Markdown 字体与排版"), this);
  auto *styleForm = new QFormLayout(styleGroup);
  root->addWidget(styleGroup);
  auto *styleNote = new QLabel(
      markdownDocument
          ? QStringLiteral("以下覆盖仅作用于本次 PDF 输出，不改变预览字体和文档内容。")
          : QStringLiteral("字体、字号和行高覆盖仅对挂载的 Markdown 文档生效；富文本 PDF 只应用页面大小。"),
      styleGroup);
  styleNote->setWordWrap(true);
  styleForm->addRow(styleNote);

  overrideFonts = new QCheckBox(QStringLiteral("覆盖预览字体"), styleGroup);
  overrideFonts->setChecked(values.overrideFonts);
  styleForm->addRow(overrideFonts);
  bodyFont = new QComboBox(styleGroup);
  addFontChoices(bodyFont);
  const QString bodyFamily = values.bodyFamilies.value(0, defaults.bodyFamilies.value(0));
  ensureSelectable(bodyFont, bodyFamily);
  styleForm->addRow(QStringLiteral("正文字体"), bodyFont);
  englishFont = new QComboBox(styleGroup);
  englishFont->addItem(QStringLiteral("<不设置>"));
  addFontChoices(englishFont);
  if (!values.englishFamily.isEmpty())
    ensureSelectable(englishFont, values.englishFamily, true);
  else
    englishFont->setCurrentIndex(0);
  styleForm->addRow(QStringLiteral("英文字体覆盖"), englishFont);
  codeFont = new QComboBox(styleGroup);
  addFontChoices(codeFont);
  const QString codeFamily = values.codeFamilies.value(0, defaults.codeFamilies.value(0));
  ensureSelectable(codeFont, codeFamily);
  styleForm->addRow(QStringLiteral("等宽 / 代码字体"), codeFont);

  overrideBaseSize = new QCheckBox(QStringLiteral("覆盖正文字号"), styleGroup);
  overrideBaseSize->setChecked(values.overrideBaseSize);
  styleForm->addRow(overrideBaseSize);
  baseSizePx = new QDoubleSpinBox(styleGroup);
  baseSizePx->setRange(kMinBaseSizePx, kMaxBaseSizePx);
  baseSizePx->setDecimals(1);
  baseSizePx->setSingleStep(0.5);
  baseSizePx->setSuffix(QStringLiteral(" px"));
  baseSizePx->setValue(values.baseSizePx);
  styleForm->addRow(QStringLiteral("正文大小"), baseSizePx);

  overrideLineHeight = new QCheckBox(QStringLiteral("覆盖正文行高"), styleGroup);
  overrideLineHeight->setChecked(values.overrideLineHeight);
  styleForm->addRow(overrideLineHeight);
  lineHeight = new QDoubleSpinBox(styleGroup);
  lineHeight->setRange(kMinLineHeight, kMaxLineHeight);
  lineHeight->setDecimals(2);
  lineHeight->setSingleStep(0.05);
  lineHeight->setValue(values.lineHeight);
  styleForm->addRow(QStringLiteral("行高倍数"), lineHeight);

  auto refreshControls = [this] {
    const bool custom = pagePreset->currentIndex() == 3;
    customWidth->setEnabled(custom);
    customHeight->setEnabled(custom);
    const bool fontOn = markdownDocument && overrideFonts->isChecked();
    bodyFont->setEnabled(fontOn);
    englishFont->setEnabled(fontOn);
    codeFont->setEnabled(fontOn);
    overrideFonts->setEnabled(markdownDocument);
    baseSizePx->setEnabled(markdownDocument && overrideBaseSize->isChecked());
    overrideBaseSize->setEnabled(markdownDocument);
    lineHeight->setEnabled(markdownDocument && overrideLineHeight->isChecked());
    overrideLineHeight->setEnabled(markdownDocument);
  };
  connect(pagePreset, &QComboBox::currentIndexChanged, this,
          [refreshControls](int) { refreshControls(); });
  connect(overrideFonts, &QCheckBox::toggled, this,
          [refreshControls](bool) { refreshControls(); });
  connect(overrideBaseSize, &QCheckBox::toggled, this,
          [refreshControls](bool) { refreshControls(); });
  connect(overrideLineHeight, &QCheckBox::toggled, this,
          [refreshControls](bool) { refreshControls(); });
  refreshControls();

  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  if (QPushButton *next = buttons->button(QDialogButtonBox::Ok))
    next->setText(QStringLiteral("下一步"));
  auto *resetButton =
      buttons->addButton(QStringLiteral("恢复默认"), QDialogButtonBox::ResetRole);
  root->addWidget(buttons);
  connect(resetButton, &QPushButton::clicked, this,
          [this, defaults, refreshControls] {
    const PdfExportSettings &restore = defaults;
    pagePreset->setCurrentIndex(qBound(0, restore.pageSizePreset, 3));
    orientation->setCurrentIndex(restore.landscape ? 1 : 0);
    customWidth->setValue(restore.customWidthMm);
    customHeight->setValue(restore.customHeightMm);
    if (markdownDocument) {
      overrideFonts->setChecked(false);
      overrideBaseSize->setChecked(false);
      overrideLineHeight->setChecked(false);
      ensureSelectable(bodyFont, restore.bodyFamilies.value(0));
      if (restore.englishFamily.isEmpty())
        englishFont->setCurrentIndex(0);
      else
        ensureSelectable(englishFont, restore.englishFamily, true);
      ensureSelectable(codeFont, restore.codeFamilies.value(0));
      baseSizePx->setValue(restore.baseSizePx);
      lineHeight->setValue(restore.lineHeight);
    }
    refreshControls();
  });
  connect(buttons, &QDialogButtonBox::accepted, this, [this] {
    if (pagePreset->currentIndex() == 3 &&
        (customWidth->value() < kMinCustomPageMm ||
         customHeight->value() < kMinCustomPageMm)) {
      QMessageBox::warning(this, QStringLiteral("导出 PDF"),
                           QStringLiteral("自定义页面宽高不能小于 50 mm。"));
      return;
    }
    if (markdownDocument && overrideFonts->isChecked() &&
        (bodyFont->currentText().trimmed().isEmpty() ||
         codeFont->currentText().trimmed().isEmpty())) {
      QMessageBox::warning(this, QStringLiteral("导出 PDF"),
                           QStringLiteral("覆盖字体时正文字体和等宽字体不能为空。"));
      return;
    }
    accept();
  });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  pagePreset->setFocus();
  resize(520, sizeHint().height());
}

PdfExportSettings PdfExportDialog::settings() const {
  PdfExportSettings result;
  result.pageSizePreset = pagePreset->currentIndex();
  result.landscape = orientation->currentIndex() == 1;
  result.customWidthMm = customWidth->value();
  result.customHeightMm = customHeight->value();
  result.overrideFonts = markdownDocument && overrideFonts->isChecked();
  result.bodyFamilies = QStringList{bodyFont->currentText().trimmed()};
  result.englishFamily = englishFont->currentIndex() <= 0
                             ? QString()
                             : englishFont->currentText().trimmed();
  result.codeFamilies = QStringList{codeFont->currentText().trimmed()};
  result.overrideBaseSize = markdownDocument && overrideBaseSize->isChecked();
  result.baseSizePx = baseSizePx->value();
  result.overrideLineHeight = markdownDocument && overrideLineHeight->isChecked();
  result.lineHeight = lineHeight->value();
  return result;
}
