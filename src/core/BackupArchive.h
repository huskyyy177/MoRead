#pragma once

#include <QList>
#include <QPair>
#include <QString>

namespace mread::backup {

// Only files already missing at backup time may be absent from an archive.
bool recordMissingFiles(const QString &snapshot, const QString &bookDirectory, QString *error);

// Write a complete snapshot atomically. Each pair is {archive name, source file}.
bool write(const QString &path, const QList<QPair<QString, QString>> &files, QString *error);

// The destination must be a new, empty staging directory.
bool extractAndValidate(const QString &path, const QString &destination, QString *error);

} // namespace mread::backup
