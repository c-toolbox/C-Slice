/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ROBOCOPYRUNNER_H
#define ROBOCOPYRUNNER_H

#include <QObject>
#include <QString>
#include <QStringList>

class QProcess;
class QThread;
class QWinEventNotifier;

// The errors in robocopy's output that its exit code can leave out. The code is below 8
// ("success") also when robocopy could not delete extra files or folders, or gave up on a folder
// that it could not open or create.
class RobocopyErrors {
public:
    explicit RobocopyErrors(bool multithreaded = false);

    void readLine(const QString &line);

    // Extra files and folders that were not deleted, and the path and reason of the first one.
    int undeletedCount() const { return m_undeletedCount; }
    QString firstUndeleted() const { return m_firstUndeleted; }
    // The first other error that robocopy gave up on; empty without one.
    QString abandoned() const { return m_abandoned.isEmpty() ? m_open : m_abandoned; }

private:
    bool m_multithreaded;
    int m_undeletedCount = 0;
    QString m_firstUndeleted;
    // The last error, until robocopy waits to try again.
    QString m_open;
    QString m_abandoned;
};

// Runs one robocopy process, either as the current user or with a stored account from
// COpyCredentials. A stored account is applied as network-only credentials (like
// "runas /netonly"): only this robocopy process authenticates with it.
class RobocopyRunner : public QObject {
    Q_OBJECT

public:
    explicit RobocopyRunner(QObject *parent = nullptr);
    ~RobocopyRunner() override;

    void start(const QStringList &arguments, const QString &accountName = QString());
    void kill();
    // Bytes robocopy has written to files so far, from its process I/O counters; -1 when
    // unknown. Unlike the listed files this follows the actual copy, also with /MT and /NP.
    qint64 writtenBytes() const;

Q_SIGNALS:
    void output(const QString &text);
    // Emitted once. failure is empty when robocopy ran and exitCode is its exit code.
    void finished(int exitCode, const QString &failure);

private:
    void startAsAccount(const QStringList &arguments, const QString &accountName);
    void failLater(const QString &failure);
    void finishOnce(int exitCode, const QString &failure);
    void processExited(int exitCode, const QString &failure);
    void maybeFinish();
    void forwardOutput(const QString &text, qint64 bytes);
#ifdef Q_OS_WIN
    QStringList withUnicodeLog(const QStringList &arguments);
    void releaseUnicodeLog();
#endif

    QProcess *m_process = nullptr;
    bool m_finished = false;
    bool m_killed = false;
    // Robocopy's own output also counts as written bytes.
    qint64 m_outputBytes = 0;
    // Output bytes after the last complete line, decoded once the line is complete.
    QByteArray m_pendingOutput;
    // finished() waits for the exit and for the last output of both streams.
    bool m_processExited = false;
    bool m_readerDone = true;
    bool m_logDone = true;
    int m_exitCode = -1;
    QString m_exitFailure;

#ifdef Q_OS_WIN
    // Opened for the I/O counters of a robocopy started with QProcess.
    void *m_queryHandle = nullptr;
    void *m_processHandle = nullptr;
    QThread *m_readerThread = nullptr;
    QWinEventNotifier *m_exitNotifier = nullptr;
    // The named pipe robocopy writes its log to with /UNILOG, and the thread that reads it.
    QString m_logPipeName;
    QThread *m_logThread = nullptr;
#endif
};

#endif // ROBOCOPYRUNNER_H
