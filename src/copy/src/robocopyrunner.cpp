/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "robocopyrunner.h"
#include "copycredentials.h"

#include <QAtomicInteger>
#include <QCoreApplication>
#include <QProcess>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QThread>
#include <QUuid>

#include <algorithm>
#include <cwchar>

#ifdef Q_OS_WIN
#include <QWinEventNotifier>

#include <windows.h>
#endif

namespace {

#ifdef Q_OS_WIN
// Quotes one argument for the MSVC runtime command-line parser used by robocopy.
QString quoteArgument(const QString &argument)
{
    static const QRegularExpression needsQuotes(QStringLiteral("[\\s\"]"));
    if (!argument.isEmpty() && !needsQuotes.match(argument).hasMatch()) {
        return argument;
    }
    QString quoted = QStringLiteral("\"");
    int backslashes = 0;
    for (const QChar c : argument) {
        if (c == QLatin1Char('\\')) {
            ++backslashes;
            continue;
        }
        if (c == QLatin1Char('"')) {
            quoted += QString(backslashes * 2 + 1, QLatin1Char('\\')) + QLatin1Char('"');
        } else {
            quoted += QString(backslashes, QLatin1Char('\\')) + c;
        }
        backslashes = 0;
    }
    quoted += QString(backslashes * 2, QLatin1Char('\\')) + QLatin1Char('"');
    return quoted;
}

QString robocopyExecutable()
{
    wchar_t systemDirectory[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(systemDirectory, MAX_PATH);
    return QString::fromWCharArray(systemDirectory, static_cast<int>(length)) + QStringLiteral("\\robocopy.exe");
}
#endif

#ifdef Q_OS_WIN
// The OEM code page of the system. GetOEMCP() does not tell it: the UTF-8 manifest of C-Opy
// makes that 65001 for C-Opy itself, while robocopy has no such manifest.
UINT systemOemCodePage()
{
    static const UINT codePage = [] {
        wchar_t value[16] = {};
        DWORD size = sizeof(value);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Nls\\CodePage", L"OEMCP",
                RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS) {
            const UINT parsed = static_cast<UINT>(std::wcstoul(value, nullptr, 10));
            if (parsed != 0 && IsValidCodePage(parsed)) {
                return parsed;
            }
        }
        DWORD localeCodePage = 0;
        if (GetLocaleInfoEx(LOCALE_NAME_SYSTEM_DEFAULT, LOCALE_IDEFAULTCODEPAGE | LOCALE_RETURN_NUMBER,
                reinterpret_cast<LPWSTR>(&localeCodePage), sizeof(localeCodePage) / sizeof(wchar_t)) && localeCodePage != 0) {
            return static_cast<UINT>(localeCodePage);
        }
        return GetOEMCP();
    }();
    return codePage;
}
#endif

// Robocopy writes redirected output in the system OEM code page (437 or 850 on Western
// systems, where "å" is the byte 0x86): not in the ANSI code page, not in the console code
// page, and /UNICODE does not change that. Characters the code page lacks come out as "?",
// so the file lines are read from the Unicode log instead (see withUnicodeLog); stdout then
// only has what robocopy reports before it opens the log, such as an invalid parameter.
QString decodeRobocopyOutput(QByteArrayView bytes)
{
#ifdef Q_OS_WIN
    if (bytes.isEmpty()) {
        return QString();
    }
    const UINT codePage = systemOemCodePage();
    const int size = static_cast<int>(bytes.size());
    const int length = MultiByteToWideChar(codePage, 0, bytes.data(), size, nullptr, 0);
    QString text(length, Qt::Uninitialized);
    MultiByteToWideChar(codePage, 0, bytes.data(), size, reinterpret_cast<wchar_t *>(text.data()), length);
    return text;
#else
    return QString::fromLocal8Bit(bytes);
#endif
}

// Decodes the complete lines in pending and keeps the rest for the next read, so that a
// double-byte character is never split; final decodes everything.
QString takeOutputLines(QByteArray &pending, bool final)
{
    const qsizetype end = final ? pending.size() : qMax(pending.lastIndexOf('\n'), pending.lastIndexOf('\r')) + 1;
    if (end <= 0) {
        return QString();
    }
    const QString text = decodeRobocopyOutput(QByteArrayView(pending).first(end));
    pending.remove(0, end);
    return text;
}

// The complete lines of pending, so that the lines of the log and of stdout never mix.
QString takeLines(QString &pending, bool final)
{
    const qsizetype end = final ? pending.size() : qMax(pending.lastIndexOf(QLatin1Char('\n')), pending.lastIndexOf(QLatin1Char('\r'))) + 1;
    if (end <= 0) {
        return QString();
    }
    const QString text = pending.first(end);
    pending.remove(0, end);
    return text;
}

#ifdef Q_OS_WIN
// Options with which robocopy already writes a log of its own, or writes the log to stdout too.
bool writesOwnLog(const QStringList &arguments)
{
    return std::any_of(arguments.cbegin(), arguments.cend(), [](const QString &argument) {
        return argument.startsWith(QStringLiteral("/LOG"), Qt::CaseInsensitive)
            || argument.startsWith(QStringLiteral("/UNILOG"), Qt::CaseInsensitive)
            || argument.compare(QStringLiteral("/TEE"), Qt::CaseInsensitive) == 0;
    });
}
#endif

} // namespace

