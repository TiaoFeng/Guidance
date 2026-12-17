#pragma once
#include <QString>
#include <QUrl>

QString normalizedPathSeparators(QString path);

// Canonical path when the target exists (resolves links), otherwise the
// cleaned absolute path. Separators are normalized for prefix compares.
QString containmentPath(const QString &path);

bool pathInsideDirectory(const QString &dir, const QString &path);

bool isAllowedExternalUrl(const QUrl &url);

// Resolve a document hyperlink to an openable URL. Deliberately uses
// plain QUrl parsing, not QUrl::fromUserInput(): its path/domain
// guessing would turn relative link targets such as "notes/book.md"
// or bare "www.example.com" into guessed http:// requests. Only
// explicit http/https/mailto URLs pass isAllowedExternalUrl().
QUrl allowedExternalUrlFromHref(const QString &href);

bool openExternalUrl(const QString &href);

