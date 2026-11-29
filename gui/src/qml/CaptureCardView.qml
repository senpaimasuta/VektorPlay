// VektorPlay: show a capture card (HDMI -> USB/PCIe, e.g. Elgato, AVerMedia, generic UVC)
// fed by the console's HDMI output. Lowest possible latency, up to the card's native
// resolution / frame rate (4K60, 1440p120, 1080p60 ...), with audio monitoring,
// screenshots and recording.
import QtCore
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Controls.Material
import QtMultimedia
import org.streetpea.chiaking

import "controls" as C

Rectangle {
    id: view
    color: "black"
    focus: true

    // ---------- persisted choices ----------
    Settings {
        id: store
        category: "captureCard"
        property string videoDeviceId: ""
        property string formatKey: ""
        property string audioDeviceId: "__auto__"
        property real volume: 1.0
    }

    MediaDevices { id: devices }

    property var videoInputs: devices.videoInputs
    property var audioInputs: devices.audioInputs
    property var currentDevice: pickVideoDevice()
    property var formats: sortedFormats(currentDevice)
    property var currentFormat: pickFormat()
    property var currentAudio: pickAudioDevice()
    property string statusText: ""
    property bool uiVisible: true
    property bool recording: recorder.recorderState === MediaRecorder.RecordingState

    function deviceId(d) { return d ? String(d.id) : ""; }

    function pickVideoDevice() {
        if (!videoInputs || videoInputs.length === 0)
            return null;
        for (let i = 0; i < videoInputs.length; i++)
            if (deviceId(videoInputs[i]) === store.videoDeviceId)
                return videoInputs[i];
        // Prefer something that looks like a capture card over a webcam.
        const hints = /capture|hdmi|elgato|avermedia|live gamer|cam link|usb video|uvc|game ?capture|magewell|razer ripsaw|genki|ezcap|mirabox/i;
        for (let i = 0; i < videoInputs.length; i++)
            if (hints.test(videoInputs[i].description))
                return videoInputs[i];
        return videoInputs[0];
    }

    function formatKey(f) {
        return f ? (f.resolution.width + "x" + f.resolution.height + "@" + Math.round(f.maxFrameRate) + "#" + f.pixelFormat) : "";
    }

    function formatLabel(f) {
        if (!f)
            return "";
        return f.resolution.width + "×" + f.resolution.height + "  @ " + Math.round(f.maxFrameRate) + " fps";
    }

    function sortedFormats(dev) {
        if (!dev)
            return [];
        const list = [];
        const seen = {};
        const all = dev.videoFormats;
        for (let i = 0; i < all.length; i++) {
            const label = formatLabel(all[i]);
            if (seen[label])
                continue; // same mode in several pixel formats: keep the first (driver preferred)
            seen[label] = true;
            list.push(all[i]);
        }
        list.sort((a, b) => {
            const pa = a.resolution.width * a.resolution.height, pb = b.resolution.width * b.resolution.height;
            if (pa !== pb)
                return pb - pa;
            return b.maxFrameRate - a.maxFrameRate;
        });
        return list;
    }

    function pickFormat() {
        if (formats.length === 0)
            return null;
        for (let i = 0; i < formats.length; i++)
            if (formatKey(formats[i]) === store.formatKey)
                return formats[i];
        // Best mode with >= 59 fps, else the highest resolution.
        for (let i = 0; i < formats.length; i++)
            if (formats[i].maxFrameRate >= 59)
                return formats[i];
        return formats[0];
    }

    function pickAudioDevice() {
        if (!audioInputs || audioInputs.length === 0 || store.audioDeviceId === "__none__")
            return null;
        for (let i = 0; i < audioInputs.length; i++)
            if (deviceId(audioInputs[i]) === store.audioDeviceId)
                return audioInputs[i];
        // Auto: the card's own audio interface (shares a word with the video device name).
        // Never fall back to a microphone, that would echo the room into the speakers.
        const hints = /capture|hdmi|elgato|avermedia|live gamer|cam link|usb video|digital audio interface|game ?capture|magewell|genki|ezcap|mirabox/i;
        const words = currentDevice ? currentDevice.description.toLowerCase().split(/[^a-z0-9]+/).filter(w => w.length > 3) : [];
        for (let i = 0; i < audioInputs.length; i++) {
            const d = audioInputs[i].description.toLowerCase();
            if (words.some(w => d.indexOf(w) >= 0))
                return audioInputs[i];
        }
        for (let i = 0; i < audioInputs.length; i++)
            if (hints.test(audioInputs[i].description))
                return audioInputs[i];
        return null;
    }

    function showStatus(text) {
        statusText = text;
        statusTimer.restart();
    }

    function indexOfDevice(list, dev) {
        if (!dev || !list)
            return -1;
        for (let i = 0; i < list.length; i++)
            if (deviceId(list[i]) === deviceId(dev))
                return i;
        return -1;
    }

    function indexOfFormat(f) {
        for (let i = 0; i < formats.length; i++)
            if (formatKey(formats[i]) === formatKey(f))
                return i;
        return -1;
    }

    // Local file path (no file:// prefix) inside a standard folder such as Pictures or Videos.
    function localPath(location, fileName) {
        let p = decodeURIComponent(StandardPaths.writableLocation(location).toString().replace(/^file:\/\//, ""));
        if (/^\/[A-Za-z]:/.test(p))
            p = p.substring(1); // "/C:/Users/..." -> "C:/Users/..."
        return p + "/" + fileName;
    }

    function timestamp() {
        return Qt.formatDateTime(new Date(), "yyyyMMdd_hhmmss");
    }

    function takeScreenshot() {
        if (!camera.active)
            return;
        imageCapture.captureToFile(localPath(StandardPaths.PicturesLocation, Qt.application.name + "_" + timestamp() + ".png"));
    }

    function toggleRecording() {
        if (!camera.active)
            return;
        if (recording) {
            recorder.stop();
            return;
        }
        recorder.outputLocation = StandardPaths.writableLocation(StandardPaths.MoviesLocation) + "/" + Qt.application.name + "_" + timestamp() + ".mp4";
        recorder.record();
    }

    function toggleFullscreen() {
        if (Chiaki.window.visibility === Window.FullScreen)
            Chiaki.window.showNormal();
        else
            Chiaki.window.showFullScreen();
    }

    function close() {
        if (recording)
            recorder.stop();
        camera.active = false;
        root.closeCaptureCardView();
    }

    function poke() {
        uiVisible = true;
        hideTimer.restart();
    }

    Component.onCompleted: { forceActiveFocus(); poke(); }
    StackView.onActivated: forceActiveFocus()

    Keys.onEscapePressed: close()
    Keys.onBackPressed: close()
    Keys.onPressed: (event) => {
        poke();
        switch (event.key) {
        case Qt.Key_F11:
        case Qt.Key_F:
            toggleFullscreen(); event.accepted = true; break;
        case Qt.Key_S:
        case Qt.Key_F12:
            takeScreenshot(); event.accepted = true; break;
        case Qt.Key_R:
            toggleRecording(); event.accepted = true; break;
        case Qt.Key_H:
            uiVisible = !uiVisible; event.accepted = true; break;
        }
    }

    // ---------- media pipeline ----------
    CaptureSession {
        id: session
        camera: Camera {
            id: camera
            active: view.currentDevice !== null
            cameraDevice: view.currentDevice ? view.currentDevice : devices.defaultVideoInput
            onErrorOccurred: (error, errorString) => view.showStatus(qsTr("Capture card error: %1").arg(errorString)
                + "\n" + qsTr("Close other apps that use the card (OBS, Discord, camera app) and check Windows Settings > Privacy > Camera > allow desktop apps."))
        }
        audioInput: view.currentAudio ? audioIn : null
        audioOutput: view.currentAudio ? audioOut : null
        videoOutput: videoOutput
        imageCapture: ImageCapture {
            id: imageCapture
            onImageSaved: (id, path) => view.showStatus(qsTr("Screenshot saved: %1").arg(path))
            onErrorOccurred: (id, error, message) => view.showStatus(qsTr("Screenshot failed: %1").arg(message))
        }
        recorder: MediaRecorder {
            id: recorder
            quality: MediaRecorder.VeryHighQuality
            encodingMode: MediaRecorder.ConstantQualityEncoding
            mediaFormat {
                fileFormat: MediaFormat.MPEG4
                videoCodec: MediaFormat.VideoCodec.H264
                audioCodec: MediaFormat.AudioCodec.AAC
            }
            onRecorderStateChanged: {
                if (recorderState === MediaRecorder.RecordingState)
                    view.showStatus(qsTr("Recording..."));
                else if (recorderState === MediaRecorder.StoppedState && actualLocation.toString() !== "")
                    view.showStatus(qsTr("Recording saved: %1").arg(decodeURIComponent(actualLocation.toString().replace(/^file:\/\/\/?/, ""))));
            }
            onErrorOccurred: (error, errorString) => view.showStatus(qsTr("Recording failed: %1").arg(errorString))
        }
    }

    Binding { target: camera; property: "cameraFormat"; value: view.currentFormat; when: view.currentFormat !== null }

    AudioInput { id: audioIn; device: view.currentAudio ? view.currentAudio : devices.defaultAudioInput; volume: 1.0 }
    AudioOutput { id: audioOut; volume: volumeSlider.value; muted: volumeSlider.value <= 0.001 }

    VideoOutput {
        id: videoOutput
        anchors.fill: parent
        fillMode: VideoOutput.PreserveAspectFit
    }

    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        cursorShape: view.uiVisible ? Qt.ArrowCursor : Qt.BlankCursor
        onPositionChanged: view.poke()
        onClicked: { view.poke(); view.forceActiveFocus(); }
        onDoubleClicked: view.toggleFullscreen()
    }

    // ---------- empty state ----------
    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - 80, 900)
        spacing: 18
        visible: !view.currentDevice

        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: 34
            font.bold: true
            text: qsTr("No capture card found")
        }
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            opacity: 0.8
            text: qsTr("Connect the PS5 HDMI output to your capture card's HDMI IN and the card to this PC (USB 3.0 or PCIe). It appears here automatically.")
                  + "\n\n" + qsTr("Tip: in PS5 Settings > System > HDMI, turn off \"Enable HDCP\", otherwise the card shows a black picture.")
        }
        C.Button {
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("Back")
            onClicked: view.close()
        }
    }

    // ---------- toolbar ----------
    Rectangle {
        id: toolbar
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: bar.implicitHeight + 24
        color: "#CC0B0F2E"
        opacity: view.uiVisible ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }

        HoverHandler { onHoveredChanged: if (hovered) { view.poke(); hideTimer.stop(); } else hideTimer.restart() }

        RowLayout {
            id: bar
            anchors { fill: parent; margins: 12 }
            spacing: 12

            Button {
                flat: true
                text: "←  " + qsTr("Back")
                focusPolicy: Qt.NoFocus
                onClicked: view.close()
            }

            Label { text: qsTr("Capture card:"); visible: view.videoInputs.length > 0 }
            ComboBox {
                id: deviceBox
                Layout.preferredWidth: 300
                visible: view.videoInputs.length > 0
                focusPolicy: Qt.NoFocus
                model: view.videoInputs.map(d => d.description)
                currentIndex: view.indexOfDevice(view.videoInputs, view.currentDevice)
                onActivated: (i) => { store.videoDeviceId = view.deviceId(view.videoInputs[i]); store.formatKey = ""; store.audioDeviceId = "__auto__"; }
            }

            ComboBox {
                id: formatBox
                Layout.preferredWidth: 260
                visible: view.formats.length > 0
                focusPolicy: Qt.NoFocus
                model: view.formats.map(f => view.formatLabel(f))
                currentIndex: view.indexOfFormat(view.currentFormat)
                onActivated: (i) => store.formatKey = view.formatKey(view.formats[i])
            }

            Label { text: qsTr("Audio:"); visible: view.currentDevice !== null }
            ComboBox {
                id: audioBox
                visible: view.currentDevice !== null
                Layout.preferredWidth: 260
                focusPolicy: Qt.NoFocus
                model: [qsTr("No audio")].concat(view.audioInputs.map(a => a.description))
                currentIndex: view.currentAudio ? view.indexOfDevice(view.audioInputs, view.currentAudio) + 1 : 0
                onActivated: (i) => store.audioDeviceId = (i === 0 ? "__none__" : view.deviceId(view.audioInputs[i - 1]))
            }
            Slider {
                id: volumeSlider
                visible: view.currentDevice !== null
                Layout.preferredWidth: 120
                from: 0; to: 1
                value: store.volume
                focusPolicy: Qt.NoFocus
                enabled: view.currentAudio !== null
                onMoved: store.volume = value
            }

            Item { Layout.fillWidth: true }

            Button {
                flat: true
                visible: view.currentDevice !== null
                text: qsTr("Screenshot")
                focusPolicy: Qt.NoFocus
                enabled: camera.active
                onClicked: view.takeScreenshot()
                ToolTip.visible: hovered; ToolTip.text: "S"
            }
            Button {
                flat: true
                visible: view.currentDevice !== null
                text: view.recording ? "■  " + qsTr("Stop") : "●  " + qsTr("Record")
                Material.foreground: view.recording ? "#FF5252" : undefined
                focusPolicy: Qt.NoFocus
                enabled: camera.active
                onClicked: view.toggleRecording()
                ToolTip.visible: hovered; ToolTip.text: "R"
            }
            Button {
                flat: true
                text: Chiaki.window.visibility === Window.FullScreen ? qsTr("Window") : qsTr("Fullscreen")
                focusPolicy: Qt.NoFocus
                onClicked: view.toggleFullscreen()
                ToolTip.visible: hovered; ToolTip.text: "F11 / F"
            }
        }
    }

    // recording indicator (also visible when the toolbar is hidden)
    Rectangle {
        anchors { right: parent.right; top: parent.top; margins: 20 }
        visible: view.recording && !view.uiVisible
        width: 18; height: 18; radius: 9
        color: "#FF3B30"
        SequentialAnimation on opacity { running: parent.visible; loops: Animation.Infinite; NumberAnimation { to: 0.2; duration: 600 } NumberAnimation { to: 1; duration: 600 } }
    }

    // ---------- status / hints ----------
    Rectangle {
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 40 }
        width: Math.min(statusLabel.implicitWidth + 40, parent.width - 80)
        height: statusLabel.implicitHeight + 24
        radius: 12
        color: "#E60B0F2E"
        visible: view.statusText !== ""
        Label {
            id: statusLabel
            anchors.centerIn: parent
            width: Math.min(implicitWidth, parent.parent.width - 120)
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            text: view.statusText
        }
    }

    Label {
        anchors { left: parent.left; bottom: parent.bottom; margins: 16 }
        visible: view.uiVisible && camera.active
        opacity: 0.7
        font.pixelSize: 16
        text: view.formatLabel(view.currentFormat) + (view.currentAudio ? "" : "  ·  " + qsTr("no audio"))
              + "     " + qsTr("F11 fullscreen · S screenshot · R record · H hide · Esc back")
    }

    Timer { id: hideTimer; interval: 3000; onTriggered: if (view.currentDevice) view.uiVisible = false }
    Timer { id: statusTimer; interval: 5000; onTriggered: view.statusText = "" }
}
