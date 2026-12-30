/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef COPYTARGETS_H
#define COPYTARGETS_H

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

// Looks at and deletes what a copy writes to: a destination folder, the files of a pattern in
// it, or an opened source on this computer; and lists the files of a source. Meant for worker
// threads: a stored account is applied to the calling thread as network-only credentials (like
// "runas /netonly", the way robocopy is started), and taken off again before returning.
// Junctions and symbolic links are counted and deleted as links, never followed.
namespace COpyTargets {

struct Target {
    QString folder;
    // "*": the folder itself with everything in it. Otherwise the files in the folder that
    // match the pattern (e.g. "movie.mp4"); the folder is kept.
    QString pattern = QStringLiteral("*");
    // With a pattern: also the matching files in subfolders.
    bool recursive = false;
    QString accountName;
};

struct Inspection {
    // False when the folder (or its share) could not be reached; error says why.
    bool reachable = false;
    bool exists = false;
    int fileCount = 0;
    int folderCount = 0;
    qint64 totalBytes = 0;
    // Also set when the folder was reached but parts of it could not be read.
    QString error;
};

// Which files robocopy copies from a source.
struct SourceQuery {
    QString folder;
    // Robocopy-style name pattern of the files (* and ?).
    QString pattern = QStringLiteral("*");
    // Also the files in subfolders.
    bool recursive = true;
    // Leaves out hidden and system files, but not what is in hidden folders, like /XA:SH.
    bool skipHidden = false;
    // Name patterns left out at any depth, like /XD and /XF.
    QStringList excludedFolders;
    QStringList excludedFiles;
    // Also fills fileIndex and fileEnds.
    bool indexFiles = false;
    QString accountName;

    bool operator==(const SourceQuery &other) const = default;
};

// The files of a source, in the order robocopy visits them: the files of a folder, then its
// subfolders depth-first, each in directory order. Robocopy does not list unchanged files, so
// the position of a listed file also tells which files it has passed.
struct SourceFiles {
    int fileCount = 0;
    qint64 totalBytes = 0;
    // fileKey() of the path -> index into fileEnds.
    QHash<QString, int> fileIndex;
    // Bytes of all files up to and including each file.
    QList<qint64> fileEnds;
    // Set when the account could not be used and nothing was listed.
    QString error;
};

Inspection inspect(const Target &target, const std::atomic_bool &cancel);
// True when nothing of the target is left, also when there was nothing to delete.
bool remove(const Target &target, const std::atomic_bool &cancel, QString *error);
// Folders that cannot be read are left out; robocopy reports them.
SourceFiles listSource(const SourceQuery &query, const std::atomic_bool &cancel);
// Key of a source file, for both the listed paths and the full paths robocopy prints (/FP).
QString fileKey(const QString &path);

// Runs work on the calling thread with the stored account's network-only credentials, or as
// the current user without an account. False, with *error set and work not run, when the
// account cannot be used.
bool runAs(const QString &accountName, const std::function<void()> &work, QString *error);

} // namespace COpyTargets

#endif // COPYTARGETS_H