RobocopyErrors::RobocopyErrors(bool multithreaded)
    : m_multithreaded(multithreaded)
{
}

void RobocopyErrors::readLine(const QString &line)
{
    if (!line.contains(QStringLiteral("ERROR ")) && !line.contains(QStringLiteral("Waiting "))) {
        return;
    }
    // "ERROR 5 (0x00000005) Deleting Extra File D:\Show\old.png", or the wait before a retry. With
    // /MT the lines of several threads can run together: a line can hold several of them, and a
    // path also ends where the next message begins.
    static const QRegularExpression message(QStringLiteral(
        "ERROR (\\d+) \\(0x[0-9A-Fa-f]+\\) (Deleting Extra (?:File|Directory) )?"
        "(.+?)(?=\\t|\\d{4}/\\d\\d/\\d\\d |Waiting \\d+ seconds\\.\\.\\.|$)"
        "|Waiting \\d+ seconds\\.\\.\\."));
    for (const QRegularExpressionMatch &match : message.globalMatch(line)) {
        if (!match.hasCaptured(1)) {
            // Robocopy tries again, so the last error is not final.
            m_open.clear();
            continue;
        }
        const QString what = match.captured(3).trimmed();
        const QString error = QStringLiteral("%1: %2").arg(what, qt_error_string(match.captured(1).toInt()));
        if (match.hasCaptured(2)) {
            // Never tried again, and not part of the exit code.
            if (m_undeletedCount++ == 0) {
                m_firstUndeleted = error;
            }
            continue;
        }
        if (m_multithreaded) {
            // It is unknown which thread waits, but the exit code covers everything inside the
            // destination folder. It leaves out the folder itself, which is opened first.
            if (!what.startsWith(QStringLiteral("Accessing "))) {
                continue;
            }
        } else if (m_abandoned.isEmpty()) {
            m_abandoned = m_open;
        }
        m_open = error;
    }
}

RobocopyRunner::RobocopyRunner(QObject *parent)
    : QObject(parent)
{
}

RobocopyRunner::~RobocopyRunner()
{
    m_finished = true;
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(1000);
    }
#ifdef Q_OS_WIN
    if (m_processHandle) {
        // Ending the process closes its end of the pipe, which ends the reader thread.
        TerminateProcess(m_processHandle, 1);
        WaitForSingleObject(m_processHandle, 2000);
    }
    if (m_readerThread) {
        m_readerThread->wait(2000);
        delete m_readerThread;
    }
    releaseUnicodeLog();
    if (m_logThread) {
        m_logThread->wait(2000);
        delete m_logThread;
    }
    delete m_exitNotifier;
    if (m_processHandle) {
        CloseHandle(m_processHandle);
    }
    if (m_queryHandle) {
        CloseHandle(m_queryHandle);
    }
#endif
}

void RobocopyRunner::start(const QStringList &arguments, const QString &accountName)
{
#ifdef Q_OS_WIN
    const QStringList robocopyArguments = withUnicodeLog(arguments);
#else
    const QStringList &robocopyArguments = arguments;
#endif
    if (!accountName.isEmpty()) {
        startAsAccount(robocopyArguments, accountName);
        return;
    }

    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_process, &QProcess::readyReadStandardOutput, this, [this]() {
        const QByteArray bytes = m_process->readAllStandardOutput();
        m_pendingOutput += bytes;
        forwardOutput(takeOutputLines(m_pendingOutput, false), bytes.size());
    });
#ifdef Q_OS_WIN
    connect(m_process, &QProcess::started, this, [this]() {
        m_queryHandle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(m_process->processId()));
    });
