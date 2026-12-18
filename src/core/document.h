#pragma once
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
QString write(QTextDocument *doc);
// Strictly decode the trailing Guidance metadata comment. Stored
// metadata is proportional to the number of fragments, but a crafted
// clipboard payload must not be able to force unbounded work, hence
// the 32 MiB encoded-size cap and abort-on-error Base64. On success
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
