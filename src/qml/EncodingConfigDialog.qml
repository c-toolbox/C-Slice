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

// Editor for encoding configs: named encodings plus the SGCT window each one is used for.
// Saving writes the JSON file and makes it the active encoding config.
Dialog {
    id: dialog

    property var controller
    // Object providing the codec helper functions of Main.qml (codecModel, presetModel, ...).
    property var helpers

    property var encodings: []
    property var assignments: ({})
    property string defaultEncoding: ""
    property int selectedIndex: -1
    property string filePath: ""
    property bool dirty: false
    property string statusText: ""

    readonly property string uiEncodingLabel: qsTr("Encoding settings (UI)")

    title: qsTr("Encoding Config Editor") + (filePath.length > 0 ? " – " + fileName(filePath) : qsTr(" – unsaved")) + (dirty ? " *" : "")
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape
    width: Math.min(parent ? parent.width - Kirigami.Units.gridUnit * 4 : 1100, 1100)
    height: Math.min(parent ? parent.height - Kirigami.Units.gridUnit * 4 : 760, 760)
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
        if (controller.encodingConfig.length > 0) {
            openDocument(controller.encodingConfigPath())
        }
        else if (encodings.length === 0) {
            newDocument()
        }
    }
    onEncodingsChanged: Qt.callLater(syncControls)
    onSelectedIndexChanged: Qt.callLater(syncControls)

    // ---------------------------------------------------------------- document

    function fileName(path) {
        const normalized = String(path).replace(/\\/g, "/")
        return normalized.substring(normalized.lastIndexOf("/") + 1)
    }

    function copyObject(source) {
        const result = {}
        for (const key in source) {
            result[key] = source[key]
        }
        return result
    }

    function newDocument() {
        encodings = []
        assignments = {}
        defaultEncoding = ""
        selectedIndex = -1
        filePath = ""
        dirty = false
        statusText = ""
    }

    function openDocument(path) {
        const document = controller.loadEncodingConfigDocument(path)
        if (!document || document.encodings === undefined) {
            statusText = qsTr("Could not read encoding config: %1").arg(path)
            return
        }
        const list = []
        for (const encoding of document.encodings) {
            if (encoding && encoding.name !== undefined && String(encoding.name).length > 0) {
                list.push(copyObject(encoding))
            }
        }
        const map = {}
        for (const output of (document.outputs || [])) {
            if (!output || !output.encoding) {
                continue
            }
            if (output.window) {
                map[output.window] = output.encoding
            }
            for (const window of (output.windows || [])) {
                map[window] = output.encoding
            }
        }
        assignments = map
        defaultEncoding = document["default"] || ""
        encodings = list
        selectedIndex = list.length > 0 ? 0 : -1
        filePath = path
        dirty = false
        statusText = ""
    }

    function buildDocument() {
        const outputs = []
        for (const encoding of encodings) {
            const windows = []
            for (const window in assignments) {
                if (assignments[window] === encoding.name) {
                    windows.push(window)
                }
            }
            if (windows.length === 1) {
                outputs.push({ "window": windows[0], "encoding": encoding.name })
            }
            else if (windows.length > 1) {
                outputs.push({ "windows": windows, "encoding": encoding.name })
            }
        }
        const document = { "version": 1, "encodings": encodings, "outputs": outputs }
        if (defaultEncoding.length > 0) {
            document["default"] = defaultEncoding
        }
        return document
    }

    function saveTo(path) {
        const error = controller.saveEncodingConfigDocument(path, buildDocument())
        if (error.length > 0) {
            statusText = error
            return
        }
        filePath = controller.encodingConfigPath()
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

    // ---------------------------------------------------------------- encodings

    function current() {
        return selectedIndex >= 0 && selectedIndex < encodings.length ? encodings[selectedIndex] : null
    }

    function hasField(key) {
        const encoding = current()
        return encoding !== null && encoding[key] !== undefined
    }

    function fieldValue(key, fallback) {
        const encoding = current()
        return encoding !== null && encoding[key] !== undefined ? encoding[key] : fallback
    }

    function currentCodec() {
        return fieldValue("codec", controller.codec)
    }

    function setField(key, value) {
        if (current() === null) {
            return
        }
        const list = encodings.slice()
        const encoding = copyObject(list[selectedIndex])
        if (value === undefined) {
            delete encoding[key]
        }
        else {
            encoding[key] = value
        }
        if (key === "codec") {
            dropInvalidCodecFields(encoding)
        }
        list[selectedIndex] = encoding
        encodings = list
        dirty = true
    }

    // Values that only make sense for the previous codec are removed when the codec changes.
    function dropInvalidCodecFields(encoding) {
        const codec = encoding.codec !== undefined ? encoding.codec : controller.codec
        if (encoding.preset !== undefined && helpers.presetModel(codec).indexOf(encoding.preset) < 0) {
            delete encoding.preset
        }
        if (encoding.tune !== undefined && helpers.tuneModel(codec).indexOf(encoding.tune) < 0) {
            delete encoding.tune
        }
        if (encoding.container !== undefined && controller.containerSuffixesForCodec(codec).indexOf(encoding.container) < 0) {
            delete encoding.container
        }
        if (encoding.profile !== undefined && helpers.profileModel(codec).indexOf(encoding.profile) < 0) {
            delete encoding.profile
        }
        if (encoding.tileWidth !== undefined && helpers.tileWidthModel(codec).indexOf(encoding.tileWidth) < 0) {
            delete encoding.tileWidth
        }
        if (encoding.maxBitrateMBps !== undefined && !helpers.hasMaxBitrate(codec)) {
            delete encoding.maxBitrateMBps
        }
        if (encoding.bitDepth !== undefined) {
            if (!helpers.supportsEncodingBitDepth(codec)) {
                delete encoding.bitDepth
            }
            else if (controller.bitDepthsForCodec(codec).indexOf(encoding.bitDepth) < 0) {
                encoding.bitDepth = helpers.bitDepthAt(codec, helpers.bitDepthIndex(codec, encoding.bitDepth))
            }
        }
        if (!helpers.hasGop(codec)) {
            delete encoding.gopSizeSeconds
            delete encoding.useOnlyIframes
        }
        if (encoding.quality !== undefined && helpers.hasQuality(codec)) {
            const range = helpers.qualityRange(codec)
            encoding.quality = Math.min(range.max, Math.max(range.min, encoding.quality))
        }
    }

    // The value a field gets when it is switched on: the current UI value for that codec.
    function uiDefault(key) {
        return uiDefaultFor(currentCodec(), key)
    }

    function uiDefaultFor(codec, key) {
        switch (key) {
        case "codec": return controller.codec
        case "container": return controller.containerSuffixesForCodec(codec)[0]
        case "quality": {
            const range = helpers.qualityRange(codec)
            return Math.min(range.max, Math.max(range.min, helpers.qualityValue(codec)))
        }
        case "profile": return controller.codecProfileFor(codec)
        case "tileWidth": return controller.codecTileWidthFor(codec)
        case "maxBitrateMBps": return controller.codecMaxBitrateFor(codec)
        case "preset": return helpers.isNvencCodec(codec) ? controller.nvencPreset : controller.softwarePreset
        case "tune": return helpers.tuneValue(codec)
        case "bitDepth": return helpers.bitDepthAt(codec, helpers.bitDepthIndex(codec, controller.encodingBitDepth))
        case "nvencHardwareFrames": return controller.nvencHardwareFrames
        case "useOnlyIframes": return controller.useOnlyIframes
        case "gopSizeSeconds": return controller.gopSizeSeconds
        case "parameterFile": return controller.parameterFile
        }
        return undefined
    }

    function uniqueName(base) {
        let name = base
        let counter = 2
        while (encodings.some(function(encoding) { return encoding.name === name })) {
            name = base + "-" + counter
            ++counter
        }
        return name
    }

    // A new encoding with every setting taken from the current UI encoding settings.
    function encodingFromUi() {
        const codec = controller.codec
        const encoding = { "name": uniqueName(codec.toLowerCase().replace(/ /g, "-")), "codec": codec }
        encoding.container = controller.outputContainerSuffix
        if (helpers.hasQuality(codec)) encoding.quality = uiDefaultFor(codec, "quality")
        if (helpers.hasPreset(codec)) encoding.preset = controller.preset
        if (helpers.isTuneCodec(codec)) encoding.tune = helpers.tuneValue(codec)
        if (helpers.profileModel(codec).length > 0) encoding.profile = controller.codecProfileFor(codec)
        if (helpers.tileWidthModel(codec).length > 0) encoding.tileWidth = controller.codecTileWidthFor(codec)
        if (helpers.hasMaxBitrate(codec)) encoding.maxBitrateMBps = controller.codecMaxBitrateFor(codec)
        if (helpers.supportsEncodingBitDepth(codec)) encoding.bitDepth = helpers.bitDepthAt(codec, helpers.bitDepthIndex(codec, controller.encodingBitDepth))
        if (helpers.isNvencCodec(codec)) encoding.nvencHardwareFrames = controller.nvencHardwareFrames
        if (helpers.hasGop(codec)) {
            encoding.gopSizeSeconds = controller.gopSizeSeconds
            encoding.useOnlyIframes = controller.useOnlyIframes
        }
        encoding.parameterFile = controller.parameterFile
        return encoding
    }

    function addEncoding(encoding) {
        const list = encodings.slice()
        list.push(encoding)
        encodings = list
        selectedIndex = list.length - 1
        dirty = true
    }

    function duplicateEncoding() {
        const encoding = current()
        if (encoding === null) {
            return
        }
        const copy = copyObject(encoding)
        copy.name = uniqueName(encoding.name)
        addEncoding(copy)
    }

    function removeEncoding() {
        const encoding = current()
        if (encoding === null) {
            return
        }
        const map = {}
        for (const window in assignments) {
            if (assignments[window] !== encoding.name) {
                map[window] = assignments[window]
            }
        }
        assignments = map
        if (defaultEncoding === encoding.name) {
            defaultEncoding = ""
        }
        const list = encodings.slice()
        list.splice(selectedIndex, 1)
        selectedIndex = Math.min(selectedIndex, list.length - 1)
        encodings = list
        dirty = true
    }

    function renameEncoding(newName) {
        const encoding = current()
        newName = newName.trim()
        if (encoding === null || newName === encoding.name) {
            return
        }
        if (newName.length === 0 || encodings.some(function(other) { return other.name === newName })) {
            statusText = qsTr("Encoding names must be unique and not empty.")
            syncControls()
            return
        }
        const map = {}
        for (const window in assignments) {
            map[window] = assignments[window] === encoding.name ? newName : assignments[window]
        }
        assignments = map
        if (defaultEncoding === encoding.name) {
            defaultEncoding = newName
        }
        statusText = ""
        setField("name", newName)
    }

    // ---------------------------------------------------------------- windows

    function encodingNames() {
        return encodings.map(function(encoding) { return encoding.name })
    }

    // SGCT windows of the current configuration, followed by windows only named in the file.
    function windowRows() {
        const rows = []
        const known = {}
        for (const output of controller.outputs) {
            rows.push({ "name": output.identifier, "inConfig": true })
            known[output.identifier] = true
        }
        for (const window in assignments) {
            if (!known[window]) {
                rows.push({ "name": window, "inConfig": false })
            }
        }
        return rows
    }

    // First choice of each window: no explicit assignment, i.e. the default encoding when
    // one is set, otherwise the Encoding section settings.
    function fallbackLabel() {
        return defaultEncoding.length > 0 ? qsTr("Default (%1)").arg(defaultEncoding) : uiEncodingLabel
    }

    function setAssignment(window, encodingName) {
        const map = copyObject(assignments)
        if (encodingName.length === 0) {
            delete map[window]
        }
        else {
            map[window] = encodingName
        }
        assignments = map
        dirty = true
    }

    // ---------------------------------------------------------------- controls

    // Controls are updated here instead of through bindings, since user edits on
    // ComboBox/SpinBox/CheckBox replace their bindings.
    function syncControls() {
        const encoding = current()
        nameField.text = encoding ? encoding.name : ""
        const codec = currentCodec()

        for (const check of [ codecSet, containerSet, qualitySet, presetSet, tuneSet, profileSet, tileWidthSet, maxBitrateSet, bitDepthSet,
                              nvencHardwareFramesSet, gopSet, iframesSet, parameterFileSet ]) {
            check.checked = hasField(check.key)
        }

        codecCombo.currentIndex = codecCombo.model.indexOf(codec)
        containerCombo.currentIndex = containerCombo.model.indexOf(fieldValue("container", uiDefault("container")))
        qualitySpin.value = fieldValue("quality", uiDefault("quality"))
        presetCombo.currentIndex = presetCombo.model.indexOf(fieldValue("preset", uiDefault("preset")))
        tuneCombo.currentIndex = tuneCombo.model.indexOf(fieldValue("tune", uiDefault("tune")))
        profileCombo.currentIndex = Math.max(0, profileCombo.model.indexOf(fieldValue("profile", uiDefault("profile"))))
        tileWidthCombo.currentIndex = Math.max(0, tileWidthCombo.model.indexOf(fieldValue("tileWidth", uiDefault("tileWidth"))))
        maxBitrateSpin.value = fieldValue("maxBitrateMBps", uiDefault("maxBitrateMBps"))
        bitDepthCombo.currentIndex = helpers.bitDepthIndex(codec, fieldValue("bitDepth", controller.encodingBitDepth))
        nvencHardwareFramesCheck.checked = fieldValue("nvencHardwareFrames", controller.nvencHardwareFrames)
        gopSpin.value = Math.round(fieldValue("gopSizeSeconds", controller.gopSizeSeconds) * 10)
        iframesCheck.checked = fieldValue("useOnlyIframes", controller.useOnlyIframes)
        parameterFileField.text = fieldValue("parameterFile", controller.parameterFile)

        defaultCombo.currentIndex = Math.max(0, defaultCombo.model.indexOf(defaultEncoding))
    }

    component FieldCheck: CheckBox {
        property string key
        enabled: dialog.current() !== null
        onToggled: dialog.setField(key, checked ? dialog.uiDefault(key) : undefined)
        ToolTip.text: qsTr("Set in this encoding. When unchecked, the value from the Encoding section is used.")
        ToolTip.visible: hovered
        ToolTip.delay: Kirigami.Units.toolTipDelay
    }

    FileDialog {
        id: openDialog
        title: qsTr("Open encoding config")
        currentFolder: app.pathToUrl(dialog.controller ? dialog.controller.encodingConfigDialogFolder() : "")
        nameFilters: [ qsTr("Encoding configs (*.json)"), qsTr("All files (*)") ]
        onAccepted: dialog.openDocument(app.urlToPath(selectedFile))
    }
    FileDialog {
        id: saveAsDialog
        title: qsTr("Save encoding config")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        currentFolder: app.pathToUrl(dialog.controller ? dialog.controller.encodingConfigDialogFolder() : "")
        nameFilters: [ qsTr("Encoding configs (*.json)") ]
        onAccepted: dialog.saveTo(app.urlToPath(selectedFile))
    }
    FileDialog {
        id: parameterFileDialog
        title: qsTr("Choose FFmpeg parameter JSON")
        currentFolder: app.pathToUrl(app.sliceDataPath("parameters"))
        nameFilters: [ qsTr("JSON files (*.json)"), qsTr("All files (*)") ]
        onAccepted: dialog.setField("parameterFile", app.urlToPath(selectedFile))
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
            Layout.fillHeight: true
            spacing: Kirigami.Units.largeSpacing

            // Encodings list
            ColumnLayout {
                Layout.preferredWidth: Kirigami.Units.gridUnit * 13
                Layout.fillHeight: true

                Kirigami.Heading { text: qsTr("Encodings"); level: 4 }
                Frame {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    padding: 1
                    ListView {
                        id: encodingList
                        anchors.fill: parent
                        clip: true
                        model: dialog.encodings
                        delegate: ItemDelegate {
                            width: ListView.view.width
                            highlighted: index === dialog.selectedIndex
                            text: modelData.name + "  (" + (modelData.codec !== undefined ? modelData.codec : qsTr("UI codec")) + ")"
                            onClicked: dialog.selectedIndex = index
                        }
                    }
                }
                Button {
                    Layout.fillWidth: true
                    text: qsTr("Add from current settings")
                    icon.name: "list-add"
                    onClicked: dialog.addEncoding(dialog.encodingFromUi())
                }
                RowLayout {
                    Layout.fillWidth: true
                    Button { Layout.fillWidth: true; text: qsTr("Duplicate"); icon.name: "edit-copy"; enabled: dialog.selectedIndex >= 0; onClicked: dialog.duplicateEncoding() }
                    Button { Layout.fillWidth: true; text: qsTr("Remove"); icon.name: "list-remove"; enabled: dialog.selectedIndex >= 0; onClicked: dialog.removeEncoding() }
                }
            }

            // Selected encoding
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true

                Kirigami.Heading { text: qsTr("Encoding"); level: 4 }
                Label {
                    visible: dialog.selectedIndex < 0
                    text: qsTr("Add or select an encoding.")
                    opacity: 0.7
                }
                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    visible: dialog.selectedIndex >= 0
                    contentWidth: availableWidth
                    clip: true

                    GridLayout {
                        width: parent.width
                        columns: 3
                        columnSpacing: Kirigami.Units.smallSpacing
                        rowSpacing: Kirigami.Units.smallSpacing

                        Label { text: qsTr("Name") }
                        Item { Layout.preferredWidth: 1; Layout.preferredHeight: 1 }
                        TextField { id: nameField; Layout.fillWidth: true; onEditingFinished: dialog.renameEncoding(text) }

                        Label { text: qsTr("Codec") }
                        FieldCheck { id: codecSet; key: "codec" }
                        ComboBox {
                            id: codecCombo
                            Layout.fillWidth: true
                            enabled: codecSet.checked
                            model: dialog.helpers ? dialog.helpers.codecModel() : []
                            onActivated: dialog.setField("codec", currentText)
                        }

                        Label { text: qsTr("Container") }
                        FieldCheck { id: containerSet; key: "container" }
                        ComboBox {
                            id: containerCombo
                            Layout.fillWidth: true
                            enabled: containerSet.checked
                            model: dialog.controller ? dialog.controller.containerSuffixesForCodec(dialog.currentCodec()) : []
                            onActivated: dialog.setField("container", currentText)
                        }

                        Label { text: dialog.helpers ? dialog.helpers.qualityLabel(dialog.currentCodec()) : ""; visible: qualitySpin.visible }
                        FieldCheck { id: qualitySet; key: "quality"; visible: qualitySpin.visible }
                        SpinBox {
                            id: qualitySpin
                            visible: dialog.helpers ? dialog.helpers.hasQuality(dialog.currentCodec()) : false
                            enabled: qualitySet.checked
                            from: dialog.helpers ? dialog.helpers.qualityRange(dialog.currentCodec()).min : 0
                            to: dialog.helpers ? dialog.helpers.qualityRange(dialog.currentCodec()).max : 51
                            editable: true
                            onValueModified: dialog.setField("quality", value)
                        }

                        Label { text: qsTr("Preset"); visible: presetCombo.visible }
                        FieldCheck { id: presetSet; key: "preset"; visible: presetCombo.visible }
                        ComboBox {
                            id: presetCombo
                            Layout.fillWidth: true
                            visible: dialog.helpers ? dialog.helpers.hasPreset(dialog.currentCodec()) : false
                            enabled: presetSet.checked
                            model: dialog.helpers ? dialog.helpers.presetModel(dialog.currentCodec()) : []
                            onActivated: dialog.setField("preset", currentText)
                        }

                        Label { text: qsTr("Tune"); visible: tuneCombo.visible }
                        FieldCheck { id: tuneSet; key: "tune"; visible: tuneCombo.visible }
                        ComboBox {
                            id: tuneCombo
                            Layout.fillWidth: true
                            visible: dialog.helpers ? dialog.helpers.isTuneCodec(dialog.currentCodec()) : false
                            enabled: tuneSet.checked
                            model: dialog.helpers ? dialog.helpers.tuneModel(dialog.currentCodec()) : []
                            onActivated: dialog.setField("tune", currentText)
                        }

                        Label { text: dialog.helpers ? dialog.helpers.profileLabel(dialog.currentCodec()) : ""; visible: profileCombo.visible }
                        FieldCheck { id: profileSet; key: "profile"; visible: profileCombo.visible }
                        ComboBox {
                            id: profileCombo
                            Layout.fillWidth: true
                            visible: model.length > 0
                            enabled: profileSet.checked
                            model: dialog.helpers ? dialog.helpers.profileModel(dialog.currentCodec()) : []
                            onActivated: dialog.setField("profile", currentText)
                        }

                        Label { text: qsTr("Tile width"); visible: tileWidthCombo.visible }
                        FieldCheck { id: tileWidthSet; key: "tileWidth"; visible: tileWidthCombo.visible }
                        ComboBox {
                            id: tileWidthCombo
                            Layout.fillWidth: true
                            visible: model.length > 0
                            enabled: tileWidthSet.checked
                            model: dialog.helpers ? dialog.helpers.tileWidthModel(dialog.currentCodec()) : []
                            onActivated: dialog.setField("tileWidth", currentText)
                        }

                        Label { text: qsTr("Max data rate (MB/s)"); visible: maxBitrateSpin.visible }
                        FieldCheck { id: maxBitrateSet; key: "maxBitrateMBps"; visible: maxBitrateSpin.visible }
                        SpinBox {
                            id: maxBitrateSpin
                            visible: dialog.helpers ? dialog.helpers.hasMaxBitrate(dialog.currentCodec()) : false
                            enabled: maxBitrateSet.checked
                            from: 0
                            to: 100000
                            stepSize: 10
                            editable: true
                            onValueModified: dialog.setField("maxBitrateMBps", value)
                            ToolTip.text: qsTr("Frames larger than this rate allows at the output frame rate are encoded again at a higher QP until they fit. 0 is no cap.")
                            ToolTip.visible: hovered
                            ToolTip.delay: Kirigami.Units.toolTipDelay
                        }

                        Label { text: qsTr("Bit depth"); visible: bitDepthCombo.visible }
                        FieldCheck { id: bitDepthSet; key: "bitDepth"; visible: bitDepthCombo.visible }
                        ComboBox {
                            id: bitDepthCombo
                            visible: dialog.helpers ? dialog.helpers.supportsEncodingBitDepth(dialog.currentCodec()) : false
                            enabled: bitDepthSet.checked
                            model: dialog.helpers ? dialog.helpers.bitDepthModel(dialog.currentCodec()) : []
                            onActivated: dialog.setField("bitDepth", dialog.helpers.bitDepthAt(dialog.currentCodec(), currentIndex))
                        }

                        Label { text: qsTr("NVENC input"); visible: nvencHardwareFramesCheck.visible }
                        FieldCheck { id: nvencHardwareFramesSet; key: "nvencHardwareFrames"; visible: nvencHardwareFramesCheck.visible }
                        CheckBox {
                            id: nvencHardwareFramesCheck
                            text: qsTr("CUDA hardware frames")
                            visible: dialog.helpers ? dialog.helpers.isNvencCodec(dialog.currentCodec()) : false
                            enabled: nvencHardwareFramesSet.checked
                            onToggled: dialog.setField("nvencHardwareFrames", checked)
                        }

                        Label { text: qsTr("GOP size"); visible: gopSpin.visible }
                        FieldCheck { id: gopSet; key: "gopSizeSeconds"; visible: gopSpin.visible }
                        SpinBox {
                            id: gopSpin
                            visible: dialog.helpers ? dialog.helpers.hasGop(dialog.currentCodec()) : false
                            enabled: gopSet.checked
                            from: 1
                            to: 600
                            editable: true
                            textFromValue: function(value, locale) { return Number(value / 10).toLocaleString(locale, "f", 1) + " s" }
                            valueFromText: function(text, locale) { return Math.round(Number.fromLocaleString(locale, text.replace(" s", "")) * 10) }
                            onValueModified: dialog.setField("gopSizeSeconds", value / 10)
                        }

                        Label { text: qsTr("I-frames"); visible: iframesCheck.visible }
                        FieldCheck { id: iframesSet; key: "useOnlyIframes"; visible: iframesCheck.visible }
                        CheckBox {
                            id: iframesCheck
                            text: qsTr("Use only I-frames")
                            visible: gopSpin.visible
                            enabled: iframesSet.checked
                            onToggled: dialog.setField("useOnlyIframes", checked)
                        }

                        Label { text: qsTr("Parameter JSON") }
                        FieldCheck { id: parameterFileSet; key: "parameterFile" }
                        RowLayout {
                            Layout.fillWidth: true
                            enabled: parameterFileSet.checked
                            TextField {
                                id: parameterFileField
                                Layout.fillWidth: true
                                placeholderText: qsTr("None")
                                onEditingFinished: dialog.setField("parameterFile", text)
                            }
                            Button {
                                icon.name: "configure"
                                onClicked: parameterFileDialog.open()
                                ToolTip.text: qsTr("Browse…")
                                ToolTip.visible: hovered
                            }
                        }

                        Label {
                            Layout.columnSpan: 3
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            opacity: 0.65
                            text: qsTr("Unchecked settings use the values from the Encoding section. Only the settings the codec uses are shown. Changing the codec removes a preset, tune, profile, tile width or container that the new codec does not support, and moves quality and bit depth into its range.")
                        }
                    }
                }
            }

            // Window assignments
            ColumnLayout {
                Layout.preferredWidth: Kirigami.Units.gridUnit * 17
                Layout.fillHeight: true

                Kirigami.Heading { text: qsTr("Outputs"); level: 4 }
                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: availableWidth
                    clip: true

                    GridLayout {
                        width: parent.width
                        columns: 2
                        columnSpacing: Kirigami.Units.smallSpacing
                        rowSpacing: Kirigami.Units.smallSpacing

                        Repeater {
                            // Recreated whenever encodings or assignments change, so each
                            // ComboBox starts from the current assignment.
                            model: dialog.encodings.length >= 0 && dialog.fallbackLabel().length > 0 ? dialog.windowRows() : []

                            delegate: RowLayout {
                                required property var modelData
                                Layout.columnSpan: 2
                                Layout.fillWidth: true

                                Label {
                                    Layout.preferredWidth: Kirigami.Units.gridUnit * 6
                                    text: modelData.name
                                    elide: Text.ElideRight
                                    opacity: modelData.inConfig ? 1.0 : 0.6
                                    ToolTip.text: modelData.inConfig ? modelData.name : qsTr("%1 is not in the current SGCT config").arg(modelData.name)
                                    ToolTip.visible: windowHover.hovered
                                    HoverHandler { id: windowHover }
                                }
                                ComboBox {
                                    Layout.fillWidth: true
                                    model: [ dialog.fallbackLabel() ].concat(dialog.encodingNames())
                                    currentIndex: dialog.assignments[modelData.name] ? Math.max(0, model.indexOf(dialog.assignments[modelData.name])) : 0
                                    onActivated: dialog.setAssignment(modelData.name, currentIndex === 0 ? "" : currentText)
                                }
                            }
                        }
                    }
                }

                Label { text: qsTr("Default for windows without an encoding") }
                ComboBox {
                    id: defaultCombo
                    Layout.fillWidth: true
                    model: [ dialog.uiEncodingLabel ].concat(dialog.encodingNames())
                    onActivated: {
                        dialog.defaultEncoding = currentIndex === 0 ? "" : currentText
                        dialog.dirty = true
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