#endif
    connect(m_process, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus exitStatus) {
        forwardOutput(takeOutputLines(m_pendingOutput, true), 0);
        processExited(exitCode, exitStatus == QProcess::CrashExit ? QStringLiteral("robocopy was terminated.") : QString());
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            processExited(-1, QStringLiteral("Could not start robocopy: %1").arg(m_process->errorString()));
        }
    });
    m_process->start(QStringLiteral("robocopy"), robocopyArguments);
}

void RobocopyRunner::kill()
{
    m_killed = true;
    if (m_process) {
        m_process->kill();
    }
#ifdef Q_OS_WIN
    if (m_processHandle) {
        TerminateProcess(m_processHandle, 1);
    }
#endif
}

qint64 RobocopyRunner::writtenBytes() const
{
#ifdef Q_OS_WIN
    const HANDLE handle = m_processHandle ? m_processHandle : m_queryHandle;
    IO_COUNTERS counters {};
    if (handle && GetProcessIoCounters(handle, &counters)) {
        return std::max<qint64>(0, static_cast<qint64>(counters.WriteTransferCount) - m_outputBytes);
    }
#endif
    return -1;
}

void RobocopyRunner::forwardOutput(const QString &text, qint64 bytes)
{
    m_outputBytes += bytes;
    if (!text.isEmpty()) {
        Q_EMIT output(text);
    }
}

#ifdef Q_OS_WIN
QStringList RobocopyRunner::withUnicodeLog(const QStringList &arguments)
{
    // Robocopy writes its log in UTF-16 with /UNILOG, so every file name survives. The log
    // goes to a named pipe of this process, read while robocopy runs. Only the current user
    // can write to the pipe: robocopy started with a stored account keeps that local identity.
    if (writesOwnLog(arguments)) {
        return arguments;
    }
    static QAtomicInteger<quint32> counter;
    const QString name = QStringLiteral("\\\\.\\pipe\\C-Opy-robocopy-%1-%2-%3")
                             .arg(QCoreApplication::applicationPid())
                             .arg(counter.fetchAndAddRelaxed(1))
                             .arg(QUuid::createUuid().toString(QUuid::Id128));
    const std::wstring wideName = name.toStdWString();
    const HANDLE pipe = CreateNamedPipeW(wideName.c_str(),
        PIPE_ACCESS_INBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, 0, 64 * 1024, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        // Robocopy still runs; only names outside the OEM code page are shown as "?".
        return arguments;
    }

    m_logPipeName = name;
    m_logDone = false;
    m_logThread = QThread::create([this, pipe]() {
        if (ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
            // Stateful, so a character split between two reads is kept whole; drops the BOM.
            QStringDecoder decoder(QStringDecoder::Utf16LE);
            QString pending;
            char buffer[8192];
            DWORD bytesRead = 0;
            const auto forward = [this](const QString &text, DWORD bytes) {
                QMetaObject::invokeMethod(this, [this, text, bytes]() {
                    forwardOutput(text, bytes);
                }, Qt::QueuedConnection);
            };
            while (ReadFile(pipe, buffer, sizeof(buffer), &bytesRead, nullptr) && bytesRead > 0) {
                pending += decoder.decode(QByteArrayView(buffer, static_cast<qsizetype>(bytesRead)));
                forward(takeLines(pending, false), bytesRead);
            }
            forward(takeLines(pending, true), 0);
        }
        CloseHandle(pipe);
    });
    connect(m_logThread, &QThread::finished, this, [this]() {
        m_logDone = true;
        maybeFinish();
    });
    m_logThread->start();
    return QStringList(arguments) << QStringLiteral("/UNILOG:") + name;
}

