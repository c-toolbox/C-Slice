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
import org.ctoolbox.cslice

Dialog {
    id: root

    property var controller

    // Per-codec startup settings being edited: { codec: { field: value } }, as given by
    // controller.codecStartupSettings(). Only the fields that apply to a codec are present.
    property var codecSettings: ({})
    // Bumped on every change of codecSettings so bindings that read it are re-evaluated.
    property int codecSettingsRevision: 0

    title: qsTr("C-Slice Preferences")
    modal: true
    width: Math.min(parent ? parent.width - Kirigami.Units.gridUnit * 4 : 700, 700)
    height: Math.min(parent ? parent.height - Kirigami.Units.gridUnit * 4 : 780, 780)
    anchors.centerIn: parent

    onOpened: loadFields()

    // ---- Codec helpers --------------------------------------------------------------

    // Same codec list as the Encoding section; APV only when the FFmpeg build has it.
    function codecModel() {
        const codecs = [ "MPEG-1", "MPEG-2", "MPEG-4", "H264", "H265", "H264 NVENC", "H265 NVENC", "VP8", "VP9", "Hap", "ProRes", "FFV1" ]
        if (app.hasEncoder("liboapv") || app.hasEncoder("libopenapv") || app.hasEncoder("apv")) {
            codecs.push("APV")
        }
        if (app.vulkanEncodersEnabled && app.hasEncoder("apv_vulkan")) {
            codecs.push("APV Vulkan")
        }
        return codecs.concat([ "PNG", "JPEG", "TGA" ])
    }

    function isNvencCodec(codec) {
        return codec === "H264 NVENC" || codec === "H265 NVENC"
    }

    function isApvCodec(codec) {
        return codec === "APV" || codec === "APV Vulkan"
    }

    function presetModel(codec) {
        if (isNvencCodec(codec)) {
            return [ qsTr("Fastest (P1)"), qsTr("Very fast (P2)"), qsTr("Faster (P3)"), qsTr("Balanced fast (P4)"), qsTr("Balanced quality (P5)"), qsTr("High quality (P6)"), qsTr("Best quality (P7)") ]
        }
        if (codec === "APV") {
            return [ "fastest", "fast", "medium", "slow", "placebo" ]
        }
        return [ "ultrafast", "superfast", "veryfast", "faster", "fast", "medium", "slow", "slower", "veryslow" ]
    }

    function tuneModel(codec) {
        if (isNvencCodec(codec)) {
            return [ qsTr("High quality"), qsTr("Low latency"), qsTr("Ultra low latency"), qsTr("Lossless") ]
        }
        return [ qsTr("none"), "film", "animation", "grain", "stillimage", "psnr", "ssim", "fastdecode", "zerolatency" ]
    }

    function qualityLabel(codec) {
        if (isNvencCodec(codec)) return qsTr("CQ:")
        if (isApvCodec(codec)) return qsTr("QP:")
        if (codec === "H264" || codec === "H265") return qsTr("CRF:")
        return qsTr("QScale:")
    }

    function qualityHint(codec) {
        if (codec === "ProRes") return qsTr("0 sizes every frame from the profile (steady data rate); 1-64 is a fixed quantiser.")
        if (isApvCodec(codec)) return qsTr("Lower is higher quality and larger files.")
        return qsTr("Lower is higher quality and larger files.")
    }

    function profileLabel(codec) {
        if (codec === "ProRes") return qsTr("ProRes profile:")
        if (isApvCodec(codec)) return qsTr("Chroma:")
        if (codec === "Hap") return qsTr("HAP format:")
        return qsTr("Profile:")
    }

    function bitDepthModel(codec) {
        return root.controller ? root.controller.bitDepthsForCodec(codec) : []
    }

    // The settings of the codec chosen on the Codecs page.
    readonly property string editedCodec: codecPageCombo.currentText
    readonly property var editedSettings: {
        codecSettingsRevision
        return codecSettings[editedCodec] || ({})
    }

    function hasCodecField(key) {
        return editedSettings[key] !== undefined
    }

    function setCodecField(key, value) {
        const codec = editedCodec
        const copy = Object.assign({}, codecSettings)
        copy[codec] = Object.assign({}, copy[codec] || {})
        copy[codec][key] = value
        codecSettings = copy
        codecSettingsRevision++
    }

    function setCodecSettingsFor(codec, values) {
        const copy = Object.assign({}, codecSettings)
        copy[codec] = values
        codecSettings = copy
        codecSettingsRevision++
    }

    // ---- Load / store ---------------------------------------------------------------

    function selectStartupCodec(codec) {
        const index = startupCodecCombo.model.indexOf(codec)
        startupCodecCombo.currentIndex = index >= 0 ? index : Math.max(0, startupCodecCombo.model.indexOf("H265"))
        codecPageCombo.currentIndex = startupCodecCombo.currentIndex
    }

    function loadFields() {
        config2DRow.text = SliceSettings.configuration2D
        config3DRow.text = SliceSettings.configuration3D
        firstLeftInputLocationRow.text = SliceSettings.firstLeftInputLocation
        firstRightInputLocationRow.text = SliceSettings.firstRightInputLocation
        firstOutputDirectoryLocationRow.text = SliceSettings.firstOutputDirectoryLocation
        decodingModeCombo.currentIndex = Math.max(0, decodingModeCombo.model.indexOf(SliceSettings.videoDecodingMode))
        inputFrameRateToleranceSpin.value = Math.round(SliceSettings.inputFrameRateTolerance * 100)
        openCOpyCheck.checked = SliceSettings.openCOpyAfterSlice

        formatCombo.currentIndex = Math.max(0, formatCombo.model.indexOf(SliceSettings.format))
        surfaceRadiusField.text = Number(SliceSettings.surfaceRadius).toFixed(1)
        surfaceFovField.text = Number(SliceSettings.surfaceFov).toFixed(1)
        layerPitchSpin.value = Math.round(SliceSettings.layerPitch * 10)
        layerYawSpin.value = Math.round(SliceSettings.layerYaw * 10)
        layerRollSpin.value = Math.round(SliceSettings.layerRoll * 10)
        planeAzimuthSpin.value = Math.round(SliceSettings.planeAzimuth * 10)
        planeElevationSpin.value = Math.round(SliceSettings.planeElevation * 10)
        planeRollSpin.value = Math.round(SliceSettings.planeRoll * 10)
        planeDistanceSpin.value = Math.round(SliceSettings.planeDistance)
        planeHorizontalSpin.value = Math.round(SliceSettings.planeHorizontal)
        planeVerticalSpin.value = Math.round(SliceSettings.planeVertical)
        planeWidthSpin.value = Math.round(SliceSettings.planeWidth)
        planeHeightSpin.value = Math.round(SliceSettings.planeHeight)

        selectStartupCodec(SliceSettings.codec)
        frameRateNumSpin.value = SliceSettings.frameRateNum
        frameRateDenSpin.value = SliceSettings.frameRateDen
        frameRatePresetCombo.currentIndex = frameRatePresetIndex(frameRateNumSpin.value, frameRateDenSpin.value)
        preferNtscOutputFrameRatesCheck.checked = SliceSettings.preferNtscOutputFrameRates
        preferMatroskaCheck.checked = SliceSettings.preferMatroska
        encodingConfigRow.text = SliceSettings.encodingConfig
        outputPathConfigRow.text = SliceSettings.outputPathConfig

        encoderThreadsSpin.value = SliceSettings.maxEncoderThreads
        captureGpuSlotsSpin.value = SliceSettings.captureGpuSlots
        imageBufferingThreadsSpin.value = SliceSettings.imageBufferingThreadCount
        imageSizeWarningPercentSpin.value = SliceSettings.imageSizeWarningPercent
        imageErrorBehaviorCombo.currentIndex = Math.max(0, imageErrorBehaviorCombo.behaviorValues.indexOf(SliceSettings.imageErrorBehavior))

        if (root.controller) {
            codecSettings = root.controller.codecStartupSettings()
            codecSettingsRevision++
            selectCodecPage(root.controller.codec)
        }
    }

    // Shows the codec on the Codecs page, e.g. the one in use in the main window.
    function selectCodecPage(codec) {
        const index = codecPageCombo.model.indexOf(codec)
        if (index >= 0) {
            codecPageCombo.currentIndex = index
        }
    }

    function storeFields() {
        SliceSettings.configuration2D = config2DRow.text
        SliceSettings.configuration3D = config3DRow.text
        SliceSettings.firstLeftInputLocation = firstLeftInputLocationRow.text
        SliceSettings.firstRightInputLocation = firstRightInputLocationRow.text
        SliceSettings.firstOutputDirectoryLocation = firstOutputDirectoryLocationRow.text
        SliceSettings.videoDecodingMode = decodingModeCombo.currentText
        SliceSettings.inputFrameRateTolerance = inputFrameRateToleranceSpin.value / 100
        SliceSettings.openCOpyAfterSlice = openCOpyCheck.checked

        SliceSettings.format = formatCombo.currentText
        SliceSettings.surfaceRadius = Number(surfaceRadiusField.text)
        SliceSettings.surfaceFov = Number(surfaceFovField.text)
        SliceSettings.layerPitch = layerPitchSpin.value / 10
        SliceSettings.layerYaw = layerYawSpin.value / 10
        SliceSettings.layerRoll = layerRollSpin.value / 10
        SliceSettings.planeAzimuth = planeAzimuthSpin.value / 10
        SliceSettings.planeElevation = planeElevationSpin.value / 10
        SliceSettings.planeRoll = planeRollSpin.value / 10
        SliceSettings.planeDistance = planeDistanceSpin.value
        SliceSettings.planeHorizontal = planeHorizontalSpin.value
        SliceSettings.planeVertical = planeVerticalSpin.value
        SliceSettings.planeWidth = planeWidthSpin.value
        SliceSettings.planeHeight = planeHeightSpin.value

        SliceSettings.codec = startupCodecCombo.currentText
        SliceSettings.frameRateNum = frameRateNumSpin.value
        SliceSettings.frameRateDen = frameRateDenSpin.value
        SliceSettings.preferNtscOutputFrameRates = preferNtscOutputFrameRatesCheck.checked
        SliceSettings.preferMatroska = preferMatroskaCheck.checked
        SliceSettings.encodingConfig = encodingConfigRow.text
        SliceSettings.outputPathConfig = outputPathConfigRow.text

        SliceSettings.maxEncoderThreads = encoderThreadsSpin.value
        SliceSettings.captureGpuSlots = captureGpuSlotsSpin.value
        SliceSettings.imageBufferingThreadCount = imageBufferingThreadsSpin.value
        SliceSettings.imageSizeWarningPercent = imageSizeWarningPercentSpin.value
        SliceSettings.imageErrorBehavior = imageErrorBehaviorCombo.behaviorValues[imageErrorBehaviorCombo.currentIndex]
    }

    function setDefaults() {
        config2DRow.text = SliceSettings.defaultConfiguration2DValue
        config3DRow.text = SliceSettings.defaultConfiguration3DValue
        firstLeftInputLocationRow.text = ""
        firstRightInputLocationRow.text = ""
        firstOutputDirectoryLocationRow.text = ""
        decodingModeCombo.currentIndex = Math.max(0, decodingModeCombo.model.indexOf(SliceSettings.defaultVideoDecodingModeValue))
        inputFrameRateToleranceSpin.value = Math.round(SliceSettings.defaultInputFrameRateToleranceValue * 100)
        openCOpyCheck.checked = SliceSettings.defaultOpenCOpyAfterSliceValue

        formatCombo.currentIndex = Math.max(0, formatCombo.model.indexOf(SliceSettings.defaultFormatValue))
        surfaceRadiusField.text = Number(SliceSettings.defaultSurfaceRadiusValue).toFixed(1)
        surfaceFovField.text = Number(SliceSettings.defaultSurfaceFovValue).toFixed(1)
        layerPitchSpin.value = Math.round(SliceSettings.defaultLayerPitchValue * 10)
        layerYawSpin.value = Math.round(SliceSettings.defaultLayerYawValue * 10)
        layerRollSpin.value = Math.round(SliceSettings.defaultLayerRollValue * 10)
        planeAzimuthSpin.value = Math.round(SliceSettings.defaultPlaneAzimuthValue * 10)
        planeElevationSpin.value = Math.round(SliceSettings.defaultPlaneElevationValue * 10)
        planeRollSpin.value = Math.round(SliceSettings.defaultPlaneRollValue * 10)
        planeDistanceSpin.value = Math.round(SliceSettings.defaultPlaneDistanceValue)
        planeHorizontalSpin.value = Math.round(SliceSettings.defaultPlaneHorizontalValue)
        planeVerticalSpin.value = Math.round(SliceSettings.defaultPlaneVerticalValue)
        planeWidthSpin.value = Math.round(SliceSettings.defaultPlaneWidthValue)
        planeHeightSpin.value = Math.round(SliceSettings.defaultPlaneHeightValue)

        selectStartupCodec(SliceSettings.defaultCodecValue)
        frameRateNumSpin.value = SliceSettings.defaultFrameRateNumValue
        frameRateDenSpin.value = SliceSettings.defaultFrameRateDenValue
        frameRatePresetCombo.currentIndex = frameRatePresetIndex(frameRateNumSpin.value, frameRateDenSpin.value)
        preferNtscOutputFrameRatesCheck.checked = SliceSettings.defaultPreferNtscOutputFrameRatesValue
        preferMatroskaCheck.checked = SliceSettings.defaultPreferMatroskaValue
        encodingConfigRow.text = ""
        outputPathConfigRow.text = ""

        encoderThreadsSpin.value = SliceSettings.defaultMaxEncoderThreadsValue
        captureGpuSlotsSpin.value = SliceSettings.defaultCaptureGpuSlotsValue
        imageBufferingThreadsSpin.value = SliceSettings.defaultImageBufferingThreadCountValue
        imageSizeWarningPercentSpin.value = SliceSettings.defaultImageSizeWarningPercentValue
        imageErrorBehaviorCombo.currentIndex = Math.max(0, imageErrorBehaviorCombo.behaviorValues.indexOf(SliceSettings.defaultImageErrorBehaviorValue))

        if (root.controller) {
            codecSettings = root.controller.defaultCodecStartupSettings()
            codecSettingsRevision++
        }
    }

    // Copies the current main-window values into the fields; the current codec's encoding
    // values go to that codec's startup settings.
    function loadRuntimeFields() {
        if (!root.controller) {
            return
        }
        config2DRow.text = root.controller.configuration
        firstOutputDirectoryLocationRow.text = root.controller.outputDirectory
        formatCombo.currentIndex = Math.max(0, formatCombo.model.indexOf(root.controller.mappingMode))
        surfaceRadiusField.text = Number(root.controller.surfaceRadius).toFixed(1)
        surfaceFovField.text = Number(root.controller.surfaceFov).toFixed(1)
        layerPitchSpin.value = Math.round(root.controller.layerPitch * 10)
        layerYawSpin.value = Math.round(root.controller.layerYaw * 10)
        layerRollSpin.value = Math.round(root.controller.layerRoll * 10)
        planeAzimuthSpin.value = Math.round(root.controller.planeAzimuth * 10)
        planeElevationSpin.value = Math.round(root.controller.planeElevation * 10)
        planeRollSpin.value = Math.round(root.controller.planeRoll * 10)
        planeDistanceSpin.value = Math.round(root.controller.planeDistance)
        planeHorizontalSpin.value = Math.round(root.controller.planeHorizontal)
        planeVerticalSpin.value = Math.round(root.controller.planeVertical)
        planeWidthSpin.value = Math.round(root.controller.planeWidth)
        planeHeightSpin.value = Math.round(root.controller.planeHeight)
        selectStartupCodec(root.controller.codec)
        frameRateNumSpin.value = root.controller.frameRateNum
        frameRateDenSpin.value = root.controller.frameRateDen
        frameRatePresetCombo.currentIndex = frameRatePresetIndex(frameRateNumSpin.value, frameRateDenSpin.value)
        encodingConfigRow.text = root.controller.encodingConfig
        outputPathConfigRow.text = root.controller.outputPathConfig
        preferNtscOutputFrameRatesCheck.checked = root.controller.preferNtscOutputFrameRates
        preferMatroskaCheck.checked = root.controller.preferMatroska
        encoderThreadsSpin.value = root.controller.maxEncoderThreads
        captureGpuSlotsSpin.value = root.controller.captureGpuSlots
        imageBufferingThreadsSpin.value = root.controller.imageBufferingThreadCount
        imageSizeWarningPercentSpin.value = root.controller.imageSizeWarningPercent
        imageErrorBehaviorCombo.currentIndex = Math.max(0, imageErrorBehaviorCombo.behaviorValues.indexOf(root.controller.imageErrorBehavior))
        setCodecSettingsFor(root.controller.codec, root.controller.currentCodecStartupSettings())
    }

    function frameRatePresetIndex(num, den) {
        if (num === 1 && den === 30) return 0
        if (num === 1 && den === 60) return 1
        if (num === 1001 && den === 30000) return 2
        if (num === 1001 && den === 60000) return 3
        return 4
    }

    function setFrameRatePreset(index) {
        const presets = [ [1, 30], [1, 60], [1001, 30000], [1001, 60000] ]
        if (index >= 0 && index < presets.length) {
            frameRateNumSpin.value = presets[index][0]
            frameRateDenSpin.value = presets[index][1]
        }
    }

    function decimalSpinText(value, locale) {
        return Number(value / 10).toLocaleString(locale, "f", 1)
    }

    function decimalSpinValue(text, locale) {
        return Math.round(Number.fromLocaleString(locale, text) * 10)
    }

    // Values written to a preset file. The encoding values are the main window's current
    // ones, so a preset restores the encoding it was saved with.
    function currentValues() {
        const values = {
            "Configuration2D": config2DRow.text,
            "Configuration3D": config3DRow.text,
            "FirstLeftInputLocation": firstLeftInputLocationRow.text,
            "FirstRightInputLocation": firstRightInputLocationRow.text,
            "FirstOutputDirectoryLocation": firstOutputDirectoryLocationRow.text,
            "VideoDecodingMode": decodingModeCombo.currentText,
            "Format": formatCombo.currentText,
            "SurfaceRadius": surfaceRadiusField.text,
            "SurfaceFov": surfaceFovField.text,
            "LayerPitch": layerPitchSpin.value / 10,
            "LayerYaw": layerYawSpin.value / 10,
            "LayerRoll": layerRollSpin.value / 10,
            "PlaneAzimuth": planeAzimuthSpin.value / 10,
            "PlaneElevation": planeElevationSpin.value / 10,
            "PlaneRoll": planeRollSpin.value / 10,
            "PlaneDistance": planeDistanceSpin.value,
            "PlaneHorizontal": planeHorizontalSpin.value,
            "PlaneVertical": planeVerticalSpin.value,
            "PlaneWidth": planeWidthSpin.value,
            "PlaneHeight": planeHeightSpin.value,
            "Codec": startupCodecCombo.currentText,
            "FrameRateNum": frameRateNumSpin.value,
            "FrameRateDen": frameRateDenSpin.value,
            "EncodingConfig": encodingConfigRow.text,
            "OutputPathConfig": outputPathConfigRow.text,
            "PreferNtscOutputFrameRates": preferNtscOutputFrameRatesCheck.checked,
            "PreferMatroska": preferMatroskaCheck.checked,
            "MaxEncoderThreads": encoderThreadsSpin.value,
            "CaptureGpuSlots": captureGpuSlotsSpin.value,
            "ImageBufferingThreadCount": imageBufferingThreadsSpin.value,
            "ImageSizeWarningPercent": imageSizeWarningPercentSpin.value,
            "ImageErrorBehavior": imageErrorBehaviorCombo.behaviorValues[imageErrorBehaviorCombo.currentIndex]
        }
        if (root.controller) {
            values["SoftwarePreset"] = root.controller.softwarePreset
            values["NvencPreset"] = root.controller.nvencPreset
            values["LibxTune"] = root.controller.libxTune
            values["NvencTune"] = root.controller.nvencTune
            values["NvencHardwareFrames"] = root.controller.nvencHardwareFrames
            values["CodecProfiles"] = root.controller.codecProfiles
            values["CodecTileWidths"] = root.controller.codecTileWidths
            values["CodecMaxBitrates"] = root.controller.codecMaxBitrates
            values["EncodingBitDepth"] = root.controller.encodingBitDepth
            values["CRF"] = root.controller.crf
            values["CQ"] = root.controller.cq
            values["QScale"] = root.controller.qscale
            values["ParamFile"] = root.controller.parameterFile
            values["UseOnlyIframes"] = root.controller.useOnlyIframes
            values["GopSizeSeconds"] = root.controller.gopSizeSeconds
        }
        return values
    }

    // Shows the values of a loaded preset. The controller applies the preset first, so the
    // codec's encoding values are taken from it.
    function applyValues(values) {
        if (!values || Object.keys(values).length === 0) {
            return
        }
        if (values.Configuration2D !== undefined) config2DRow.text = values.Configuration2D
        if (values.Configuration3D !== undefined) config3DRow.text = values.Configuration3D
        if (values.FirstLeftInputLocation !== undefined) firstLeftInputLocationRow.text = values.FirstLeftInputLocation
        if (values.FirstRightInputLocation !== undefined) firstRightInputLocationRow.text = values.FirstRightInputLocation
        if (values.FirstOutputDirectoryLocation !== undefined) firstOutputDirectoryLocationRow.text = values.FirstOutputDirectoryLocation
        if (values.VideoDecodingMode !== undefined) decodingModeCombo.currentIndex = Math.max(0, decodingModeCombo.model.indexOf(values.VideoDecodingMode))
        if (values.Format !== undefined) formatCombo.currentIndex = Math.max(0, formatCombo.model.indexOf(values.Format))
        if (values.SurfaceRadius !== undefined) surfaceRadiusField.text = values.SurfaceRadius
        if (values.SurfaceFov !== undefined) surfaceFovField.text = values.SurfaceFov
        if (values.LayerPitch !== undefined) layerPitchSpin.value = Math.round(Number(values.LayerPitch) * 10)
        if (values.LayerYaw !== undefined) layerYawSpin.value = Math.round(Number(values.LayerYaw) * 10)
        if (values.LayerRoll !== undefined) layerRollSpin.value = Math.round(Number(values.LayerRoll) * 10)
        if (values.PlaneAzimuth !== undefined) planeAzimuthSpin.value = Math.round(Number(values.PlaneAzimuth) * 10)
        if (values.PlaneElevation !== undefined) planeElevationSpin.value = Math.round(Number(values.PlaneElevation) * 10)
        if (values.PlaneRoll !== undefined) planeRollSpin.value = Math.round(Number(values.PlaneRoll) * 10)
        if (values.PlaneDistance !== undefined) planeDistanceSpin.value = Number(values.PlaneDistance)
        if (values.PlaneHorizontal !== undefined) planeHorizontalSpin.value = Number(values.PlaneHorizontal)
        if (values.PlaneVertical !== undefined) planeVerticalSpin.value = Number(values.PlaneVertical)
        if (values.PlaneWidth !== undefined) planeWidthSpin.value = Number(values.PlaneWidth)
        if (values.PlaneHeight !== undefined) planeHeightSpin.value = Number(values.PlaneHeight)
        if (values.Codec !== undefined) selectStartupCodec(values.Codec)
        if (values.FrameRate !== undefined) { frameRateNumSpin.value = 1; frameRateDenSpin.value = Number(values.FrameRate) }
        if (values.FrameRateNum !== undefined) frameRateNumSpin.value = Number(values.FrameRateNum)
        if (values.FrameRateDen !== undefined) frameRateDenSpin.value = Number(values.FrameRateDen)
        if (values.FrameRate !== undefined || values.FrameRateNum !== undefined || values.FrameRateDen !== undefined) frameRatePresetCombo.currentIndex = frameRatePresetIndex(frameRateNumSpin.value, frameRateDenSpin.value)
        if (values.EncodingConfig !== undefined) encodingConfigRow.text = values.EncodingConfig
        if (values.OutputPathConfig !== undefined) outputPathConfigRow.text = values.OutputPathConfig
        if (values.PreferNtscOutputFrameRates !== undefined) preferNtscOutputFrameRatesCheck.checked = values.PreferNtscOutputFrameRates === true || values.PreferNtscOutputFrameRates === "true" || values.PreferNtscOutputFrameRates === "1"
        if (values.PreferMatroska !== undefined) preferMatroskaCheck.checked = values.PreferMatroska === true || values.PreferMatroska === "true" || values.PreferMatroska === "1"
        if (values.MaxEncoderThreads !== undefined) encoderThreadsSpin.value = Number(values.MaxEncoderThreads)
        if (values.CaptureGpuSlots !== undefined) captureGpuSlotsSpin.value = Number(values.CaptureGpuSlots)
        if (values.ImageBufferingThreadCount !== undefined) imageBufferingThreadsSpin.value = Number(values.ImageBufferingThreadCount)
        if (values.ImageSizeWarningPercent !== undefined) imageSizeWarningPercentSpin.value = Number(values.ImageSizeWarningPercent)
        if (values.ImageErrorBehavior !== undefined) imageErrorBehaviorCombo.currentIndex = Math.max(0, imageErrorBehaviorCombo.behaviorValues.indexOf(values.ImageErrorBehavior))
        if (root.controller) {
            setCodecSettingsFor(root.controller.codec, root.controller.currentCodecStartupSettings())
        }
    }

    // ---- Components -----------------------------------------------------------------

    component SectionHeading: Kirigami.Separator {
        Kirigami.FormData.isSection: true
    }

    component PathRow: RowLayout {
        property alias text: pathField.text
        property alias placeholderText: pathField.placeholderText
        property string buttonIcon: "document-open"
        property string buttonToolTip
        signal browse()

        Layout.fillWidth: true
        spacing: Kirigami.Units.smallSpacing

        TextField {
            id: pathField
            Layout.fillWidth: true
            Layout.minimumWidth: Kirigami.Units.gridUnit * 12
        }
        Button {
            icon.name: parent.buttonIcon
            icon.color: Kirigami.Theme.textColor
            display: AbstractButton.IconOnly
            text: parent.buttonToolTip
            ToolTip.text: parent.buttonToolTip
            ToolTip.visible: hovered
            ToolTip.delay: Kirigami.Units.toolTipDelay
            onClicked: parent.browse()
        }
    }

    component PageScroll: ScrollView {
        clip: true
        contentWidth: availableWidth
    }

    component HintLabel: Label {
        Layout.fillWidth: true
        Layout.maximumWidth: Kirigami.Units.gridUnit * 26
        wrapMode: Text.WordWrap
        font: Kirigami.Theme.smallFont
        opacity: 0.7
    }

    // ---- Dialogs --------------------------------------------------------------------

    FileDialog {
        id: config2DDialog
        parentWindow: root.Window.window
        title: qsTr("Choose mono/2D SGCT configuration")
        currentFolder: app.pathToUrl(app.sliceDataPath("configs"))
        nameFilters: [ qsTr("SGCT JSON configurations (*.json)"), qsTr("All files (*)") ]
        onAccepted: config2DRow.text = app.urlToPath(selectedFile)
    }
    FileDialog {
        id: config3DDialog
        parentWindow: root.Window.window
        title: qsTr("Choose stereo/3D SGCT configuration")
        currentFolder: app.pathToUrl(app.sliceDataPath("configs"))
        nameFilters: [ qsTr("SGCT JSON configurations (*.json)"), qsTr("All files (*)") ]
        onAccepted: config3DRow.text = app.urlToPath(selectedFile)
    }
    FileDialog {
        id: paramFileDialog
        parentWindow: root.Window.window
        title: qsTr("Choose FFmpeg parameter JSON")
        currentFolder: app.pathToUrl(app.sliceDataPath("parameters"))
        nameFilters: [ qsTr("JSON files (*.json)"), qsTr("All files (*)") ]
        onAccepted: codecParamFileRow.text = app.urlToPath(selectedFile)
    }
    FileDialog {
        id: encodingConfigDialog
        parentWindow: root.Window.window
        title: qsTr("Choose encoding config")
        currentFolder: app.pathToUrl(app.sliceDataPath("encodings"))
        nameFilters: [ qsTr("Encoding configs (*.json)"), qsTr("All files (*)") ]
        onAccepted: encodingConfigRow.text = app.urlToPath(selectedFile)
    }
    FileDialog {
        id: outputPathConfigDialog
        parentWindow: root.Window.window
        title: qsTr("Choose output path config")
        currentFolder: app.pathToUrl(app.sliceDataPath("output-paths"))
        nameFilters: [ qsTr("Output path configs (*.json)"), qsTr("All files (*)") ]
        onAccepted: outputPathConfigRow.text = app.urlToPath(selectedFile)
    }
    FolderDialog {
        id: firstLeftInputLocationDialog
        parentWindow: root.Window.window
        title: qsTr("Choose first left/input folder")
        currentFolder: app.pathToUrl(firstLeftInputLocationRow.text.length > 0 ? firstLeftInputLocationRow.text : root.controller.leftInputDialogLocation)
        onAccepted: firstLeftInputLocationRow.text = app.urlToPath(selectedFolder)
    }
    FolderDialog {
        id: firstRightInputLocationDialog
        parentWindow: root.Window.window
        title: qsTr("Choose first right-eye folder")
        currentFolder: app.pathToUrl(firstRightInputLocationRow.text.length > 0 ? firstRightInputLocationRow.text : root.controller.rightInputDialogLocation)
        onAccepted: firstRightInputLocationRow.text = app.urlToPath(selectedFolder)
    }
    FolderDialog {
        id: firstOutputDirectoryLocationDialog
        parentWindow: root.Window.window
        title: qsTr("Choose startup output folder")
        currentFolder: app.pathToUrl(firstOutputDirectoryLocationRow.text.length > 0 ? firstOutputDirectoryLocationRow.text : root.controller.outputDirectoryDialogLocation)
        onAccepted: firstOutputDirectoryLocationRow.text = app.urlToPath(selectedFolder)
    }

    // ---- Content --------------------------------------------------------------------

    contentItem: ColumnLayout {
        spacing: Kirigami.Units.largeSpacing

        // Presets: named snapshots of all values, stored in data/presets.
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Kirigami.Units.largeSpacing
            Layout.rightMargin: Kirigami.Units.largeSpacing
            spacing: Kirigami.Units.smallSpacing

            Label { text: qsTr("Preset:") }
            ComboBox {
                id: presetFileCombo
                Layout.fillWidth: true
                model: root.controller ? root.controller.presetNames : []
            }
            TextField {
                id: presetNameField
                Layout.preferredWidth: Kirigami.Units.gridUnit * 8
                placeholderText: qsTr("Preset name")
                text: presetFileCombo.currentText
            }
            Button {
                text: qsTr("Load")
                icon.name: "document-open"
                icon.color: Kirigami.Theme.textColor
                enabled: root.controller !== null && presetFileCombo.currentText.length > 0
                ToolTip.text: qsTr("Apply the preset to the main window and show its values here")
                ToolTip.visible: hovered
                ToolTip.delay: Kirigami.Units.toolTipDelay
                onClicked: {
                    const values = root.controller.loadPresetValues(presetFileCombo.currentText)
                    root.controller.applyPresetValues(values)
                    root.applyValues(values)
                }
            }
            Button {
                text: qsTr("Save")
                icon.name: "document-save-as"
                icon.color: Kirigami.Theme.textColor
                enabled: root.controller !== null && presetNameField.text.trim().length > 0
                ToolTip.text: qsTr("Save the main window's current values as a preset")
                ToolTip.visible: hovered
                ToolTip.delay: Kirigami.Units.toolTipDelay
                onClicked: {
                    loadRuntimeFields()
                    root.controller.savePresetValues(presetNameField.text, root.currentValues())
                }
            }
        }

        TabBar {
            id: sectionTabs
            Layout.fillWidth: true

            TabButton { text: qsTr("General"); icon.name: "configure"; icon.color: Kirigami.Theme.textColor }
            TabButton { text: qsTr("Mapping"); icon.name: "globe"; icon.color: Kirigami.Theme.textColor }
            TabButton { text: qsTr("Encoding"); icon.name: "video-x-generic"; icon.color: Kirigami.Theme.textColor }
            TabButton { text: qsTr("Codecs"); icon.name: "preferences-desktop-multimedia"; icon.color: Kirigami.Theme.textColor }
            TabButton { text: qsTr("Performance"); icon.name: "speedometer"; icon.color: Kirigami.Theme.textColor }
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: sectionTabs.currentIndex

            // ---- General ----
            PageScroll {
                Kirigami.FormLayout {
                    width: parent.width

                    SectionHeading { Kirigami.FormData.label: qsTr("SGCT configurations") }
                    PathRow {
                        id: config2DRow
                        Kirigami.FormData.label: qsTr("Mono / 2D:")
                        buttonToolTip: qsTr("Browse 2D configuration…")
                        onBrowse: config2DDialog.open()
                    }
                    PathRow {
                        id: config3DRow
                        Kirigami.FormData.label: qsTr("Stereo / 3D:")
                        buttonToolTip: qsTr("Browse 3D configuration…")
                        onBrowse: config3DDialog.open()
                    }

                    SectionHeading { Kirigami.FormData.label: qsTr("Startup folders") }
                    PathRow {
                        id: firstLeftInputLocationRow
                        Kirigami.FormData.label: qsTr("Left / input:")
                        buttonIcon: "folder-open"
                        buttonToolTip: qsTr("Browse left/input folder…")
                        placeholderText: qsTr("Last used folder")
                        onBrowse: firstLeftInputLocationDialog.open()
                    }
                    PathRow {
                        id: firstRightInputLocationRow
                        Kirigami.FormData.label: qsTr("Right eye:")
                        buttonIcon: "folder-open"
                        buttonToolTip: qsTr("Browse right-eye folder…")
                        placeholderText: qsTr("Last used folder")
                        onBrowse: firstRightInputLocationDialog.open()
                    }
                    PathRow {
                        id: firstOutputDirectoryLocationRow
                        Kirigami.FormData.label: qsTr("Output:")
                        buttonIcon: "folder-open"
                        buttonToolTip: qsTr("Browse output folder…")
                        placeholderText: qsTr("Movies/C-Slice")
                        onBrowse: firstOutputDirectoryLocationDialog.open()
                    }
                    PathRow {
                        id: outputPathConfigRow
                        Kirigami.FormData.label: qsTr("Output path config:")
                        placeholderText: qsTr("None (<output directory>/<output>)")
                        buttonToolTip: qsTr("Browse output path configs…")
                        onBrowse: outputPathConfigDialog.open()
                    }
                    HintLabel {
                        text: qsTr("Sets the folder and file name suffix of SGCT window outputs.")
                    }

                    SectionHeading { Kirigami.FormData.label: qsTr("Video input") }
                    ComboBox {
                        id: decodingModeCombo
                        Kirigami.FormData.label: qsTr("Decoding mode:")
                        model: [ qsTr("Software"), qsTr("Hardware"), qsTr("Hybrid") ]
                        ToolTip.text: qsTr("Software uses software rendering (most compatible). Hardware uses hardware decoding. Hybrid uses hardware for left eye and software for right eye.")
                        ToolTip.visible: hovered
                        ToolTip.delay: Kirigami.Units.toolTipDelay
                    }
                    SpinBox {
                        id: inputFrameRateToleranceSpin
                        Kirigami.FormData.label: qsTr("Frame rate tolerance:")
                        from: 1
                        to: 200
                        stepSize: 1
                        editable: true
                        textFromValue: function(value, locale) { return Number(value / 100).toLocaleString(locale, "f", 2) }
                        valueFromText: function(text, locale) { return Math.round(Number.fromLocaleString(locale, text) * 100) }
                        ToolTip.text: qsTr("Tolerance in fps for matching detected frame rates to standard presets (30, 60, 29.97, 59.94). Higher values match more frame rates.")
                        ToolTip.visible: hovered
                        ToolTip.delay: Kirigami.Units.toolTipDelay
                    }

                    SectionHeading { Kirigami.FormData.label: qsTr("After slicing") }
                    CheckBox {
                        id: openCOpyCheck
                        text: qsTr("Open outputs in C-Opy")
                        ToolTip.text: qsTr("Every finished slice writes <name>.c-opy.json to the output folder. When checked, it is also opened in C-Opy to copy each output to its machines.")
                        ToolTip.visible: hovered
                        ToolTip.delay: Kirigami.Units.toolTipDelay
                    }
                }
            }

            // ---- Mapping ----
            PageScroll {
                Kirigami.FormLayout {
                    width: parent.width

                    SectionHeading { Kirigami.FormData.label: qsTr("Surface") }
                    ComboBox {
                        id: formatCombo
                        Kirigami.FormData.label: qsTr("Map onto:")
                        model: [ "Dome", "Sphere EQR", "Sphere EAC", "Plane", "Flat" ]
                    }
                    TextField {
                        id: surfaceRadiusField
                        Kirigami.FormData.label: qsTr("Dome/sphere radius (cm):")
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                    }
                    TextField {
                        id: surfaceFovField
                        Kirigami.FormData.label: qsTr("Dome FOV (deg):")
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                    }

                    SectionHeading { Kirigami.FormData.label: qsTr("Dome / sphere layer") }
                    SpinBox { id: layerPitchSpin; Kirigami.FormData.label: qsTr("Pitch (deg):"); from: -3600; to: 3600; editable: true; textFromValue: root.decimalSpinText; valueFromText: root.decimalSpinValue }
                    SpinBox { id: layerYawSpin; Kirigami.FormData.label: qsTr("Yaw (deg):"); from: -3600; to: 3600; editable: true; textFromValue: root.decimalSpinText; valueFromText: root.decimalSpinValue }
                    SpinBox { id: layerRollSpin; Kirigami.FormData.label: qsTr("Roll (deg):"); from: -3600; to: 3600; editable: true; textFromValue: root.decimalSpinText; valueFromText: root.decimalSpinValue }

                    SectionHeading { Kirigami.FormData.label: qsTr("Plane") }
                    RowLayout {
                        Kirigami.FormData.label: qsTr("Orientation (deg):")
                        SpinBox { id: planeAzimuthSpin; from: -3600; to: 3600; editable: true; textFromValue: root.decimalSpinText; valueFromText: root.decimalSpinValue; ToolTip.text: qsTr("Azimuth"); ToolTip.visible: hovered }
                        SpinBox { id: planeElevationSpin; from: -1800; to: 1800; editable: true; textFromValue: root.decimalSpinText; valueFromText: root.decimalSpinValue; ToolTip.text: qsTr("Elevation"); ToolTip.visible: hovered }
                        SpinBox { id: planeRollSpin; from: -3600; to: 3600; editable: true; textFromValue: root.decimalSpinText; valueFromText: root.decimalSpinValue; ToolTip.text: qsTr("Roll"); ToolTip.visible: hovered }
                    }
                    HintLabel { text: qsTr("Azimuth, elevation, roll") }
                    RowLayout {
                        Kirigami.FormData.label: qsTr("Position (cm):")
                        SpinBox { id: planeDistanceSpin; from: 1; to: 100000; editable: true; ToolTip.text: qsTr("Distance"); ToolTip.visible: hovered }
                        SpinBox { id: planeHorizontalSpin; from: -100000; to: 100000; editable: true; ToolTip.text: qsTr("Horizontal"); ToolTip.visible: hovered }
                        SpinBox { id: planeVerticalSpin; from: -100000; to: 100000; editable: true; ToolTip.text: qsTr("Vertical"); ToolTip.visible: hovered }
                    }
                    HintLabel { text: qsTr("Distance, horizontal, vertical") }
                    RowLayout {
                        Kirigami.FormData.label: qsTr("Size (cm):")
                        SpinBox { id: planeWidthSpin; from: 0; to: 100000; editable: true; ToolTip.text: qsTr("Width"); ToolTip.visible: hovered }
                        SpinBox { id: planeHeightSpin; from: 0; to: 100000; editable: true; ToolTip.text: qsTr("Height"); ToolTip.visible: hovered }
                    }
                    HintLabel { text: qsTr("Width, height; 0 uses the surface-radius default") }
                }
            }

            // ---- Encoding ----
            PageScroll {
                Kirigami.FormLayout {
                    width: parent.width

                    SectionHeading { Kirigami.FormData.label: qsTr("Output") }
                    RowLayout {
                        Kirigami.FormData.label: qsTr("Startup codec:")
                        ComboBox {
                            id: startupCodecCombo
                            model: root.codecModel()
                        }
                        Button {
                            text: qsTr("Codec settings…")
                            icon.name: "preferences-desktop-multimedia"
                            icon.color: Kirigami.Theme.textColor
                            onClicked: {
                                codecPageCombo.currentIndex = startupCodecCombo.currentIndex
                                sectionTabs.currentIndex = 3
                            }
                        }
                    }
                    HintLabel {
                        text: qsTr("Quality, preset, profile and the other encoding values are set per codec on the Codecs page. A codec gets them when C-Slice starts with it and when it is picked in the Encoding section.")
                    }
                    CheckBox {
                        id: preferMatroskaCheck
                        Kirigami.FormData.label: qsTr("Container:")
                        text: qsTr("Prefer Matroska (*.mkv)")
                    }

                    SectionHeading { Kirigami.FormData.label: qsTr("Frame rate") }
                    RowLayout {
                        Kirigami.FormData.label: qsTr("Output frame rate:")
                        ComboBox {
                            id: frameRatePresetCombo
                            model: [ "30", "60", "29.97", "59.94", qsTr("Custom") ]
                            onActivated: setFrameRatePreset(currentIndex)
                        }
                        SpinBox { id: frameRateNumSpin; visible: frameRatePresetCombo.currentIndex === 4; from: 1; to: 100000 }
                        Label { text: "/"; visible: frameRatePresetCombo.currentIndex === 4 }
                        SpinBox { id: frameRateDenSpin; visible: frameRatePresetCombo.currentIndex === 4; from: 1; to: 100000 }
                    }
                    CheckBox {
                        id: preferNtscOutputFrameRatesCheck
                        text: qsTr("Prefer NTSC rates (29.97 / 59.94) for 30 / 60 fps input")
                    }

                    SectionHeading { Kirigami.FormData.label: qsTr("Per-output encodings") }
                    PathRow {
                        id: encodingConfigRow
                        Kirigami.FormData.label: qsTr("Encoding config:")
                        placeholderText: qsTr("None (same encoding for all outputs)")
                        buttonToolTip: qsTr("Browse encoding configs…")
                        onBrowse: encodingConfigDialog.open()
                    }
                    HintLabel {
                        text: qsTr("Assigns named encodings to SGCT windows. Values an encoding does not set come from its codec's settings.")
                    }
                }
            }

            // ---- Codecs ----
            PageScroll {
                Kirigami.FormLayout {
                    width: parent.width

                    RowLayout {
                        Kirigami.FormData.label: qsTr("Codec:")
                        ComboBox {
                            id: codecPageCombo
                            model: root.codecModel()
                            // Deferred so the field models of the new codec are in place first.
                            onCurrentTextChanged: Qt.callLater(root.loadCodecFields)
                        }
                        Button {
                            icon.name: "edit-undo"
                            icon.color: Kirigami.Theme.textColor
                            text: qsTr("Defaults")
                            enabled: root.controller !== null
                            ToolTip.text: qsTr("Restore the built-in settings of this codec")
                            ToolTip.visible: hovered
                            ToolTip.delay: Kirigami.Units.toolTipDelay
                            onClicked: {
                                root.setCodecSettingsFor(root.editedCodec, root.controller.defaultCodecStartupSettings()[root.editedCodec])
                                root.loadCodecFields()
                            }
                        }
                        Button {
                            icon.name: "go-down"
                            icon.color: Kirigami.Theme.textColor
                            text: qsTr("Use current")
                            enabled: root.controller !== null && root.controller.codec === root.editedCodec
                            ToolTip.text: qsTr("Take the values of the Encoding section in the main window")
                            ToolTip.visible: hovered
                            ToolTip.delay: Kirigami.Units.toolTipDelay
                            onClicked: {
                                root.setCodecSettingsFor(root.editedCodec, root.controller.currentCodecStartupSettings())
                                root.loadCodecFields()
                            }
                        }
                    }

                    HintLabel {
                        visible: text.length > 0
                        text: root.editedSettings.notes !== undefined ? root.editedSettings.notes : ""
                    }

                    SectionHeading { Kirigami.FormData.label: qsTr("Encoder") }
                    ComboBox {
                        id: codecPresetCombo
                        Kirigami.FormData.label: qsTr("Preset:")
                        visible: root.hasCodecField("preset")
                        model: root.presetModel(root.editedCodec)
                        onActivated: root.setCodecField("preset", currentText)
                    }
                    ComboBox {
                        id: codecTuneCombo
                        Kirigami.FormData.label: qsTr("Tune:")
                        visible: root.hasCodecField("tune")
                        model: root.tuneModel(root.editedCodec)
                        onActivated: root.setCodecField("tune", currentText)
                    }
                    CheckBox {
                        id: codecNvencHardwareFramesCheck
                        Kirigami.FormData.label: qsTr("NVENC pipeline:")
                        visible: root.hasCodecField("nvencHardwareFrames")
                        text: qsTr("Use CUDA hardware frames")
                        ToolTip.text: qsTr("Uploads frames to CUDA hardware frames before NVENC encoding when FFmpeg CUDA support is available.")
                        ToolTip.visible: hovered
                        ToolTip.delay: Kirigami.Units.toolTipDelay
                        onToggled: root.setCodecField("nvencHardwareFrames", checked)
                    }
                    Label {
                        visible: !codecPresetCombo.visible && !codecTuneCombo.visible && !codecNvencHardwareFramesCheck.visible
                        text: qsTr("No encoder options")
                        opacity: 0.6
                    }

                    SectionHeading { Kirigami.FormData.label: qsTr("Quality") }
                    RowLayout {
                        Kirigami.FormData.label: root.qualityLabel(root.editedCodec)
                        visible: root.hasCodecField("quality")
                        SpinBox {
                            id: codecQualitySpin
                            editable: true
                            from: root.controller ? root.controller.qualityRangeForCodec(root.editedCodec).min : 0
                            to: root.controller ? root.controller.qualityRangeForCodec(root.editedCodec).max : 51
                            onValueModified: root.setCodecField("quality", value)
                        }
                    }
                    HintLabel {
                        visible: root.hasCodecField("quality")
                        text: root.qualityHint(root.editedCodec)
                    }
                    RowLayout {
                        Kirigami.FormData.label: qsTr("Max data rate:")
                        visible: root.hasCodecField("maxBitrateMBps")
                        SpinBox {
                            id: codecMaxBitrateSpin
                            editable: true
                            from: 0
                            to: 100000
                            stepSize: 10
                            onValueModified: root.setCodecField("maxBitrateMBps", value)
                        }
                        Label { text: qsTr("MB/s") }
                    }
                    HintLabel {
                        visible: root.hasCodecField("maxBitrateMBps")
                        text: qsTr("Frames larger than this rate allows at the output frame rate are encoded again at QP +3, +6, ... (at most 63) until they fit; frames under the cap are not changed. MB is 1,000,000 bytes. 0 is no cap.")
                    }
                    ComboBox {
                        id: codecBitDepthCombo
                        Kirigami.FormData.label: qsTr("Bit depth:")
                        visible: root.hasCodecField("bitDepth")
                        model: root.bitDepthModel(root.editedCodec).map(function(depth) { return depth + "-bit" })
                        onActivated: root.setCodecField("bitDepth", root.bitDepthModel(root.editedCodec)[currentIndex])
                    }
                    ComboBox {
                        id: codecProfileCombo
                        Kirigami.FormData.label: root.profileLabel(root.editedCodec)
                        visible: root.hasCodecField("profile")
                        model: root.controller ? root.controller.codecProfilesForCodec(root.editedCodec) : []
                        onActivated: root.setCodecField("profile", currentText)
                        ToolTip.text: qsTr("ProRes: 4444 profiles encode 4:4:4, the others 4:2:2. APV: chroma format; with the bit depth it gives the APV profile (422-10, 444-12, ...). HAP: hap_q is higher quality, hap_alpha keeps alpha.")
                        ToolTip.visible: hovered
                        ToolTip.delay: Kirigami.Units.toolTipDelay
                    }
                    ComboBox {
                        id: codecTileWidthCombo
                        Kirigami.FormData.label: qsTr("Tile width:")
                        visible: root.hasCodecField("tileWidth")
                        model: root.controller ? root.controller.tileWidthsForCodec(root.editedCodec) : []
                        onActivated: root.setCodecField("tileWidth", currentText)
                        ToolTip.text: qsTr("APV tile width in pixels; the tile height is chosen for each output resolution, splitting the frame height evenly with tiles close to square. auto picks the whole tile size for the fastest decoding with the Vulkan GPU decoder.")
                        ToolTip.visible: hovered
                        ToolTip.delay: Kirigami.Units.toolTipDelay
                    }
                    Label {
                        visible: !root.hasCodecField("quality") && !codecBitDepthCombo.visible && !codecProfileCombo.visible && !codecTileWidthCombo.visible
                        text: qsTr("No quality options")
                        opacity: 0.6
                    }

                    SectionHeading {
                        Kirigami.FormData.label: qsTr("Keyframes")
                        visible: root.hasCodecField("gopSizeSeconds")
                    }
                    RowLayout {
                        Kirigami.FormData.label: qsTr("GOP size:")
                        visible: root.hasCodecField("gopSizeSeconds")
                        SpinBox {
                            id: codecGopSizeSpin
                            enabled: !codecUseOnlyIframesCheck.checked
                            from: 1     // 0.1 seconds
                            to: 100     // 10.0 seconds
                            editable: true
                            textFromValue: root.decimalSpinText
                            valueFromText: root.decimalSpinValue
                            onValueModified: root.setCodecField("gopSizeSeconds", value / 10)
                            ToolTip.text: qsTr("GOP duration in seconds. A higher value lowers the file size but makes seeking and decoding slower. A too low value might cause micro stuttering.")
                            ToolTip.visible: hovered
                            ToolTip.delay: Kirigami.Units.toolTipDelay
                        }
                        Label { text: qsTr("seconds") }
                        CheckBox {
                            id: codecUseOnlyIframesCheck
                            text: qsTr("Use only I-frames")
                            onToggled: root.setCodecField("useOnlyIframes", checked)
                        }
                    }

                    SectionHeading {
                        Kirigami.FormData.label: qsTr("FFmpeg")
                        visible: root.hasCodecField("parameterFile")
                    }
                    PathRow {
                        id: codecParamFileRow
                        Kirigami.FormData.label: qsTr("Parameter file:")
                        visible: root.hasCodecField("parameterFile")
                        placeholderText: qsTr("None")
                        buttonIcon: "configure"
                        buttonToolTip: qsTr("Browse parameter files…")
                        onBrowse: paramFileDialog.open()
                    }

                    Item { Kirigami.FormData.isSection: true }
                    HintLabel {
                        text: root.controller ? qsTr("Stored in %1").arg(root.controller.codecStartupSettingsPath()) : ""
                    }
                }
            }

            // ---- Performance ----
            PageScroll {
                Kirigami.FormLayout {
                    width: parent.width

                    SectionHeading { Kirigami.FormData.label: qsTr("Threads") }
                    SpinBox {
                        id: encoderThreadsSpin
                        Kirigami.FormData.label: qsTr("Encoder threads:")
                        from: 1
                        to: 128
                    }
                    SpinBox {
                        id: imageBufferingThreadsSpin
                        Kirigami.FormData.label: qsTr("Loading threads:")
                        from: 1
                        to: 64
                    }
                    SpinBox {
                        id: captureGpuSlotsSpin
                        Kirigami.FormData.label: qsTr("Capture GPU slots:")
                        from: 1
                        to: 128
                        ToolTip.text: qsTr("GPU readback slots for capture.")
                        ToolTip.visible: hovered
                        ToolTip.delay: Kirigami.Units.toolTipDelay
                    }

                    SectionHeading { Kirigami.FormData.label: qsTr("Image checks") }
                    SpinBox {
                        id: imageSizeWarningPercentSpin
                        Kirigami.FormData.label: qsTr("Size warning (%):")
                        from: 0
                        to: 100
                        ToolTip.text: qsTr("Warn when a verified image file is this percentage smaller than a neighboring image file. 0 disables the warning.")
                        ToolTip.visible: hovered
                        ToolTip.delay: Kirigami.Units.toolTipDelay
                    }
                    ComboBox {
                        id: imageErrorBehaviorCombo
                        Kirigami.FormData.label: qsTr("Image errors:")
                        property var behaviorValues: [ "Abort", "Pause", "Continue" ]
                        model: [ qsTr("Abort on image error"), qsTr("Pause on image error"), qsTr("Continue on image error") ]
                    }
                }
            }
        }
    }

    // Shows the startup settings of the codec chosen on the Codecs page.
    function loadCodecFields() {
        const values = editedSettings
        const codec = editedCodec
        if (values.preset !== undefined) {
            codecPresetCombo.currentIndex = Math.max(0, presetModel(codec).indexOf(values.preset))
        }
        if (values.tune !== undefined) {
            codecTuneCombo.currentIndex = Math.max(0, tuneModel(codec).indexOf(values.tune))
        }
        if (values.nvencHardwareFrames !== undefined) {
            codecNvencHardwareFramesCheck.checked = values.nvencHardwareFrames
        }
        if (values.quality !== undefined) {
            codecQualitySpin.value = values.quality
        }
        if (values.maxBitrateMBps !== undefined) {
            codecMaxBitrateSpin.value = values.maxBitrateMBps
        }
        if (values.bitDepth !== undefined) {
            codecBitDepthCombo.currentIndex = Math.max(0, bitDepthModel(codec).indexOf(values.bitDepth))
        }
        if (values.profile !== undefined && root.controller) {
            codecProfileCombo.currentIndex = Math.max(0, root.controller.codecProfilesForCodec(codec).indexOf(values.profile))
        }
        if (values.tileWidth !== undefined && root.controller) {
            codecTileWidthCombo.currentIndex = Math.max(0, root.controller.tileWidthsForCodec(codec).indexOf(values.tileWidth))
        }
        if (values.gopSizeSeconds !== undefined) {
            codecGopSizeSpin.value = Math.round(values.gopSizeSeconds * 10)
        }
        if (values.useOnlyIframes !== undefined) {
            codecUseOnlyIframesCheck.checked = values.useOnlyIframes
        }
        codecParamFileRow.text = values.parameterFile !== undefined ? values.parameterFile : ""
    }

    onCodecSettingsRevisionChanged: Qt.callLater(loadCodecFields)

    Connections {
        target: codecParamFileRow
        function onTextChanged() {
            if (root.hasCodecField("parameterFile") && root.editedSettings.parameterFile !== codecParamFileRow.text) {
                root.setCodecField("parameterFile", codecParamFileRow.text)
            }
        }
    }

    footer: Pane {
        Kirigami.Theme.colorSet: Kirigami.Theme.Header
        Kirigami.Theme.inherit: false
        implicitHeight: footerLayout.implicitHeight + topPadding + bottomPadding

        RowLayout {
            id: footerLayout

            anchors.fill: parent
            spacing: Kirigami.Units.smallSpacing

            Button {
                text: qsTr("Reload Saved")
                icon.name: "document-open-recent"
                icon.color: Kirigami.Theme.textColor
                ToolTip.text: qsTr("Discard changes and show the saved startup values")
                ToolTip.visible: hovered
                ToolTip.delay: Kirigami.Units.toolTipDelay
                onClicked: {
                    SliceSettings.load()
                    root.loadFields()
                }
            }
            Button {
                text: qsTr("Defaults")
                icon.name: "edit-undo"
                icon.color: Kirigami.Theme.textColor
                ToolTip.text: qsTr("Show the built-in defaults, including every codec's settings. Nothing is saved until Save.")
                ToolTip.visible: hovered
                ToolTip.delay: Kirigami.Units.toolTipDelay
                onClicked: root.setDefaults()
            }
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Save Startup Values")
                icon.name: "document-save"
                icon.color: Kirigami.Theme.textColor
                onClicked: {
                    root.storeFields()
                    SliceSettings.save()
                    if (root.controller) {
                        root.controller.saveCodecStartupSettings(root.codecSettings)
                        root.controller.applyApplicationSettings()
                    }
                }
            }
            Button {
                text: qsTr("Close")
                icon.name: "dialog-close"
                icon.color: Kirigami.Theme.textColor
                onClicked: root.close()
            }
        }
    }
}
