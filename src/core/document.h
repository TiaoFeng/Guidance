#pragma once
#include "size_limits.h"
#include "markdown.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>


// HTML carries the rich formatting. A trailing comment preserves Qt properties
// which have no reliable HTML round trip (notably code fences and task
// markers).
namespace RichDocument {
// Identity of a block for relocation after an HTML round trip: its
// text plus the names of any images it contains. Block numbers shift
// when Qt re-parses HTML (merged/split paragraphs), so metadata is
// matched back by this hash when present; metadata written before
// this field existed has no hash and is matched by block number.
QString blockTextHash(const QTextBlock &block);
// Metadata numbers must be whole JSON numbers within int range.
// Anything else (strings, booleans, fractions like 1.9, 1e20, ...)
// is malformed and rejected instead of being coerced or truncated
// through QJsonValue::toInt().
bool metadataInt(const QJsonValue &value, qint64 &out);
// Finite-double counterpart: the value must be a JSON number and
// finite (no NaN/infinity from oversized exponents such as 1e999).
bool metadataFiniteDouble(const QJsonValue &value, double &out);
// Bounds for values that reach layout or formatting consumers,
// where a crafted magnitude (heading 2e9, point size 1e308, image
// dimension 1e308) could otherwise force huge allocations or
// signed overflow downstream. read() rejects (block level) or
// skips (run level) anything outside these ranges -- never a
// partial application.
inline constexpr int kMaxHeadingLevel = 6;
inline constexpr int kMaxQuoteLevel = 32;
inline constexpr double kMaxInlinePointSize = 400.0;
// Alias of the shared stored-image bound in markdown.h, kept so
// existing qualified references keep working; the pixel-product
// half of the bound lives in Markdown::storedImageSizeWithinBounds.
inline constexpr double kMaxImageDimension =
    Markdown::kMaxStoredImageDimension;
inline constexpr int kMaxFontNameLength = 256;
inline constexpr int kMaxFontQueueLength = 128;
inline constexpr int kMaxCodeLanguageLength = 64;
QString write(QTextDocument *doc);
// Strictly decode the trailing Guidance metadata comment. Stored
// metadata is proportional to the number of fragments, but a crafted
// clipboard payload must not be able to force unbounded work, hence
// the kMaxGuidanceMetadataEncodedSize cap and abort-on-error
// Base64 (write() trims to the same cap). On success
// *contentEnd (if given) is the index where the metadata starts, so
// callers can recover the HTML portion via html.left(*contentEnd).
bool decodeGuidanceMetadata(const QString &html, QJsonArray *blocks,
                                   int *contentEnd = nullptr);
// Entries/runs that cannot be matched or are malformed are skipped
// (never applied to the wrong block); when skippedMetadata is
// given it receives their count, and a warning is logged whenever
// anything was skipped so silent metadata loss is visible.
bool read(QTextDocument *doc, const QString &html,
                 int *skippedMetadata = nullptr);
} // namespace RichDocument
