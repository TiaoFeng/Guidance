#pragma once
#include <QImage>
#include <QString>
#include <QTextDocument>
#include <QUrl>
#include <memory>

class QImageReader;

// Encode the image as PNG and store it under assets/ by content hash.
// (Moved from Formatting::storeImage so core does not depend on ui.)
QString storeImageAsset(const QImage &image);

// Resolve a document image reference to a file that must live directly
// under <dataDirectory>/assets. Returns {} for anything else,
// including a symlinked assets/ directory and files whose final
// target (after resolving any symlink) is not directly inside the
// canonical assets directory -- a string-prefix check alone would
// happily read through a link planted inside assets/ to anywhere on
// disk. Missing directories/files simply yield {}. The final target
// after resolving links must itself exist as a regular file (not a
// link), so a dangling symlink is rejected on every platform.
QString resolveAssetFile(const QString &name);

// Resolve an image reference relative to the directory of an external
// Markdown document. Only relative paths whose canonical target stays inside
// canonical rootDir are accepted; absolute paths, URLs/schemes, Windows drive
// or ADS colons, device names, backslashes and parent traversal are refused.
// The caller applies the normal bounded image decode afterwards.
QString resolveExternalDocumentImage(const QString &rootDir,
                                     const QString &name);

inline constexpr int kMaxImageBytes = 32 * 1024 * 1024;
inline constexpr qint64 kMaxImagePixels = 50'000'000;
// Pixel-count check written as a division so extreme dimensions
// cannot overflow a multiplication first.
inline bool exceedsImagePixelLimit(qint64 width, qint64 height) {
  if (width <= 0 || height <= 0)
    return false;
  return width > kMaxImagePixels / height;
}
inline bool exceedsImagePixelLimit(const QImage &image) {
  return exceedsImagePixelLimit(image.width(), image.height());
}
// Bounding size of an image rotated by `degrees`, computed from
// the rotated corner rectangle only -- callers adjusting a
// rotation interactively must not pay for a full-image transform
// on every angle change; the one real transform happens when the
// rotation is confirmed.
QSize rotatedImageSize(const QSize &size, double degrees);
// Width/height of rotatedImageSize(), with a 1px floor.
double rotatedImageAspect(const QSize &size, double degrees);
// Upper bound on data: images decoded per HTML paste; excess images are
// left for stripInvalidImages() to remove.
inline constexpr int kMaxEmbeddedDataImagesPerPaste = 20;

// Decode with pre-read size checks so crafted headers cannot force
// unbounded allocations. The global QImageReader limit set in main()
// is a second backstop.
bool decodeBoundedImage(QImageReader &reader, bool allowSvg,
                               QImage &image);

bool decodeBoundedImageData(const QByteArray &bytes, bool allowSvg,
                                   QImage &image);

bool decodeBoundedImageFile(const QString &path, bool allowSvg,
                                   QImage &image);

// Pre-resolve every image fragment of an export clone before any
// format writer (HTML, Markdown, PDF, ODT, plain text) sees it,
// and remove the ones that cannot be exported safely: names that
// are not plain assets/ files, asset files whose final target
// leaves assets/ (symlinks included), oversized files, and files
// that do not decode within the same bounds the document loader
// applies. Checking only the name is not enough -- a clone handed
// to a printer or ODF writer must never be able to pull an
// outside-system file through a link planted in assets/, and an
// undecodable or oversized asset must not reach any format as a
// dangling reference either. Returns how many fragments were
// removed so the caller can report them.
int stripImagesFailingExportValidation(QTextDocument *doc);

// The one output-document preparation every output path shares
// (all exports, printing, print preview): clone the document,
// strip images failing export validation (pre-resolving the
// valid ones into the clone's resource cache), strip the runtime
// CJK spacing and AutoFamily-derived fonts, and restore the
// stored table widths and image
// sizes over their display-fitted values. The clone therefore
// carries no derived display state and cannot pull an image from
// outside the validated assets through a printer or writer.
// Returns the cleaned clone; *removed (when given) receives how
// many image fragments failed validation and were removed.
std::unique_ptr<QTextDocument> prepareOutputDocument(QTextDocument *doc,
                                                     int *removed = nullptr);

