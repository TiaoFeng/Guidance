#pragma once
#include "external_preview.h"
#include <QDialog>
#include <QJsonObject>
#include <QPageLayout>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

// User-editable PDF export settings. These are independent from the print
// printer/printer page setup and from the live Markdown preview/source font
// preferences: they only affect the PDF output clone.
struct PdfExportSettings {
  // 0 = A3, 1 = A4, 2 = A5, 3 = custom (millimetres).
  int pageSizePreset = 1;
  bool landscape = false;
  double customWidthMm = 210.0;
  double customHeightMm = 297.0;
  bool overrideFonts = false;
  QStringList bodyFamilies;
  QString englishFamily;
  QStringList codeFamilies;
  bool overrideBaseSize = false;
  double baseSizePx = 14.0;
  bool overrideLineHeight = false;
  double lineHeight = 1.55;

  QPageLayout buildPageLayout(const QPageLayout &fallback) const;
  // Page-only exports (rich-text documents) must not disable the Markdown
  // font/size/line-height overrides remembered from a previous PDF export.
  PdfExportSettings withFontOverridesFrom(const PdfExportSettings &previous) const;
  ExternalMarkdownExportStyle toExternalStyle() const;
  QJsonObject toJson() const;
  static PdfExportSettings fromJson(const QJsonObject &object,
                                    const PdfExportSettings &fallback);
};

PdfExportSettings defaultPdfExportSettings(const QPageLayout &currentPageLayout);
PdfExportSettings loadPdfExportSettings(const QPageLayout &currentPageLayout);
void savePdfExportSettings(const PdfExportSettings &settings);

class PdfExportDialog : public QDialog {
public:
  PdfExportDialog(QWidget *parent, bool markdownDocument,
                  const QPageLayout &currentPageLayout,
                  const PdfExportSettings &initial);
  PdfExportSettings settings() const;

private:
  bool markdownDocument = false;
  QComboBox *pagePreset = nullptr;
  QComboBox *orientation = nullptr;
  QDoubleSpinBox *customWidth = nullptr;
  QDoubleSpinBox *customHeight = nullptr;
  QCheckBox *overrideFonts = nullptr;
  QComboBox *bodyFont = nullptr;
  QComboBox *englishFont = nullptr;
  QComboBox *codeFont = nullptr;
  QCheckBox *overrideBaseSize = nullptr;
  QDoubleSpinBox *baseSizePx = nullptr;
  QCheckBox *overrideLineHeight = nullptr;
  QDoubleSpinBox *lineHeight = nullptr;
};
