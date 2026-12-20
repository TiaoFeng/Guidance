#pragma once
#include "preference_keys.h"
#include <QSettings>
#include <QString>

QSettings &preferences();

QString &dataDirectory();

QString dataDirForLocationKey(const QString &key);

// Interface-style selection is UI behavior and lives in
// src/ui/office.cpp; core keeps only the preference storage.

