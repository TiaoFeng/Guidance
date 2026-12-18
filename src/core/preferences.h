#pragma once
#include <QDir>
#include <QFile>
#include <QFont>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QTextCharFormat>

namespace MonoMetrics {
QFont codeFontFor(const QTextCharFormat &format,
                         const QFont &defaultFont);
} // namespace MonoMetrics

QSettings &preferences();

QString &systemStyleName();

QString &dataDirectory();

QString dataDirForLocationKey(const QString &key);

// Write a JSON object atomically with owner-only permissions
// where the platform supports them. Permissions are restricted
// after opening the QSaveFile target (setting them before open
// does not reliably apply on Unix); failure there only warns and
// never blocks the save (e.g. Windows relies on directory ACLs).
bool writeJson(const QString &filePath, const QJsonObject &object,
                      QString *error = nullptr);

// Interface-style selection is UI behavior and lives in
// src/ui/office.cpp; core keeps only the preference storage.

