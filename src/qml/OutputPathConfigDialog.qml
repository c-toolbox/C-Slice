/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

import org.kde.kirigami as Kirigami

// Editor for output path configs: the folder and file name suffix of each SGCT window.
// Saving writes the JSON file and makes it the active output path config. Container
// metadata of an entry is not edited here, but is kept when the file is saved.
Dialog {
    id: dialog

    property var controller

    // { window: { "directory": string, "suffix": string, "metadata": object or undefined } }
    property var entries: ({})
    property string filePath: ""
    property bool dirty: false
    property string statusText: ""

    title: qsTr("Output Path Config Editor") + (filePath.length > 0 ? " – " + fileName(filePath) : qsTr(" – unsaved")) + (dirty ? " *" : "")
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape
    width: Math.min(parent ? parent.width - Kirigami.Units.gridUnit * 4 : 1000, 1000)
    height: Math.min(parent ? parent.height - Kirigami.Units.gridUnit * 4 : 640, 640)
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0

    Kirigami.Theme.colorSet: Kirigami.Theme.Window
    Kirigami.Theme.inherit: false

    background: Rectangle {
        color: Kirigami.Theme.backgroundColor
        radius: Kirigami.Units.smallSpacing
        border.color: Qt.rgba(Kirigami.Theme.textColor.r, Kirigami.Theme.textColor.g, Kirigami.Theme.textColor.b, 0.16)
    }

    onOpened: {
        // Keep unsaved edits when the editor is reopened.
        if (dirty) {
            return
        }
        if (controller.outputPathConfig.length > 0) {
            openDocument(controller.outputPathConfigPath())
        }
        else {
            newDocument()
        }
    }

    // ---------------------------------------------------------------- document

    function fileName(path) {
        const normalized = String(path).replace(/\\/g, "/")
        return normalized.substring(normalized.lastIndexOf("/") + 1)
    }

    function copyEntries() {
        const result = {}
        for (const window in entries) {
            result[window] = { "directory": entries[window].directory, "suffix": entries[window].suffix, "metadata": entries[window].metadata }
        }
        return result
    }

    function newDocument() {
        entries = {}
        filePath = ""
        dirty = false
        statusText = ""
    }

    function openDocument(path) {
        const document = controller.loadOutputPathConfigDocument(path)
        if (!document || document.outputs === undefined) {
            statusText = qsTr("Could not read output path config: %1").arg(path)
            return
        }
        const map = {}
        for (const output of document.outputs) {
            if (!output) {
                continue
            }
            const metadata = output.metadata && typeof output.metadata === "object" ? output.metadata : undefined
            const entry = { "directory": output.directory ? String(output.directory) : "", "suffix": output.suffix ? String(output.suffix) : "", "metadata": metadata }
            if (output.window) {
                map[output.window] = entry
            }
            for (const window of (output.windows || [])) {
                map[window] = { "directory": entry.directory, "suffix": entry.suffix, "metadata": metadata }
            }
        }
        entries = map
        filePath = path
        dirty = false
        statusText = ""
    }

    function buildDocument() {
        const outputs = []
        for (const row of windowRows()) {
            const entry = entries[row.name]
            if (!entry || (entry.directory.length === 0 && entry.suffix.length === 0 && !entry.metadata)) {
                continue
            }
            const output = { "window": row.name }
            if (entry.directory.length > 0) output.directory = entry.directory
            if (entry.suffix.length > 0) output.suffix = entry.suffix
            if (entry.metadata) output.metadata = entry.metadata
            outputs.push(output)
        }
        return { "version": 1, "outputs": outputs }
    }

    function saveTo(path) {
        const error = controller.saveOutputPathConfigDocument(path, buildDocument())
        if (error.length > 0) {
            statusText = error
            return
        }
        filePath = controller.outputPathConfigPath()
        dirty = false
        statusText = qsTr("Saved and activated.")
    }

    function save() {
        if (filePath.length === 0) {
            saveAsDialog.open()
        }
        else {
            saveTo(filePath)
        }
    }

    // ---------------------------------------------------------------- entries

    function entryValue(window, key) {
        return entries[window] ? entries[window][key] : ""
    }

    function setEntryValue(window, key, value) {
        value = String(value)
        if (key === "suffix" && !controller.isValidOutputSuffix(value)) {
            statusText = qsTr("A suffix cannot contain \\ / : * ? \" < > |")
            entries = copyEntries()  // Resets the edited field.
            return
        }
        if (key === "directory") {
            value = value.trim()
        }
        if (entryValue(window, key) === value) {
            return
        }
        const map = copyEntries()
        if (!map[window]) {
            map[window] = { "directory": "", "suffix": "" }
        }
        map[window][key] = value
        if (map[window].directory.length === 0 && map[window].suffix.length === 0 && !map[window].metadata) {
            delete map[window]
        }
        entries = map
        dirty = true
        statusText = ""
    }

    function clearEntry(window) {
        const map = copyEntries()
        delete map[window]
        entries = map
        dirty = true
    }

    // SGCT windows of the current configuration, followed by windows only named in the file.
    function windowRows() {
        const rows = []
        const known = {}
        for (const output of controller.outputs) {
            rows.push({ "name": output.identifier, "inConfig": true })
            known[output.identifier] = true
        }
        for (const window in entries) {
            if (!known[window]) {
                rows.push({ "name": window, "inConfig": false })
            }
        }
        return rows
    }

    function previewPath(window) {
        return controller.previewOutputFilePath(window, entryValue(window, "directory"), entryValue(window, "suffix"))
    }

    // Preview paths used by more than one output of the current configuration.
    function duplicatePaths() {
        const counts = {}
        for (const output of controller.outputs) {
            const key = previewPath(output.identifier).toLowerCase()
            counts[key] = (counts[key] || 0) + 1
        }
        return counts
    }

    // Applies a directory to every window of the current configuration.
    function setAllDirectories(directory) {
        const map = copyEntries()
        for (const output of controller.outputs) {
            const window = output.identifier
            if (!map[window]) {
                map[window] = { "directory": "", "suffix": "" }
            }
            map[window].directory = directory
        }
        entries = map
        dirty = true
    }

    // Gives every window of the current configuration the suffix "_<window>".
    function useWindowSuffixes() {
        const map = copyEntries()
        for (const output of controller.outputs) {
            const window = output.identifier
            const suffix = "_" + window.replace(/[\\\/:*?"<>|]/g, "_")
            if (!map[window]) {
                map[window] = { "directory": "", "suffix": "" }
            }
            map[window].suffix = suffix
        }
        entries = map
        dirty = true
    }

    FileDialog {
        id: openDialog
        title: qsTr("Open output path config")
        currentFolder: app.pathToUrl(dialog.controller ? dialog.controller.outputPathConfigDialogFolder() : "")
        nameFilters: [ qsTr("Output path configs (*.json)"), qsTr("All files (*)") ]
        onAccepted: dialog.openDocument(app.urlToPath(selectedFile))
    }
    FileDialog {
        id: saveAsDialog
        title: qsTr("Save output path config")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        currentFolder: app.pathToUrl(dialog.controller ? dialog.controller.outputPathConfigDialogFolder() : "")
        nameFilters: [ qsTr("Output path configs (*.json)") ]
        onAccepted: dialog.saveTo(app.urlToPath(selectedFile))
    }
    FolderDialog {
        id: directoryDialog
        // Window whose folder is chosen; empty sets the folder of every window.
        property string targetWindow: ""
        title: targetWindow.length > 0 ? qsTr("Choose folder for %1").arg(targetWindow) : qsTr("Choose folder for all outputs")
        currentFolder: app.pathToUrl(dialog.controller ? dialog.controller.outputDirectoryDialogLocation : "")
        onAccepted: {
            const path = app.urlToPath(selectedFolder)
            if (targetWindow.length > 0) {
                dialog.setEntryValue(targetWindow, "directory", path)
            }
            else {
                dialog.setAllDirectories(path)
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: Kirigami.Units.largeSpacing

        RowLayout {
            Layout.fillWidth: true
            Button { text: qsTr("New"); icon.name: "document-new"; onClicked: dialog.newDocument() }
            Button { text: qsTr("Open…"); icon.name: "document-open"; onClicked: openDialog.open() }
            Button { text: qsTr("Save"); icon.name: "document-save"; onClicked: dialog.save() }
            Button { text: qsTr("Save As…"); icon.name: "document-save-as"; onClicked: saveAsDialog.open() }
            Label {
                Layout.fillWidth: true
                text: dialog.statusText
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignRight
                opacity: 0.75
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Button {
                text: qsTr("Same folder for all…")
                icon.name: "folder-open"
                onClicked: {
                    directoryDialog.targetWindow = ""
                    directoryDialog.open()
                }
                ToolTip.text: qsTr("Store the files of every output in one folder (give them different suffixes)")
                ToolTip.visible: hovered
                ToolTip.delay: Kirigami.Units.toolTipDelay
            }
            Button {
                text: qsTr("Output names as suffixes")
                icon.name: "edit-rename"
                onClicked: dialog.useWindowSuffixes()
                ToolTip.text: qsTr("Set the suffix of every output to _<output name>")
                ToolTip.visible: hovered
                ToolTip.delay: Kirigami.Units.toolTipDelay
            }
            Item { Layout.fillWidth: true }
        }

        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            opacity: 0.65
            text: qsTr("Folder is the exact folder the output's files are stored in; no output-name folder is added. Relative folders are relative to the output directory (%1). Empty uses <directory>/<output>. The suffix is added to the base name before the file ending.")
                .arg(dialog.controller ? dialog.controller.outputDirectory : "")
        }

        // Column headings
        RowLayout {
            Layout.fillWidth: true
            Label { Layout.preferredWidth: Kirigami.Units.gridUnit * 7; text: qsTr("Output"); font.bold: true }
            Label { Layout.fillWidth: true; text: qsTr("Folder"); font.bold: true }
            Label { Layout.preferredWidth: Kirigami.Units.gridUnit * 7; text: qsTr("Suffix"); font.bold: true }
            Item { Layout.preferredWidth: Kirigami.Units.iconSizes.medium }
        }

        ScrollView {
            id: rowsView
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true

            ColumnLayout {
                width: rowsView.availableWidth
                spacing: Kirigami.Units.smallSpacing

                Repeater {
                    // Recreated whenever the entries, outputs or output directory change, so
                    // each field starts from the current value.
                    model: dialog.controller && Object.keys(dialog.entries).length >= 0 && dialog.controller.outputDirectory !== undefined
                        && dialog.controller.outputs.length >= 0 ? dialog.windowRows() : []

                    delegate: ColumnLayout {
                        id: rowItem
                        required property var modelData
                        readonly property string preview: dialog.previewPath(modelData.name)
                        readonly property bool duplicate: modelData.inConfig && (dialog.duplicatePaths()[preview.toLowerCase()] || 0) > 1
                        Layout.fillWidth: true
                        spacing: 0

                        RowLayout {
                            Layout.fillWidth: true

                            Label {
                                Layout.preferredWidth: Kirigami.Units.gridUnit * 7
                                text: rowItem.modelData.name
                                elide: Text.ElideRight
                                opacity: rowItem.modelData.inConfig ? 1.0 : 0.6
                                ToolTip.text: rowItem.modelData.inConfig ? rowItem.modelData.name : qsTr("%1 is not in the current SGCT config").arg(rowItem.modelData.name)
                                ToolTip.visible: nameHover.hovered
                                HoverHandler { id: nameHover }
                            }
                            TextField {
                                Layout.fillWidth: true
                                text: dialog.entryValue(rowItem.modelData.name, "directory")
                                placeholderText: qsTr("<directory>/%1").arg(rowItem.modelData.name)
                                onEditingFinished: dialog.setEntryValue(rowItem.modelData.name, "directory", text)
                            }
                            ToolButton {
                                icon.name: "folder-open"
                                icon.color: Kirigami.Theme.textColor
                                onClicked: {
                                    directoryDialog.targetWindow = rowItem.modelData.name
                                    directoryDialog.open()
                                }
                                ToolTip.text: qsTr("Choose folder…")
                                ToolTip.visible: hovered
                            }
                            TextField {
                                Layout.preferredWidth: Kirigami.Units.gridUnit * 7
                                text: dialog.entryValue(rowItem.modelData.name, "suffix")
                                placeholderText: qsTr("None")
                                onEditingFinished: dialog.setEntryValue(rowItem.modelData.name, "suffix", text)
                            }
                            ToolButton {
                                icon.name: "edit-clear"
                                icon.color: Kirigami.Theme.textColor
                                enabled: dialog.entries[rowItem.modelData.name] !== undefined
                                onClicked: dialog.clearEntry(rowItem.modelData.name)
                                ToolTip.text: qsTr("Use the default path for this output")
                                ToolTip.visible: hovered
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: Kirigami.Units.gridUnit * 7 + Kirigami.Units.smallSpacing
                            text: rowItem.duplicate ? qsTr("→ %1   (same file as another output)").arg(rowItem.preview) : qsTr("→ %1").arg(rowItem.preview)
                            color: rowItem.duplicate ? Kirigami.Theme.negativeTextColor : Kirigami.Theme.textColor
                            elide: Text.ElideMiddle
                            font: Kirigami.Theme.smallFont
                            opacity: rowItem.duplicate ? 1.0 : 0.65
                        }
                    }
                }
            }
        }
    }

    footer: DialogButtonBox {
        Button {
            text: qsTr("Close")
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
        }
    }
}
