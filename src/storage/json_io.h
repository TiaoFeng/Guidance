#pragma once
#include <QJsonObject>
#include <QString>

// Write a JSON object atomically with owner-only permissions
// where the platform supports them. Permissions are restricted
// after opening the QSaveFile target (setting them before open
// does not reliably apply on Unix); failure there only warns and
// never blocks the save (e.g. Windows relies on directory ACLs).
bool writeJson(const QString &filePath, const QJsonObject &object,
               QString *error = nullptr);