void RobocopyRunner::releaseUnicodeLog()
{
    // A robocopy that ended before it opened its log (an invalid option, or one that never
    // started) leaves the reader waiting for it: connecting and leaving ends that wait. When
    // robocopy did open the log, the pipe is busy and the reader ends with robocopy's output.
    if (m_logPipeName.isEmpty() || m_logDone) {
        return;
    }
    const std::wstring wideName = m_logPipeName.toStdWString();
    const HANDLE client = CreateFileW(wideName.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (client != INVALID_HANDLE_VALUE) {
        CloseHandle(client);
    }
}
#endif

void RobocopyRunner::startAsAccount(const QStringList &arguments, const QString &accountName)
{
#ifdef Q_OS_WIN
    QString userName;
    std::wstring password;
    QString error;
    if (!COpyCredentials::read(accountName, &userName, &password, &error)) {
        failLater(QStringLiteral("Could not use account '%1': %2").arg(accountName, error));
        return;
    }

    // "DOMAIN\user" or "MACHINE\user"; a UPN ("user@domain") is passed without a domain.
    QString domain;
    QString user = userName;
    const int separator = userName.indexOf(QLatin1Char('\\'));
    if (separator >= 0) {
        domain = userName.left(separator);
        user = userName.mid(separator + 1);
    }
    const std::wstring wideUser = user.toStdWString();
    const std::wstring wideDomain = domain.toStdWString();

    SECURITY_ATTRIBUTES security { sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &security, 0)) {
        SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
        failLater(QStringLiteral("Could not create output pipe: %1").arg(qt_error_string(static_cast<int>(GetLastError()))));
        return;
    }
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW startup {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = writePipe;
    startup.hStdError = writePipe;

    const QString program = robocopyExecutable();
    QStringList commandParts { quoteArgument(program) };
    for (const QString &argument : arguments) {
        commandParts << quoteArgument(argument);
    }
    std::wstring commandLine = commandParts.join(QLatin1Char(' ')).toStdWString();
    const std::wstring applicationName = program.toStdWString();

    PROCESS_INFORMATION processInfo {};
    // LOGON_NETCREDENTIALS_ONLY: robocopy keeps the local identity of the current user and
    // presents the stored account only when it connects to network shares.
    const BOOL ok = CreateProcessWithLogonW(wideUser.c_str(),
        domain.isEmpty() ? nullptr : wideDomain.c_str(),
        password.c_str(),
        LOGON_NETCREDENTIALS_ONLY,
        applicationName.c_str(),
        commandLine.data(),
        CREATE_NEW_CONSOLE | CREATE_UNICODE_ENVIRONMENT,
        nullptr,
        nullptr,
        &startup,
        &processInfo);
    const DWORD lastError = GetLastError();
    SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
    CloseHandle(writePipe);

    if (!ok) {
        CloseHandle(readPipe);
        failLater(QStringLiteral("Could not start robocopy as '%1': %2").arg(userName, qt_error_string(static_cast<int>(lastError))));
        return;
    }
    CloseHandle(processInfo.hThread);
    m_processHandle = processInfo.hProcess;

    m_readerDone = false;
    m_readerThread = QThread::create([this, readPipe]() {
        char buffer[4096];
        DWORD bytesRead = 0;
        QByteArray pending;
        const auto forward = [this](const QString &text, DWORD bytes) {
            QMetaObject::invokeMethod(this, [this, text, bytes]() {
                forwardOutput(text, bytes);
            }, Qt::QueuedConnection);
        };
        while (ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr) && bytesRead > 0) {
            pending.append(buffer, static_cast<qsizetype>(bytesRead));
            forward(takeOutputLines(pending, false), bytesRead);
        }
        forward(takeOutputLines(pending, true), 0);
        CloseHandle(readPipe);
    });
    connect(m_readerThread, &QThread::finished, this, [this]() {
        m_readerDone = true;
        maybeFinish();
    });
    m_readerThread->start();

    m_exitNotifier = new QWinEventNotifier(m_processHandle, this);
    connect(m_exitNotifier, &QWinEventNotifier::activated, this, [this]() {
        m_exitNotifier->setEnabled(false);
        DWORD exitCode = 1;
        GetExitCodeProcess(m_processHandle, &exitCode);
        processExited(static_cast<int>(exitCode), m_killed ? QStringLiteral("robocopy was terminated.") : QString());
    });
#else
    Q_UNUSED(arguments)
    failLater(QStringLiteral("Account '%1' cannot be used: stored accounts require Windows.").arg(accountName));
#endif
}

void RobocopyRunner::processExited(int exitCode, const QString &failure)
{
    if (m_processExited) {
        return;
    }
    m_processExited = true;
    m_exitCode = exitCode;
    m_exitFailure = failure;
#ifdef Q_OS_WIN
    releaseUnicodeLog();
#endif
    maybeFinish();
}

void RobocopyRunner::maybeFinish()
{
    // Wait for the exit and the last output, so the summary is never cut off.
    if (m_processExited && m_readerDone && m_logDone) {
        finishOnce(m_exitCode, m_exitFailure);
    }
}

void RobocopyRunner::failLater(const QString &failure)
{
    // Queued so that callers never see finished() from inside start().
    QMetaObject::invokeMethod(this, [this, failure]() {
        processExited(-1, failure);
    }, Qt::QueuedConnection);
}

void RobocopyRunner::finishOnce(int exitCode, const QString &failure)
{
    if (m_finished) {
        return;
    }
    m_finished = true;
    Q_EMIT finished(exitCode, failure);
}
