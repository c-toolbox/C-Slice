# C-Opy

A small robocopy front-end that copies each C-Slice output (one per SGCT window/node) to one or more machines.

C-Slice writes `<output name>.c-opy.json` next to its outputs when a slice finishes. C-Opy opens that manifest, maps every output identifier to its destination folders (from a saved cluster or edited in place), and runs `robocopy` for each output and destination.

- Opening files, folders or manifests adds them to the sources already open; one that is already open is not added twice. **Clear all** removes every source that is not copying, with its finished copies, and clears the node checks (step 4). The selected cluster's rules are kept.
- Single instance: launching `C-Opy.exe <manifest.c-opy.json>` while C-Opy is running opens the new selection in the existing window (over `QLocalServer` "C-Opy").
- Clusters and settings: `C-Opy/copy.conf` (KConfig, generated from `src/settings/copysettings.kcfg`) in the generic config folder (`%LOCALAPPDATA%` on Windows). Clusters can be imported from JSON cluster files.
- Destination tokens: `{folder}` (output directory name), `{identifier}`, `{job}`, `{date}`. Manifest outputs without their own destinations use the cluster's `manifestDestinations`, else the `*` default rule (which files and folders use too).
- Accounts for protected shares: user name and password in Windows Credential Manager as generic credentials `C-Opy/<name>` (`copycredentials.cpp`). Robocopy is started with them as network-only credentials via `CreateProcessWithLogonW(LOGON_NETCREDENTIALS_ONLY)` (`robocopyrunner.cpp`). Clusters store only the account name. When an output and the cluster's default rule name no account, the settings decide: this computer's account for the current cluster (`[ClusterAccounts]` in `copy.conf`), else `DefaultAccount`, else the current Windows user.
- Library (like C-Troll clusters and nodes): every `*.json` in the cluster folder (default `data/copy/clusters` next to the executable) is a read-only cluster that maps outputs to node *names*. The node folder (default `C-Opy/nodes` next to the settings file, seeded from `data/copy/nodes` on first start) has one file per machine with `name` and `ip`, in C-Troll's node format. `{ip}`, `{node}` and `{ip:<node>}` in destinations are resolved from it when copying starts, so each computer only sets its own node addresses. Both folders are settings (`ClusterFolder`, `NodeFolder`). Internally (`COpyController`, QML) a cluster is still called a preset.
- Files and folders (Open file…/Open folder…, the drop zone or anywhere on the window, or command line) are copied to every node of the current cluster (the node names it assigns to outputs) with the default rule's destinations. The node that is this computer (host name or local IP address match, or the `LocalNode` setting) is skipped when `SkipLocalNode` is on.
- Same path mode (`CopyToSamePath`, default on): a file or folder on `D:` goes to the same path on every node through the cluster's `driveShares` (`"D:": "\\\\{ip}\\d$"`); drives without a share are reported in step 3 and skipped. Otherwise files and folders use the default rule's destinations.
- Reverse (`COpyController::reverse`, `reverseNode`; step 2, not saved): opened files and folders are copied from one node of the cluster to this computer instead. The source on the node is where a normal copy would write (`nodePath()`: the drive share, or the default rule's first destination); the opened path is the destination and need not exist yet (it is looked up on the node). A path on a node's drive share (`\\<ip>\d$\Show`) is opened as the same path here (`localPathFromNodeShare()`) and selects that node. Manifests are not copied in reverse. Recent copies keep `reverse` and `node`.
- Progress and time left: robocopy starts at once, while a worker thread lists the source (`COpyTargets::listSource()`; with the copy's account when the source is on a node). The totals follow when that is done, and tasks with the same source share one listing. Names, attributes and sizes come from a single `FindFirstFileEx` pass per folder; asking for the attributes per file would take a network round trip each.
- Folders and manifest outputs are always mirrored (`/MIR`); single files are copied without it. Junctions and symbolic links are excluded (`/XJ`) so linked data outside the source is not copied. C-Opy refuses drive/share roots and overlapping source/destination folders, and skips duplicate copy jobs. `SkipSourceControl` (off by default) adds `/XD`/`/XF` for version control and IDE folders and files (`.git`, `.svn`, `.vs`, `.gitignore`, ...; `COpyController::sourceControlFolders()`/`sourceControlFiles()`) to folder copies, and the listing for the progress leaves them out too.
- Log summaries include their destination and column headings; `/BYTES` prints exact byte counts. `/FP` identifies files by their full paths so retries are counted once without conflating equal names in different subfolders. Counts are per destination: sending 1,000 files to two destinations copies 2,000 files in total. The `Total` column includes skipped files; `Copied` is the data actually transferred. The window shows the last 1,000 lines and is updated at most four times per second, and less often when an update takes long, because every update lays out the whole text again.
- A copy fails when robocopy's exit code is 8 or higher, and also when robocopy could not delete extra files or folders, or gave up on a folder it could not open or create: its exit code can be below 8 then, so `RobocopyErrors` (`robocopyrunner.cpp`) reads these errors from the output. One case stays unnoticed: robocopy says nothing about an extra folder that it is not allowed to open, and leaves it there.
- Robocopy arguments come from profiles in `C-Opy/robocopy-profiles.json` next to the settings file (built-in: "Large files", "Many small files"). Single files (opened files, movie outputs) and folders (opened folders, image sequence outputs) each use a configured profile (`FileRobocopyProfile`, `FolderRobocopyProfile`).
- UI: the main window is five steps (what to copy, cluster, destinations with a preview from `COpyController::planCopies()`, check the nodes, copy). The tabbed settings dialog (`qml/COpySettingsDialog.qml`) holds startup options, this computer, folders, robocopy profiles, nodes and accounts.
- Lists in the window: the sources, planned copies, checked destinations and tasks are each a `COpyListModel` (`copylistmodel.cpp`), shown by a `RowList` in `qml/COpyMain.qml`. The model reports only the rows that changed, and a list of more than 30 rows creates only those in view. A `Repeater` over a `QVariantList` creates every row again at each change, which froze the window for seconds with 50 files. Changes that follow each other are shown in one update (`scheduleUpdate()`); the progress of copies and checks is shown less often the longer an update takes (`schedulePacedUpdate()`). `manifests()`, `plannedCopies()`, `targets()` and `tasks()` always return the current state, but are too slow for bindings.
- Check the nodes (`COpyController::checkTargets()`/`deleteTargets()`, `copytargets.cpp`): every planned destination, and the source of an opened file or folder, is inspected on a worker thread for reachability, files and size, and can be deleted there. Stored accounts are applied to the worker thread as network-only credentials (`LogonUserW(LOGON32_LOGON_NEW_CREDENTIALS)`), like robocopy's. Junctions and links are deleted as links, never followed; drive and share roots are never deleted; nothing is deleted while copying.
- Example cluster for `configs/nrkp_mono_2026.json`: `data/copy/clusters/nrkp_2026_cluster.json` with the nodes `data/copy/nodes/nrkp-*.json`.

User documentation, including the manifest and cluster formats: `docs/docs/workflow/copy-outputs.md`.

## Building

C-Opy builds as part of C-Slice (`add_subdirectory(copy/src)`), or standalone from this folder:

```bash
cmake -S . -B build
cmake --build build --config Release
```

Requires Qt 6.6+ (Core, Gui, Network, Qml, Quick, QuickControls2) and KF6 Kirigami and ColorScheme.

## Regression tests

The Windows integration suite uses isolated temporary settings and folders and runs real Robocopy copies, including a 1,000-file mirror to two destinations, unchanged reruns, removals, junctions, duplicate destinations, hidden/system attributes, files and folders that cannot be deleted, opened or created, cancellation, and the updates of the lists when many files are opened, copied, checked and deleted. It additionally requires Qt Test.

```powershell
cmake -S src/copy/tests -B build/copy-tests -DCMAKE_PREFIX_PATH=<Qt-and-KF-prefix> -DCMAKE_CONFIGURATION_TYPES=RelWithDebInfo
cmake --build build/copy-tests --config RelWithDebInfo
ctest --test-dir build/copy-tests -C RelWithDebInfo --output-on-failure
```

Run these commands from the repository root, with the Qt/KF runtime DLLs on `PATH`.

## License

GPL-3.0-or-later