// Paged-output fitting pass, separate from the serialization
// preparation above (HTML/Markdown/ODT exports keep their logical
// stored sizes). Mutates the output clone `doc` for printing:
//   * clears the root frame's top/bottom scroll margins (the live
//     editor pads the document end with a viewport-height bottom
//     margin so the caret can scroll past the end; printing that
//     margin would leave a blank trailing page) while preserving
//     left/right content margins;
//   * fits every top-level table to pageContentWidth in document
//     units: resolves the restored stored original column
//     constraints (fixed/percentage/mixed) against the available
//     column budget, accounts for the table frame overhead Qt adds
//     around column constraints (borders, cell spacing, frame
//     padding/margins), and compresses oversized tables
//     proportionally with Markdown::fitTableWidths (falling back to
//     a smaller minimum only when an extreme column count cannot
//     fit the normal 30px readable floor). TableMeta::OriginalConstraints
//     is never rewritten, so stored sizes stay intact;
//   * fits every image fragment (including images inside table
//     cells) whose logical/natural width exceeds the available
//     block or cell width, scaling proportionally and preserving
//     alt/original/rotation metadata while clearing derived fit and
//     zoom properties. Images that already fit, natural images
//     that fit, and unresolved width-0 images are left untouched.
void fitOutputDocumentToPage(QTextDocument *doc, double pageContentWidth);

// Qt 6.10's PDF engine keys embedded font subsets by QFontEngine::FaceId.
// All instances of a variable font share one face id because QTextCharFormat
// cannot carry QFont variable axes, so when the document mixes weights (for
// example a bold heading followed by regular body text) the first weight in
// the document is reused for every run: the whole PDF looks bold, or real
// bold text loses its weight. For variable-font text this normalizes the
// output clone to Normal weight and emulates heavier weights with a vector
// outline; static fonts keep their real weights. Only call this on output
// clones used for PDF/printing; screen documents keep their original fonts.
void stabilizeVariableFontWeights(QTextDocument *doc);

// MIME type of a validated asset file, from the image plugin's
// format name with a magic-byte fallback. Never assumed PNG:
// assets written by older versions may be JPEG/GIF/etc.
QString mimeTypeForImageFile(const QString &path);

// Embed every resolvable asset image of `doc` into serialized
// HTML as a data: URI with the file's actual MIME type. The src
// needle is matched in its HTML-escaped form first (Qt escapes
// e.g. '&' in asset names to "&amp;" in attributes, which a raw
// string replace would miss and leave a dangling relative path),
// then in raw form. Unresolvable names are left alone (export
// validation has already stripped those fragments).
QString embedAssetImagesInHtml(const QString &html,
                                        QTextDocument *doc);

// Document resource backstop: only plain files under
// <dataDirectory>/assets may be loaded as images, within the
// size/pixel/decode limits. Returning an invalid QVariant for
// everything else (including data: URIs and local files outside
// assets/) prevents QTextDocument's default data:/file fallback
// from loading resources the document should never reference.
// When an external image root is set (read-only preview of a mounted
// Markdown file), only relative images inside that canonical directory
// subtree are accepted instead; the data assets directory is not used.
class GuidanceDocument : public QTextDocument {
  QString externalImageRoot_;

public:
  using QTextDocument::QTextDocument;
  void setExternalImageRoot(const QString &rootDir);
  QString externalImageRoot() const { return externalImageRoot_; }
  QVariant loadResource(int type, const QUrl &name) override;
};

// Clipboard image sources are untrusted and must never trigger a
// network request or a local-file read. Only an existing assets/
// file or a strictly validated data:image/*;base64 URI (byte,
// pixel and decode limits, no SVG) is stored; every other source
// (http/https, protocol-relative, file://, relative paths ...) is
// rejected here and left for stripInvalidImages() to remove.
QString saveEmbeddedImageSource(const QString &source);

// Rewrite acceptable data: <img> sources in clipboard HTML to
// stored assets/ files. Other <img> tags are left untouched for
// stripInvalidImages() after insertion. At most
// kMaxEmbeddedDataImagesPerPaste data: images are decoded; any excess
// images are stripped after insertion to bound decoding work.
QString localizeEmbeddedImagesInHtml(const QString &html);
