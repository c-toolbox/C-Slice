/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef COPYCONTROLLER_H
#define COPYCONTROLLER_H

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantList>

#include "copylistmodel.h"
#include "copytargets.h"
#include "robocopyrunner.h"

#include <atomic>
#include <memory>

// Loads C-Slice copy manifests (*.c-opy.json), maps every output identifier to one or more
// destination folders (optionally from a saved or library cluster) and copies the files with
// robocopy. Like C-Troll clusters and nodes, library clusters (one JSON file each in the cluster
// folder) refer to machines by node name, and every machine keeps the node files (name and IP
// address, one JSON file each in the node folder) that match its network; {ip} and {node} in a
// destination resolve to the node assigned to the output when copying starts.
//
// Manifest outputs without their own destinations use the cluster's manifest destinations,
// else the default rule's. A cluster's nodes are the node names it assigns to outputs. Plain files
// and folders (no manifest) are copied to the default rule's destinations on every node of the
// cluster. When this computer is one of the cluster's nodes, it is skipped. Folders are always
// mirrored (/MIR), so only changed files are copied and removed files are removed.
//
// Reverse: an opened file or folder is instead copied (a folder mirrored) from the same path on
// one node of the cluster (reverseNode) to this computer. Manifests are only copied to nodes.
//
// Before copying, checkTargets() checks that every node can be reached and what is already at
// each planned destination (and, for opened files and folders, the source on this computer);
// deleteTargets() deletes what was found, on the nodes and on this computer at the same time.
class COpyController : public QObject {
    Q_OBJECT
    // The entries of manifests(), plannedCopies(), targets() and tasks(), for the lists in the
    // window. manifestsChanged(), plannedCopiesChanged(), targetsChanged() and tasksChanged() are
    // sent with the updates of these rows, once for many changes that follow each other.
    Q_PROPERTY(COpyListModel *manifestRows READ manifestRows CONSTANT)
    Q_PROPERTY(COpyListModel *plannedCopyRows READ plannedCopyRows CONSTANT)
    Q_PROPERTY(COpyListModel *targetRows READ targetRows CONSTANT)
    Q_PROPERTY(COpyListModel *taskRows READ taskRows CONSTANT)
    Q_PROPERTY(int readyManifestCount READ readyManifestCount NOTIFY manifestsChanged)
    // The plannedCopyRows that Start copy would make.
    Q_PROPERTY(int readyCopyCount READ readyCopyCount NOTIFY plannedCopiesChanged)
    Q_PROPERTY(QVariantList destinations READ destinations NOTIFY destinationsChanged)
    Q_PROPERTY(QStringList presetNames READ presetNames NOTIFY presetsChanged)
    Q_PROPERTY(QVariantList presets READ presets NOTIFY presetsChanged)
    Q_PROPERTY(QString currentPreset READ currentPreset NOTIFY currentPresetChanged)
    Q_PROPERTY(bool presetModified READ presetModified NOTIFY presetModifiedChanged)
    Q_PROPERTY(bool currentPresetIsLibrary READ currentPresetIsLibrary NOTIFY currentPresetChanged)
    Q_PROPERTY(QString presetFolder READ presetFolder WRITE setPresetFolder NOTIFY libraryFoldersChanged)
    Q_PROPERTY(QString nodeFolder READ nodeFolder WRITE setNodeFolder NOTIFY libraryFoldersChanged)
    Q_PROPERTY(QString defaultPresetFolder READ defaultPresetFolder CONSTANT)
    Q_PROPERTY(QString defaultNodeFolder READ defaultNodeFolder CONSTANT)
    Q_PROPERTY(QVariantList nodes READ nodes NOTIFY nodesChanged)
    Q_PROPERTY(QStringList nodeNames READ nodeNames NOTIFY nodesChanged)
    Q_PROPERTY(QStringList clusterNodes READ clusterNodes NOTIFY destinationsChanged)
    Q_PROPERTY(QString localNode READ localNode NOTIFY localNodeChanged)
    Q_PROPERTY(QString detectedLocalNode READ detectedLocalNode NOTIFY localNodeChanged)
    Q_PROPERTY(QString localNodeSetting READ localNodeSetting WRITE setLocalNodeSetting NOTIFY localNodeChanged)
    Q_PROPERTY(bool skipLocalNode READ skipLocalNode WRITE setSkipLocalNode NOTIFY localNodeChanged)
    Q_PROPERTY(bool skipHiddenFiles READ skipHiddenFiles WRITE setSkipHiddenFiles NOTIFY skipHiddenFilesChanged)
    Q_PROPERTY(bool skipSourceControl READ skipSourceControl WRITE setSkipSourceControl NOTIFY skipSourceControlChanged)
    Q_PROPERTY(QStringList sourceControlFolders READ sourceControlFolders CONSTANT)
    Q_PROPERTY(QStringList sourceControlFiles READ sourceControlFiles CONSTANT)
    Q_PROPERTY(QString hostName READ hostName CONSTANT)
    Q_PROPERTY(QString startupCluster READ startupCluster WRITE setStartupCluster NOTIFY startupOptionsChanged)
    Q_PROPERTY(QVariantList robocopyProfiles READ robocopyProfiles NOTIFY robocopyProfilesChanged)
    Q_PROPERTY(QStringList robocopyProfileNames READ robocopyProfileNames NOTIFY robocopyProfilesChanged)
    Q_PROPERTY(QVariantList defaultRobocopyProfiles READ defaultRobocopyProfiles CONSTANT)
    Q_PROPERTY(QString fileRobocopyProfile READ fileRobocopyProfile WRITE setFileRobocopyProfile NOTIFY robocopyProfilesChanged)
    Q_PROPERTY(QString folderRobocopyProfile READ folderRobocopyProfile WRITE setFolderRobocopyProfile NOTIFY robocopyProfilesChanged)
    Q_PROPERTY(QString robocopyProfilesFilePath READ robocopyProfilesFilePath CONSTANT)
    Q_PROPERTY(int maxParallel READ maxParallel WRITE setMaxParallel NOTIFY maxParallelChanged)
    Q_PROPERTY(bool autoStart READ autoStart WRITE setAutoStart NOTIFY autoStartChanged)
    // "file", "folder" or "manifest": what the user chose to copy (step 1), or the kind of the
    // source added last. Empty until something is chosen.
    Q_PROPERTY(QString sourceMode READ sourceMode WRITE setSourceMode NOTIFY sourceModeChanged)
    // Files and folders go to the same path on every node, through the cluster's drive shares
    // (e.g. D: -> \{ip}\d$), or else to the default rule's destinations.
    Q_PROPERTY(bool samePath READ samePath WRITE setSamePath NOTIFY samePathChanged)
    // Files and folders are copied from reverseNode to this computer instead of from this
    // computer to every node. Not saved: C-Opy always starts copying to the nodes.
    Q_PROPERTY(bool reverse READ reverse WRITE setReverse NOTIFY reverseChanged)
    // The node a reverse copy comes from: the chosen node while it is in the cluster, else the
    // first node of the cluster that is not this computer. Empty when there is none.
    Q_PROPERTY(QString reverseNode READ reverseNode WRITE setReverseNode NOTIFY reverseNodeChanged)
    // Each entry: { drive: "D:", share: "\{ip}\d$" }, for the current cluster.
    Q_PROPERTY(QVariantList driveShares READ driveShares NOTIFY destinationsChanged)
    // Drives of the ready files and folders that the current cluster has no share for.
    Q_PROPERTY(QStringList unsharedDrives READ unsharedDrives NOTIFY plannedCopiesChanged)
    Q_PROPERTY(int failedTaskCount READ failedTaskCount NOTIFY tasksChanged)
    Q_PROPERTY(int finishedTaskCount READ finishedTaskCount NOTIFY tasksChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    // Time of the current copy run, or of the last one when no copy runs.
    Q_PROPERTY(double elapsedSeconds READ elapsedSeconds NOTIFY copyStatsChanged)
    // Estimated time left of all running and pending tasks; -1 while unknown, and always when
    // a task copies with /MT.
    Q_PROPERTY(double remainingSeconds READ remainingSeconds NOTIFY copyStatsChanged)
    // Recent throughput of all tasks together, in bytes per second; -1 while unknown.
    Q_PROPERTY(double copyRate READ copyRate NOTIFY copyStatsChanged)
    Q_PROPERTY(qint64 copiedBytes READ copiedBytes NOTIFY copyStatsChanged)
    // The last lines of the log; the notification follows a moment after the lines.
    Q_PROPERTY(QString logText READ logText NOTIFY logTextChanged)
    // Destinations and sources that the last check found.
    Q_PROPERTY(int presentTargetCount READ presentTargetCount NOTIFY targetsChanged)
    // Per node of the checked destinations: { node, address, state: "checking", "reachable"
    // or "unreachable", message }.
    Q_PROPERTY(QVariantList checkedNodes READ checkedNodes NOTIFY targetsChanged)
    // A check or a delete is still running.
    Q_PROPERTY(bool targetsBusy READ targetsBusy NOTIFY targetsChanged)
    Q_PROPERTY(bool deletingTargets READ deletingTargets NOTIFY targetsChanged)
    // Some planned destinations or sources were not checked (the plan changed since).
    Q_PROPERTY(bool targetsStale READ targetsStale NOTIFY targetsChanged)
    Q_PROPERTY(QString settingsFilePath READ settingsFilePath CONSTANT)
    Q_PROPERTY(QUrl manifestDialogFolder READ manifestDialogFolder NOTIFY dialogFoldersChanged)
    Q_PROPERTY(QUrl sourceDialogFolder READ sourceDialogFolder NOTIFY dialogFoldersChanged)
    Q_PROPERTY(QUrl presetDialogFolder READ presetDialogFolder NOTIFY dialogFoldersChanged)
    Q_PROPERTY(QUrl destinationDialogFolder READ destinationDialogFolder NOTIFY dialogFoldersChanged)
    Q_PROPERTY(QVariantList storedAccounts READ storedAccounts NOTIFY storedAccountsChanged)
    Q_PROPERTY(QStringList storedAccountNames READ storedAccountNames NOTIFY storedAccountsChanged)
    Q_PROPERTY(bool accountsSupported READ accountsSupported CONSTANT)
    Q_PROPERTY(QString defaultAccount READ defaultAccount WRITE setDefaultAccount NOTIFY accountSettingsChanged)
    // Cluster name -> account name, for the clusters that have their own account on this computer.
    Q_PROPERTY(QVariantMap clusterAccounts READ clusterAccounts NOTIFY accountSettingsChanged)
    // Most recent first. Each: { name, time (ISO 8601), timeText, cluster, samePath, sources:
    // [{ kind: "file", "folder" or "manifest", path }] }. Every Start copy that queues tasks adds
    // its sources (or moves an equal entry to the top). Kept in recent-copies.json.
    // Reverse copies also have reverse: true and node (the node they came from).
    Q_PROPERTY(QVariantList recentCopies READ recentCopies NOTIFY recentCopiesChanged)

public:
    explicit COpyController(QObject *parent = nullptr);
    ~COpyController() override;

    COpyListModel *manifestRows();
    COpyListModel *plannedCopyRows();
    COpyListModel *targetRows();
    COpyListModel *taskRows();

    QVariantList manifests() const;
    int readyManifestCount() const;
    QVariantList destinations() const;
    QStringList presetNames() const;
    QVariantList presets() const;
    QString currentPreset() const;
    bool presetModified() const;
    bool currentPresetIsLibrary() const;

    // Folders with the library clusters and nodes; empty settings use the default folders.
    QString presetFolder() const;
    void setPresetFolder(const QString &folder);
    QString nodeFolder() const;
    void setNodeFolder(const QString &folder);
    QString defaultPresetFolder() const;
    QString defaultNodeFolder() const;

    QVariantList nodes() const;
    QStringList nodeNames() const;

    // Distinct node names the current mapping assigns to outputs, in a stable order.
    QStringList clusterNodes() const;

    // The node that is this computer: the LocalNode setting, or else the node whose name is the
    // host name or whose address belongs to this computer. Empty when none matches.
    QString localNode() const;
    QString detectedLocalNode() const;
    QString localNodeSetting() const;
    void setLocalNodeSetting(const QString &name);
    bool skipLocalNode() const;
    void setSkipLocalNode(bool skip);
    bool skipHiddenFiles() const;
    void setSkipHiddenFiles(bool skip);
    // Version control and IDE folders and files left out of folder copies (robocopy /XD, /XF).
    bool skipSourceControl() const;
    void setSkipSourceControl(bool skip);
    static QStringList sourceControlFolders();
    static QStringList sourceControlFiles();
    QString hostName() const;

    // Empty: keep the last used cluster on startup.
    QString startupCluster() const;
    void setStartupCluster(const QString &name);

    // Each profile: { name, arguments, description }. Stored in robocopyProfilesFilePath().
    QVariantList robocopyProfiles() const;
    QStringList robocopyProfileNames() const;
    QVariantList defaultRobocopyProfiles() const;
    // Profile for single files (opened files, movie outputs) and for folders (opened folders,
    // image sequence outputs). Unknown names fall back to the first profile.
    QString fileRobocopyProfile() const;
    void setFileRobocopyProfile(const QString &name);
    QString folderRobocopyProfile() const;
    void setFolderRobocopyProfile(const QString &name);
    QString robocopyProfilesFilePath() const;

    QString sourceMode() const;
    void setSourceMode(const QString &mode);

    // What Start copy would queue for the ready sources: one entry per source, node and
    // destination, with "skipped" set to the reason when it would not be copied. "key" names
    // the entry for setPlannedCopyEnabled(); "disabled" is set when the user turned it off.
    QVariantList plannedCopies() const;
    int readyCopyCount() const;

    bool samePath() const;
    void setSamePath(bool samePath);
    bool reverse() const;
    void setReverse(bool reverse);
    QString reverseNode() const;
    void setReverseNode(const QString &name);
    QVariantList driveShares() const;
    QStringList unsharedDrives() const;

    int maxParallel() const;
    void setMaxParallel(int maxParallel);

    bool autoStart() const;
    void setAutoStart(bool autoStart);

    // One entry per copy. The source is listed in the background while a copy runs: until that is
    // done, "progress" is -1 and "totalFiles" and "totalBytes" are 0. A copy can end before it.
    QVariantList tasks() const;
    int failedTaskCount() const;
    int finishedTaskCount() const;
    bool running() const;
    double elapsedSeconds() const;
    double remainingSeconds() const;
    double copyRate() const;
    qint64 copiedBytes() const;
    QString logText() const;
    QString settingsFilePath() const;

    // What checkTargets() found: one entry per opened file or folder on this computer
    // ("source" set) and per planned destination.
    // Each: { id, source, jobName, identifier, node, path, wholeFolder, accountName, state,
    // fileCount, folderCount, totalBytes, message }. state is "checking", "deleting",
    // "unreachable", "missing" or "present".
    Q_INVOKABLE QVariantList targets() const;
    int presentTargetCount() const;
    QVariantList checkedNodes() const;
    bool targetsBusy() const;
    bool deletingTargets() const;
    bool targetsStale() const;

    // Folders the file dialogs open in; the last chosen folder is remembered in the settings.
    QUrl manifestDialogFolder() const;
    QUrl sourceDialogFolder() const;
    QUrl presetDialogFolder() const;
    QUrl destinationDialogFolder() const;

    QVariantList storedAccounts() const;
    QStringList storedAccountNames() const;
    bool accountsSupported() const;

    // Accounts kept by this computer, not by clusters. An output copies with its own account,
    // else the cluster's default rule account, else this computer's account for the current
    // cluster, else the default account, else as the current Windows user.
    QString defaultAccount() const;
    void setDefaultAccount(const QString &accountName);
    QVariantMap clusterAccounts() const;
    // Empty accountName: the cluster uses the default account.
    Q_INVOKABLE void setClusterAccount(const QString &clusterName, const QString &accountName);

    // Adds to the sources already open; a source that is already open is kept as it is.
    // Refused while deleting. An empty mode detects manifests and clusters; "file" and "manifest" match the dialogs.
    Q_INVOKABLE bool openPaths(const QStringList &paths, const QString &mode = QString());
    Q_INVOKABLE bool openPath(const QString &pathOrUrl);
    // Removes every source that is not copying, with its finished or pending tasks, and
    // clears the checks. Refused while deleting.
    Q_INVOKABLE void clearSources();
    // Low-level additions used to assemble a selection without replacing its other sources.
    Q_INVOKABLE bool loadManifest(const QString &pathOrUrl);
    // Adds a file or folder that is copied to every node of the cluster. In reverse, the path on
    // this computer that receives the copy: it need not exist yet when the reverse node has it,
    // and a path on a node's drive share (\\<ip>\d$\Show) stands for the same path here (D:\Show)
    // and makes that node the reverse node.
    Q_INVOKABLE bool addSource(const QString &pathOrUrl);
    // id: of an entry in manifests().
    Q_INVOKABLE void removeManifest(int id);
    // Turns a planned copy (by its "key" in plannedCopies) off or on again; a disabled copy is
    // skipped by Start copy. Kept until the source is removed, not saved.
    Q_INVOKABLE void setPlannedCopyEnabled(const QString &key, bool enabled);

    // Replaces all robocopy profiles (from the settings dialog) and writes the profile file.
    Q_INVOKABLE void setRobocopyProfiles(const QVariantList &profiles);

    Q_INVOKABLE void addDestination(const QString &identifier, const QString &path = QString());
    Q_INVOKABLE void setDestination(const QString &identifier, int index, const QString &path);
    Q_INVOKABLE void removeDestination(const QString &identifier, int index);
    // Empty accountName: the output uses the default rule's account (or the current user).
    Q_INVOKABLE void setOutputAccount(const QString &identifier, const QString &accountName);
    // Empty nodeName: the output uses the default rule's node (or none).
    Q_INVOKABLE void setOutputNode(const QString &identifier, const QString &nodeName);
    // drive: "D", "D:" or "D:\". An empty share removes the drive from the current cluster.
    Q_INVOKABLE void setDriveShare(const QString &drive, const QString &share);

    // Node files are rewritten in place, so they keep keys C-Opy does not use (e.g. C-Troll's port).
    Q_INVOKABLE bool setNodeAddress(const QString &name, const QString &ipAddress);
    Q_INVOKABLE bool addNode(const QString &name, const QString &ipAddress, const QString &description = QString());
    Q_INVOKABLE void reloadLibrary();
    Q_INVOKABLE void openPresetFolder() const;
    Q_INVOKABLE void openNodeFolder() const;

    Q_INVOKABLE bool storeAccount(const QString &name, const QString &userName, const QString &password);
    Q_INVOKABLE void removeAccount(const QString &name);
    Q_INVOKABLE void refreshAccounts();

    Q_INVOKABLE void applyPreset(const QString &name);
    Q_INVOKABLE void savePreset(const QString &name);
    Q_INVOKABLE void deletePreset(const QString &name);
    Q_INVOKABLE bool importPresets(const QString &pathOrUrl);

    Q_INVOKABLE void startCopy();
    Q_INVOKABLE void stopCopy();
    Q_INVOKABLE void retryFailed();
    Q_INVOKABLE void clearFinished();

    // Checks the nodes and the planned destinations of the ready sources, in the background.
    Q_INVOKABLE void checkTargets();
    // Deletes checked targets (by "id" in targets) that are present, then checks them again.
    // A deleted source is removed from the sources. Refused while copying.
    Q_INVOKABLE void deleteTargets(const QVariantList &ids);

    QVariantList recentCopies() const;
    // Replaces the sources that are not copying with the recent copy's sources and applies its
    // cluster. Refused while copying or deleting.
    Q_INVOKABLE bool loadRecentCopy(int index);
    // Loads the recent copy, then starts copying.
    Q_INVOKABLE void runRecentCopy(int index);
    Q_INVOKABLE void removeRecentCopy(int index);
    Q_INVOKABLE void clearRecentCopies();

    Q_INVOKABLE void clearLog();
    // "1:05" or "1:02:03"; for elapsed and remaining copy times.
    Q_INVOKABLE QString formatDuration(double seconds) const;
    Q_INVOKABLE QString formatDataSize(qint64 bytes) const;
    Q_INVOKABLE void openSettingsFolder() const;
    Q_INVOKABLE QUrl presetExamplesFolder() const;
    Q_INVOKABLE QString urlToLocalPath(const QUrl &url) const;
    // Each takes the chosen file or folder and stores the folder it is in (or is).
    Q_INVOKABLE void rememberManifestDialogFolder(const QUrl &url);
    Q_INVOKABLE void rememberSourceDialogFolder(const QUrl &url, bool isFile);
    Q_INVOKABLE void rememberPresetDialogFolder(const QUrl &url);
    Q_INVOKABLE void rememberDestinationDialogFolder(const QUrl &url);

Q_SIGNALS:
    void manifestsChanged();
    void destinationsChanged();
    void presetsChanged();
    void currentPresetChanged();
    void presetModifiedChanged();
    void robocopyProfilesChanged();
    void localNodeChanged();
    void skipHiddenFilesChanged();
    void skipSourceControlChanged();
    void startupOptionsChanged();
    void sourceModeChanged();
    void plannedCopiesChanged();
    void samePathChanged();
    void reverseChanged();
    void reverseNodeChanged();
    void maxParallelChanged();
    void autoStartChanged();
    void tasksChanged();
    void runningChanged();
    void copyStatsChanged();
    void logTextChanged();
    void storedAccountsChanged();
    void accountSettingsChanged();
    void dialogFoldersChanged();
    void libraryFoldersChanged();
    void nodesChanged();
    void targetsChanged();
    void recentCopiesChanged();

private:
    using DestinationMap = QMap<QString, QStringList>;
    // Output identifier ("*" for the default rule) -> name of a stored account.
    using AccountMap = QMap<QString, QString>;
    // Output identifier ("*" for the default rule) -> node name.
    using NodeMap = QMap<QString, QString>;
    // Drive ("D:") -> share template on every node, e.g. "\{ip}\d$".
    using DriveShareMap = QMap<QString, QString>;

    struct ManifestOutput {
        QString identifier;
        QString sourceDirectory;
        QString filePattern;
    };

    // Manifest: outputs mapped by identifier. File and Folder: copied to every cluster node.
    enum class SourceKind { Manifest, File, Folder };

    struct Manifest {
        int id = 0;
        SourceKind kind = SourceKind::Manifest;
        QString path;
        // comparisonPath() of path, to recognize a source that is opened again.
        QString comparisonPath;
        QString jobName;
        QString generator;
        QString created;
        QString outputRoot;
        QList<ManifestOutput> outputs;
        bool queued = false;
    };

    struct Preset {
        QString name;
        QString description;
        DestinationMap destinations;
        AccountMap accounts;
        NodeMap nodes;
        DriveShareMap driveShares;
        // Set for library clusters: the JSON file in the cluster folder. Library clusters are
        // read-only in C-Opy and not written to the settings file.
        QString filePath;
    };

    struct Node {
        QString name;
        QString ipAddress;
        QString description;
        QString filePath;
    };

    struct PlannedCopy {
        int manifestId = 0;
        // Identifies the copy for setPlannedCopyEnabled().
        QString key;
        QString jobName;
        QString identifier;
        QString node;
        QString source;
        QString destination;
        QString filePattern;
        QString accountName;
        QString profileName;
        bool mirror = true;
        // Not empty: why this copy is not made. local: the node is this computer.
        QString skipped;
        bool local = false;
        bool disabled = false;
        // From the node (source) to this computer (destination).
        bool reverse = false;
    };

    struct RobocopyProfile {
        QString name;
        QString arguments;
        QString description;
    };

    enum class TaskStatus { Pending, Running, Done, Failed, Stopped };

    // A planned destination or an opened source, as found by checkTargets().
    struct CheckedTarget {
        int id = 0;
        int manifestId = 0;
        // The opened file or folder on this computer.
        bool source = false;
        // Checked for a reverse copy: the opened file or folder is the destination, and the
        // targets on the node are the sources.
        bool reverse = false;
        QString jobName;
        QString identifier;
        QString node;
        COpyTargets::Target target;
        // Empty when idle, else "checking" or "deleting".
        QString action;
        bool checked = false;
        COpyTargets::Inspection inspection;
        QString message;
    };

    // A listing of a source on a worker thread, for the progress and the time left of the tasks
    // that copy it. Robocopy does not wait for it.
    struct SourceListing {
        int id = 0;
        COpyTargets::SourceQuery query;
        // Set when no task needs the listing any more.
        std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
        // Null until the listing is finished.
        QSharedPointer<const COpyTargets::SourceFiles> files;
    };

    // (milliseconds since start, bytes copied), one per second over the last rate window.
    using RateSamples = QList<QPair<qint64, qint64>>;

    struct CopyTask {
        int id = 0;
        int manifestId = 0;
        QString jobName;
        QString identifier;
        QString source;
        QString destination;
        QString filePattern;
        QString accountName;
        // False for a single file: robocopy still skips it when unchanged, but nothing is purged.
        bool mirror = true;
        bool skipHidden = false;
        // Only for folders (mirror); an opened single file is always copied.
        bool skipSourceControl = false;
        // The source is on a node, so it is listed with the task's account.
        bool remoteSource = false;
        QString profileName;
        QString profileArguments;
        TaskStatus status = TaskStatus::Pending;
        int exitCode = -1;
        int totalFiles = 0;
        int filesStarted = 0;
        QSet<QString> startedFiles;
        double fileProgress = 0.0;
        // Null until the source is listed. Released when the task ends; the totals stay.
        QSharedPointer<const COpyTargets::SourceFiles> sourceFiles;
        qint64 totalBytes = 0;
        // Bytes of the files robocopy listed to copy. With /MT it lists files when it queues
        // them, ahead of the copy.
        qint64 listedBytes = 0;
        // Bytes written so far, sampled from robocopy's I/O counters; -1 when unknown.
        qint64 writtenBytes = -1;
        // Without I/O counters: the listed files that are finished and the current one.
        qint64 doneBytes = 0;
        QString currentFile;
        qint64 currentFileBytes = 0;
        // Source bytes robocopy has passed, listed or skipped, including the last listed file.
        qint64 passedBytes = 0;
        // /MT in the profile: the speed is measured, but no time left is estimated.
        bool multithreaded = false;
        // Share of the recently passed bytes that robocopy listed rather than skipped as
        // unchanged; the bytes not passed yet are expected to behave alike.
        double changedShare = 1.0;
        qint64 sharePassedBytes = 0;
        qint64 shareListedBytes = 0;
        int run = 0;
        QElapsedTimer clock;
        qint64 elapsedMs = 0;
        RateSamples rateSamples;
        QString message;
        RobocopyErrors errors;
        QString outputBuffer;
        RobocopyRunner *process = nullptr;
    };

    static QList<Preset> presetsFromJson(const QJsonObject &root);
    static QList<RobocopyProfile> builtInRobocopyProfiles();

    void loadSettings();
    void saveSettings() const;
    void loadLibraryPresets();
    void loadNodes();
    void loadRobocopyProfiles();
    bool saveRobocopyProfiles();
    void applyStartupOptions();
    void updateLocalNode();
    const RobocopyProfile *findRobocopyProfile(const QString &name) const;
    // The configured profile, or the first one when it no longer exists.
    const RobocopyProfile &robocopyProfileFor(bool singleFile) const;
    bool isLocalNode(const QString &name) const;
    QString accountForNode(const QString &nodeName) const;
    // The account the settings give the current cluster: its own, else the default account.
    QString settingsAccount() const;
    // The default rule's account, else settingsAccount().
    QString defaultRuleAccount() const;
    static QStringList presetClusterNodes(const NodeMap &nodes);
    QList<PlannedCopy> planCopies() const;
    // Where an opened file or folder (output) is on the node: below the share of its drive
    // (samePath), else at target, a default rule destination. For a file, the folder it is in.
    // Empty, with *error set, when a token cannot be resolved.
    QString nodePath(const ManifestOutput &output, const QString &jobName, const QString &node, const QString &target,
        bool usesSamePath, QString *error) const;
    // The folder a reverse copy of output reads on the node: nodePath() through the drive share
    // or the first default rule destination. Empty, with *error set, when there is none.
    QString reverseSourceFolder(const ManifestOutput &output, const QString &jobName, const QString &node, QString *error) const;
    // A path below the drive share of a cluster node that is not this computer, as the same path
    // on this computer (\\10.0.0.5\d$\Show -> D:/Show); *node is that node. Empty when the path
    // is on no share.
    QString localPathFromNodeShare(const QString &path, QString *node) const;
    // The host of a \\host\share path is the name or address of a node of the cluster.
    bool isOnClusterNode(const QString &path) const;
    // Applies the current library cluster's file again when it changed and the working mapping
    // was not edited since the cluster was applied.
    void syncCurrentLibraryPreset();
    void seedNodeFolder() const;
    void destinationsEdited();
    int presetIndex(const QString &name) const;
    const Node *findNode(const QString &name) const;
    QString effectiveNodeName(const QString &identifier) const;
    // What the tasks of a source are doing.
    struct SourceTasks {
        // Pending or running.
        bool active = false;
        // Failed or stopped.
        bool failed = false;
        // Robocopy is running.
        bool busy = false;
    };
    // By source id; sources without tasks have no entry.
    QHash<int, SourceTasks> sourceTasks() const;
    static QString manifestStatus(const Manifest &manifest, const QHash<int, SourceTasks> &tasks);
    // Returns an empty string and sets *error when a node token cannot be resolved. nodeName
    // overrides the output's node for {ip} and {node}; usedNodes receives every node resolved.
    QString expandDestination(const QString &destination, const QString &folderName, const QString &jobName,
        const QString &identifier, const QString &nodeName, QStringList *usedNodes, QString *error) const;

    // Bytes copied so far, including partly copied files.
    static qint64 taskCopiedBytes(const CopyTask &task);
    // Source bytes robocopy has passed, without the listed bytes still to copy.
    static qint64 taskProcessedBytes(const CopyTask &task);
    // Estimated bytes the task still has to copy; -1 until the source is listed, or with /MT.
    static qint64 taskRemainingBytes(const CopyTask &task);
    static double taskRate(const CopyTask &task);
    // Bytes per second over the samples, or else the average since start; -1 while unknown.
    static double sampledRate(const RateSamples &samples, qint64 bytes, qint64 elapsedMs);
    // What pending tasks will likely copy, from the started ones.
    struct CopyEstimates {
        // Source folder and file pattern: a copy of the same source to another node is the best guess.
        QHash<QPair<QString, QString>, qint64> bySource;
        // -1 while nothing is known.
        qint64 average = -1;
    };
    CopyEstimates copyEstimates() const;
    void sampleCopyStats();
    void addCopiedBytes(CopyTask &task, qint64 before);

    CopyTask *taskById(int id);
    void pumpQueue();
    void startTask(CopyTask &task);
    static COpyTargets::SourceQuery sourceQuery(const CopyTask &task);
    static bool isListedBy(const CopyTask &task, const COpyTargets::SourceQuery &query);
    // Lists the source of a task in the background, unless that is done or running already.
    void listSource(CopyTask &task);
    void finishListing(int listingId, const QSharedPointer<const COpyTargets::SourceFiles> &files);
    static void setSourceFiles(CopyTask &task, const QSharedPointer<const COpyTargets::SourceFiles> &files);
    // Ends the listings that no pending or running task needs.
    void releaseListings();
    void handleTaskOutput(int taskId, const QString &text);
    // Advances passedBytes to a file that robocopy listed.
    static void notePassedFile(CopyTask &task, const QString &file);
    void finishTask(int taskId, int exitCode, const QString &failure = QString());
    // Marks sources without pending or running tasks as ready again.
    void releaseFinishedManifests();
    void updateRunning();
    void appendLog(const QString &text);

    static COpyTargets::Target copyTarget(const PlannedCopy &copy);
    static COpyTargets::Target sourceTarget(const Manifest &manifest);
    static QString targetPath(const COpyTargets::Target &target);
    // "this computer", the node, or "the destination" for one without a node.
    static QString targetLocation(const CheckedTarget &target);
    // Starts a check (or a delete, then a check) of the target on the worker threads.
    void runTargetJob(CheckedTarget &target, bool remove);
    void finishTargetJob(int targetId, bool removed, const COpyTargets::Inspection &inspection, const QString &error);

    struct RecentSource {
        // "file", "folder" or "manifest"
        QString kind;
        QString path;
        bool operator==(const RecentSource &other) const = default;
    };
    struct RecentCopy {
        QDateTime time;
        QString name;
        QList<RecentSource> sources;
        QString cluster;
        bool samePath = true;
        // From node to this computer.
        bool reverse = false;
        QString node;
    };
    QString recentCopiesFilePath() const;
    // Adds the sources of the given manifests, with the current cluster, as the most recent copy.
    void recordRecentCopy(const QSet<int> &manifestIds);
    void loadRecentCopies();
    void saveRecentCopies() const;
    QList<RecentCopy> m_recentCopies;

    QList<Manifest> m_manifests;
    QList<Preset> m_presets;
    QList<CopyTask> m_tasks;
    QList<Node> m_nodes;
    QList<RobocopyProfile> m_robocopyProfiles;
    DestinationMap m_destinations;
    AccountMap m_accounts;
    // Keys of the planned copies the user disabled.
    QSet<QString> m_disabledCopies;
    NodeMap m_outputNodes;
    DriveShareMap m_driveShares;
    QList<QPair<QString, QString>> m_storedAccounts; // name, user name
    // Cluster name -> account name; [ClusterAccounts] in the settings file.
    QMap<QString, QString> m_clusterAccounts;
    QString m_currentPreset;
    // mappingSignature() of the current cluster when it was last applied or saved.
    QString m_appliedSignature;
    QString m_sourceMode;
    QString m_detectedLocalNode;
    bool m_reverse = false;
    // As chosen; reverseNode() falls back when it is not in the cluster.
    QString m_reverseNode;
    int m_maxParallel = 4;
    bool m_autoStart = false;
    bool m_running = false;
    int m_nextManifestId = 0;
    int m_nextTaskId = 0;
    QStringList m_logLines;
    // Older lines that were dropped from m_logLines.
    int m_droppedLogLines = 0;
    // Showing the log lays all of it out again, so many lines (robocopy errors) share one update.
    QTimer m_logChangedTimer;
    COpyListModel m_manifestRows { QStringLiteral("id"), [this]() { return manifests(); } };
    COpyListModel m_plannedCopyRows { QStringLiteral("key"), [this]() { return plannedCopies(); } };
    COpyListModel m_targetRows { QStringLiteral("id"), [this]() { return targets(); } };
    COpyListModel m_taskRows { QStringLiteral("id"), [this]() { return tasks(); } };
    // For sources that are opened at the same time: both run once, after the last one.
    QTimer m_destinationsChangedTimer;
    QTimer m_autoStartTimer;
    // Samples the throughput once per second while copying.
    QTimer m_statsTimer;
    QElapsedTimer m_runClock;
    qint64 m_runElapsedMs = 0;
    qint64 m_runCopiedBytes = 0;
    RateSamples m_runRateSamples;
    double m_remainingSeconds = -1.0;
    double m_copyRate = -1.0;
    int m_run = 0;
    QList<CheckedTarget> m_targets;
    int m_nextTargetId = 0;
    // Set when the controller goes away, so running checks and deletes stop early.
    std::shared_ptr<std::atomic_bool> m_targetsCancelled = std::make_shared<std::atomic_bool>(false);
    // Finished and running listings of the sources of the pending and running tasks.
    QList<SourceListing> m_listings;
    int m_nextListingId = 0;
    // Checks, deletes and listings wait for the network, so they get threads of their own.
    QThreadPool m_targetPool;
};

#endif // COPYCONTROLLER_H
