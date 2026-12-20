#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QString>

class QFile;

// Write a JSON object atomically with owner-only permissions
// where the platform supports them. Permissions are restricted
// after opening the QSaveFile target (setting them before open
// does not reliably apply on Unix); failure there only warns and
// never blocks the save (e.g. Windows relies on directory ACLs).
bool writeJson(const QString &filePath, const QJsonObject &object,
               QString *error = nullptr);

// Read an already-open file completely, rejecting files larger than
// `limit` bytes (including files that grow after an earlier size check)
// and read errors. `out` is left unspecified on failure.
bool readAllWithinLimit(QFile &file, qint64 limit, QByteArray *out);
