#pragma once
#include <QString>
#include <QUrl>

QString normalizedPathSeparators(QString path);

// Canonical path when the target exists (resolves links), otherwise the
// cleaned absolute path. Separators are normalized for prefix compares.
QString containmentPath(const QString &path);

// Canonical path with separators normalized; empty when the target does
// not exist. Callers use this when both sides must actually resolve.
QString canonicalPath(const QString &path);

// True when both paths resolve canonically and `path` is strictly inside
// `dir` (either may be a user-chosen symlink path; trailing separators on
// the directory are ignored). Empty/non-resolving paths never match.
bool pathInsideCanonicalDirectory(const QString &dir, const QString &path);

bool pathInsideDirectory(const QString &dir, const QString &path);

bool isAllowedExternalUrl(const QUrl &url);

// Resolve a document hyperlink to an openable URL. Deliberately uses
// plain QUrl parsing, not QUrl::fromUserInput(): its path/domain
// guessing would turn relative link targets such as "notes/book.md"
// or bare "www.example.com" into guessed http:// requests. Only
// explicit http/https/mailto URLs pass isAllowedExternalUrl().
QUrl allowedExternalUrlFromHref(const QString &href);

bool openExternalUrl(const QString &href);

