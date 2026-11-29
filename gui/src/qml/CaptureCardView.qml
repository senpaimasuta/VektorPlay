// VektorPlay: show a capture card (HDMI -> USB/PCIe, e.g. Elgato, AVerMedia, generic UVC)
// fed by the console's HDMI output. Lowest possible latency, best mode for the user's
// screen, GPU picture enhancement, audio monitoring, screenshots and recording.
import QtCore
import QtQuick
import QtQuick.Window
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Controls.impl
import QtMultimedia
import org.streetpea.chiaking

Rectangle {
    id: view
    color: studio ? "#0D0E12" : "black"
    focus: true
    Material.accent: accent

    // studio look: graphite surfaces, warm orange accent, cyan for translation
    readonly property color accent: "#FF7A1A"
    readonly property color accent2: "#2FD8FF"
    readonly property color surfaceColor: "#15161B"
    readonly property color cardColor: "#1B1C22"
    readonly property color panelColor: "#EB15161B"
    readonly property color hairline: "#262830"
    readonly property int pixelFormatJpeg: 29 // QVideoFrameFormat::Format_Jpeg

    // ---------- persisted choices ----------
    Settings {
        id: store
        category: "captureCard"
        property string videoDeviceId: ""
        property string formatKey: "auto"
        property string audioDeviceId: "__auto__"
        property real volume: 1.0
        property int enhanceMode: 1
        property int audioDelayMs: 0
        property bool levelsFix: false
        property int denoiseMode: 1   // 0 off, 1 auto (MJPEG only), 2 on
        property bool replayEnabled: false
        property int replaySeconds: 60
        property int recCodec: 0      // 0 H.264, 1 HEVC, 2 AV1
        property int recBitrateMbps: 40
        property bool translateOn: false
        property bool studioMode: true
        property int sideTab: 0
        property int vsrMode: 0        // 0 off, 1 RTX VSR, 2 Smart SR
        property int vsrLastMode: 2
        property real vsrSmartScale: 0.6667
        property bool vsrCompare: false
        property bool fixAspect: true   // show near-16:9 sources (e.g. 2048x1080) as 16:9
        property int captureEngine: 0   // 0 DirectShow + FFmpeg, 1 Windows Media Foundation (Qt)
        property string dsModeKey: "auto"
    }

    MediaDevices { id: devices }

    // GPU picture modes: sharpness / saturation / contrast
    readonly property var enhanceModes: [
        { name: qsTr("Natural"),     hint: qsTr("Unprocessed picture from the card"),               sharp: 0.0, sat: 1.0,  con: 1.0 },
        { name: qsTr("Sharp"),       hint: qsTr("Adaptive sharpening on the GPU (recommended)"),    sharp: 0.45, sat: 1.0, con: 1.0 },
        { name: qsTr("Ultra Sharp"), hint: qsTr("Maximum detail, may look harsh in some games"),    sharp: 1.0, sat: 1.0,  con: 1.0 },
        { name: qsTr("Vivid"),       hint: qsTr("Sharpening plus richer colors and contrast"),      sharp: 0.4, sat: 1.18, con: 1.06 }
    ]
    readonly property var enhance: enhanceModes[Math.max(0, Math.min(enhanceModes.length - 1, store.enhanceMode))]

    property var videoInputs: devices.videoInputs
    property var audioInputs: devices.audioInputs
    property var currentDevice: pickVideoDevice()
    property var modes: buildModes(currentDevice)          // one entry per resolution (best fps, raw format preferred)
    property var autoFormat: pickAutoFormat()
    property var qtFormat: store.formatKey === "auto" ? autoFormat : (findMode(store.formatKey) || autoFormat)
    // capture engine: DirectShow + FFmpeg (native card modes, like OBS) or Qt / Media Foundation
    property bool dsFailed: false
    property bool closing: false
    readonly property bool useDshow: dshow.available && store.captureEngine === 0 && !dsFailed
    readonly property bool live: useDshow ? dshow.active : camera.active
    function dsPixel(name) { return name === "MJPEG" ? 29 : (name === "NV12" ? 18 : 17); }
    readonly property var dsFormat: dshow.currentMode.width ? ({ resolution: { width: dshow.currentMode.width, height: dshow.currentMode.height },
                                                               maxFrameRate: dshow.currentMode.fps, pixelFormat: dsPixel(dshow.currentMode.format) }) : null
    readonly property var currentFormat: useDshow ? dsFormat : qtFormat
    function dsLabel(key) {
        for (let i = 0; i < dshow.modes.length; i++)
            if (dshow.modes[i].key === key)
                return dshow.modes[i].label;
        return "";
    }
    property var currentAudio: pickAudioDevice()
    property string statusText: ""
    property bool uiVisible: true
    property bool panelOpen: false
    property bool recordAudio: false   // the capture session only opens the audio input while recording

    // Recording: either a direct MP4 recording, or (instant replay on) a rolling recording into
    // 30 s MP4 segments. Saving closes the current segment and cuts the wanted range out of the
    // finished segments without re-encoding (ClipExtractor).
    readonly property bool recorderRunning: recorder.recorderState === MediaRecorder.RecordingState
    readonly property bool replayActive: store.replayEnabled && view.live
    property var segments: []          // finished segments: { id, path, durationMs }
    property int segCounter: 0
    property int segId: -1             // id of the segment being recorded
    property string segPath: ""
    property bool rotating: false
    property bool restartPending: false
    property var pendingSave: null     // { kind: "replay" } or { kind: "clip", startId, startMs }
    property bool userClip: false      // manual recording (R) while the replay buffer runs
    property int clipStartId: -1
    property real clipStartMs: 0
    property string lastClip: ""
    property bool recording: userClip || (!replayActive && recorderRunning)
    property bool closeAfterSave: false
    readonly property int rotateMs: 30000
    readonly property int keepMs: 130000 // enough for the longest replay

    // Mini window (always on top, bottom right)
    property bool mini: false
    readonly property bool studio: store.studioMode && !mini && currentDevice !== null
    property var savedGeometry: null
    readonly property bool isMjpeg: currentFormat ? Number(currentFormat.pixelFormat) === pixelFormatJpeg : false
    readonly property real denoiseAmount: store.denoiseMode === 2 ? 0.7 : (store.denoiseMode === 1 && isMjpeg ? 0.55 : 0.0)
    property bool fullscreen: Chiaki.window ? Chiaki.window.visibility === Window.FullScreen : false

    // physical pixels of the screen the window is on
    readonly property int screenW: Math.round(Screen.width * Screen.devicePixelRatio)
    readonly property int screenH: Math.round(Screen.height * Screen.devicePixelRatio)

    function deviceId(d) { return d ? String(d.id) : ""; }

    function indexOfDevice(list, dev) {
        if (!dev || !list)
            return -1;
        for (let i = 0; i < list.length; i++)
            if (deviceId(list[i]) === deviceId(dev))
                return i;
        return -1;
    }

    function pickVideoDevice() {
        if (!videoInputs || videoInputs.length === 0)
            return null;
        for (let i = 0; i < videoInputs.length; i++)
            if (deviceId(videoInputs[i]) === store.videoDeviceId)
                return videoInputs[i];
        // Prefer something that looks like a capture card over a webcam.
        const hints = /capture|hdmi|elgato|avermedia|live gamer|cam link|usb video|uvc|game ?capture|magewell|ripsaw|genki|ezcap|mirabox/i;
        for (let i = 0; i < videoInputs.length; i++)
            if (hints.test(videoInputs[i].description))
                return videoInputs[i];
        return videoInputs[0];
    }

    function fps(f) { return f ? Math.round(f.maxFrameRate) : 0; }
    function modeKey(f) { return f ? (f.resolution.width + "x" + f.resolution.height + "@" + fps(f) + "/" + (isRaw(f) ? "raw" : "mjpeg")) : ""; }
    function modeChoiceLabel(f) { return f ? modeLabel(f) + "  ·  " + pixelFormatName(f) : ""; }
    function is16x9(f) { return f ? Math.abs(f.resolution.width / f.resolution.height - 16 / 9) < 0.02 : false; }
    function modeLabel(f) { return f ? (f.resolution.width + " × " + f.resolution.height + "  ·  " + fps(f) + " fps") : ""; }
    function isRaw(f) { return Number(f.pixelFormat) !== pixelFormatJpeg; }
    function pixelFormatName(f) {
        if (!f)
            return "";
        switch (Number(f.pixelFormat)) {
        case 29: return "MJPEG";
        case 18: return "NV12";
        case 17: return "YUY2";
        case 16: return "UYVY";
        case 26: return "P010";
        case 13: return "I420";
        default: return qsTr("RAW");
        }
    }

    // Collapse the driver's long list: one entry per resolution (>= 720p, >= 30 fps) with its
    // highest frame rate; for equal modes prefer uncompressed (lower latency, no JPEG artifacts).
    function buildModes(dev) {
        if (!dev)
            return [];
        // best frame rate per resolution, kept separately for uncompressed and MJPEG modes
        const best = {};
        const all = dev.videoFormats;
        for (let i = 0; i < all.length; i++) {
            const f = all[i];
            if (f.resolution.height < 720 || f.maxFrameRate < 24)
                continue;
            const key = f.resolution.width + "x" + f.resolution.height + (isRaw(f) ? "/raw" : "/mjpeg");
            const cur = best[key];
            if (!cur || fps(f) > fps(cur))
                best[key] = f;
        }
        let list = Object.keys(best).map(k => best[k]);
        if (list.length === 0 && all.length > 0)
            list = [all[0]];
        list.sort((a, b) => {
            const d = (b.resolution.width * b.resolution.height) - (a.resolution.width * a.resolution.height);
            if (d !== 0) return d;
            if (fps(b) !== fps(a)) return fps(b) - fps(a);
            return (isRaw(b) ? 1 : 0) - (isRaw(a) ? 1 : 0);
        });
        return list;
    }

    function allFormatsText() {
        if (useDshow)
            return dshow.modes.map(m => m.label).join("\n");
        if (!currentDevice)
            return "";
        const seen = {};
        const out = [];
        const all = currentDevice.videoFormats;
        for (let i = 0; i < all.length; i++) {
            const f = all[i];
            const k = f.resolution.width + " × " + f.resolution.height + "  ·  " + fps(f) + " fps  ·  " + pixelFormatName(f);
            if (!seen[k]) { seen[k] = true; out.push(k); }
        }
        return out.join("\n");
    }

    function findMode(key) {
        for (let i = 0; i < modes.length; i++)
            if (modeKey(modes[i]) === key)
                return modes[i];
        return null;
    }

    // Auto: prefer the screen's own resolution in 16:9 (no scaling, no distortion), then the
    // highest frame rate (up to 60), then uncompressed over MJPEG.
    function autoScore(f) {
        const w = f.resolution.width, h = f.resolution.height;
        let score = 0;
        if (w === screenW && h === screenH) score += 1000;
        if (is16x9(f)) score += 300;
        if (w > screenW || h > screenH) score -= 200;
        score += Math.min(fps(f), 60) * 5;
        if (isRaw(f)) score += 20;
        score -= Math.abs(w * h - screenW * screenH) / Math.max(1, screenW * screenH) * 100;
        return score;
    }

    function pickAutoFormat() {
        if (modes.length === 0)
            return null;
        let best = modes[0];
        for (let i = 1; i < modes.length; i++)
            if (autoScore(modes[i]) > autoScore(best))
                best = modes[i];
        return best;
    }

    function pickAudioDevice() {
        if (!audioInputs || audioInputs.length === 0 || store.audioDeviceId === "__none__")
            return null;
        for (let i = 0; i < audioInputs.length; i++)
            if (deviceId(audioInputs[i]) === store.audioDeviceId)
                return audioInputs[i];
        // Auto: the card's own audio interface. Never fall back to a microphone,
        // that would echo the room into the speakers.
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

    // Local file path (no file:// prefix) inside a standard folder such as Pictures or Videos.
    function localPath(location, fileName) {
        let p = decodeURIComponent(StandardPaths.writableLocation(location).toString().replace(/^file:\/\//, ""));
        if (/^\/[A-Za-z]:/.test(p))
            p = p.substring(1); // "/C:/Users/..." -> "C:/Users/..."
        return p + "/" + fileName;
    }

    function timestamp() { return Qt.formatDateTime(new Date(), "yyyyMMdd_hhmmss"); }

    function takeScreenshot() {
        if (!view.live)
            return;
        if (useDshow) {
            const path = localPath(StandardPaths.PicturesLocation, Qt.application.name + "_" + timestamp() + ".png");
            showStatus(dshow.saveSnapshot(path) ? qsTr("Screenshot saved: %1").arg(path) : qsTr("Screenshot failed: %1").arg(path));
            return;
        }
        imageCapture.captureToFile(localPath(StandardPaths.PicturesLocation, Qt.application.name + "_" + timestamp() + ".png"));
    }

    function fileUrl(path) {
        return "file:///" + path.replace(/^\/+/, "");
    }

    function applyRecorderFormat() {
        const codecs = [MediaFormat.VideoCodec.H264, MediaFormat.VideoCodec.H265, MediaFormat.VideoCodec.AV1];
        recorder.mediaFormat.fileFormat = MediaFormat.MPEG4;
        recorder.mediaFormat.videoCodec = codecs[Math.max(0, Math.min(2, store.recCodec))];
        recorder.mediaFormat.audioCodec = MediaFormat.AudioCodec.AAC;
        recorder.encodingMode = MediaRecorder.AverageBitRateEncoding;
        recorder.videoBitRate = store.recBitrateMbps * 1000000;
        recorder.audioBitRate = 192000;
    }

    function startRolling() {
        if (!replayActive || recorder.recorderState !== MediaRecorder.StoppedState)
            return;
        segId = segCounter++;
        segPath = clipper.tempDir() + "/seg_" + timestamp() + "_" + segId + ".mp4";
        applyRecorderFormat();
        recorder.outputLocation = fileUrl(segPath);
        recordAudio = currentAudio !== null;
        Qt.callLater(() => recorder.record());
    }

    function clearSegments() {
        segments = [];
        if (!clipper.busy)
            Qt.callLater(() => clipper.clearTempDir());
    }

    function stopRolling() {
        rotating = false;
        restartPending = false;
        pendingSave = null;
        userClip = false;
        if (recorderRunning)
            recorder.stop();
        clearSegments();
    }

    // Codec / bitrate changed: start a fresh buffer (segments must share encoder settings).
    function restartRolling() {
        if (!replayActive)
            return;
        if (userClip || pendingSave) {
            showStatus(qsTr("The new recording settings apply after the current clip."));
            return;
        }
        clearSegments();
        if (recorderRunning) {
            restartPending = true;
            recorder.stop();
        } else {
            startRolling();
        }
    }

    function rotate() {
        if (rotating || !recorderRunning)
            return;
        rotating = true;
        recorder.stop();
    }

    // Drop segments no replay / open clip can still need.
    function pruneSegments() {
        if (clipper.busy)
            return; // files may be in use; try at the next rotation
        let keep = [];
        let total = 0;
        for (let i = segments.length - 1; i >= 0; i--) {
            const seg = segments[i];
            const neededByClip = userClip && seg.id >= clipStartId;
            if (total < keepMs || neededByClip) {
                keep.unshift(seg);
                total += seg.durationMs;
            } else {
                clipper.removeFile(seg.path);
            }
        }
        segments = keep;
    }

    function performSave(save) {
        let list = [];
        let out = "";
        if (save.kind === "replay") {
            let need = store.replaySeconds * 1000;
            for (let i = segments.length - 1; i >= 0 && need > 0; i--) {
                const seg = segments[i];
                const from = Math.max(0, seg.durationMs - need);
                list.unshift({ path: seg.path, fromMs: from, toMs: -1 });
                need -= seg.durationMs - from;
            }
            out = Qt.application.name + "_replay_" + timestamp() + ".mp4";
        } else {
            for (let i = 0; i < segments.length; i++) {
                const seg = segments[i];
                if (seg.id < save.startId)
                    continue;
                list.push({ path: seg.path, fromMs: seg.id === save.startId ? save.startMs : 0, toMs: -1 });
            }
            out = Qt.application.name + "_" + timestamp() + ".mp4";
        }
        if (list.length === 0) {
            showStatus(qsTr("Nothing recorded yet, try again in a moment."));
            return;
        }
        clipper.extract(list, localPath(StandardPaths.MoviesLocation, out));
    }

    function saveReplay() {
        if (!replayActive || (!recorderRunning && !rotating)) {
            showStatus(store.replayEnabled ? qsTr("The replay buffer is starting, try again in a moment.") : qsTr("Turn on Instant Replay in the settings panel (Tab)."));
            return;
        }
        if (pendingSave || clipper.busy) {
            showStatus(qsTr("Still saving the previous clip..."));
            return;
        }
        pendingSave = { kind: "replay" };
        showStatus(qsTr("Saving the last %1 seconds...").arg(store.replaySeconds));
        rotate(); // close the current segment so it can be read
    }

    function toggleRecording() {
        if (!view.live)
            return;
        if (replayActive) {
            if (!recorderRunning) {
                showStatus(qsTr("The replay buffer is starting, try again in a moment."));
                return;
            }
            if (!userClip) {
                userClip = true;
                clipStartId = segId;
                clipStartMs = recorder.duration;
                showStatus(qsTr("Recording..."));
            } else {
                if (pendingSave) {
                    showStatus(qsTr("Still saving the previous clip..."));
                    return;
                }
                pendingSave = { kind: "clip", startId: clipStartId, startMs: clipStartMs };
                userClip = false;
                showStatus(qsTr("Saving the recording..."));
                rotate();
            }
            return;
        }
        if (recorderRunning) {
            recorder.stop();
            return;
        }
        applyRecorderFormat();
        recorder.outputLocation = StandardPaths.writableLocation(StandardPaths.MoviesLocation) + "/" + Qt.application.name + "_" + timestamp() + ".mp4";
        recordAudio = currentAudio !== null;
        Qt.callLater(() => recorder.record());
    }

    function toggleMini() {
        const w = Chiaki.window;
        if (!mini) {
            savedGeometry = { x: w.x, y: w.y, width: w.width, height: w.height, fullscreen: fullscreen, flags: w.flags };
            if (fullscreen)
                w.showNormal();
            panelOpen = false;
            const mw = 640, mh = 360;
            w.flags = w.flags | Qt.WindowStaysOnTopHint;
            w.width = mw;
            w.height = mh;
            w.x = Screen.virtualX + Screen.width - mw - 24;
            w.y = Screen.virtualY + Screen.height - mh - 72;
            w.show();
            mini = true;
        } else {
            const g = savedGeometry;
            w.flags = g.flags;
            w.width = g.width;
            w.height = g.height;
            w.x = g.x;
            w.y = g.y;
            w.show();
            if (g.fullscreen)
                w.showFullScreen();
            mini = false;
        }
    }

    function toggleFullscreen() {
        if (mini)
            toggleMini();
        if (fullscreen)
            Chiaki.window.showNormal();
        else
            Chiaki.window.showFullScreen();
    }

    // ---------- capture health: warn when the card cannot keep up with the selected mode ----------
    readonly property bool usb2Card: currentDevice ? /usb\s*2/i.test(currentDevice.description) : false
    readonly property bool strugglingNow: view.live && currentFormat !== null && stats.fps > 1
                                          && (stats.fps < fps(currentFormat) * 0.9 || stats.droppedFrames > 30)
    property bool struggling: false
    property int healthCounter: 0
    property bool healthDismissed: false
    Timer {
        interval: 1000
        repeat: true
        running: view.live
        onTriggered: {
            if (view.strugglingNow) view.healthCounter = Math.min(10, view.healthCounter + 1);
            else view.healthCounter = Math.max(0, view.healthCounter - 1);
            if (view.healthCounter >= 5) view.struggling = true;
            else if (view.healthCounter === 0) view.struggling = false;
        }
    }
    onCurrentFormatChanged: { healthCounter = 0; struggling = false; healthDismissed = false; }

    function toggleVsr() {
        if (store.vsrMode > 0) {
            store.vsrLastMode = store.vsrMode;
            store.vsrMode = 0;
            showStatus(qsTr("RTX Video Super Resolution off"));
        } else {
            store.vsrMode = store.vsrLastMode > 0 ? store.vsrLastMode : 2;
            showStatus(store.vsrMode === 2 ? qsTr("Smart SR on (RTX Video Super Resolution)") : qsTr("RTX Video Super Resolution on"));
        }
    }

    function toggleStudio() {
        store.studioMode = !store.studioMode;
        panelOpen = false;
        poke();
        showStatus(store.studioMode ? qsTr("Studio layout") : qsTr("Game mode"));
    }

    function cycleEnhance() {
        store.enhanceMode = (store.enhanceMode + 1) % enhanceModes.length;
        showStatus(qsTr("Picture: %1").arg(enhance.name));
    }

    function close() {
        if (panelOpen) {
            panelOpen = false;
            return;
        }
        if (mini)
            toggleMini();
        if (userClip || pendingSave || clipper.busy) {
            // finish saving the clip first, then leave
            closeAfterSave = true;
            if (userClip)
                toggleRecording();
            showStatus(qsTr("Saving the recording, closing afterwards..."));
            return;
        }
        rotating = false;
        restartPending = false;
        if (recorderRunning && !pendingSave)
            recorder.stop();
        closing = true;
        camera.active = false;
        if (!clipper.busy && !pendingSave)
            Qt.callLater(() => clipper.clearTempDir());
        root.closeCaptureCardView();
    }

    function poke() {
        uiVisible = true;
        hideTimer.restart();
    }

    // ---------- live AI translation ----------
    function toggleTranslate() {
        store.translateOn = !store.translateOn;
        if (!store.translateOn) {
            showStatus(qsTr("Live translation off"));
            return;
        }
        const needsText = translator.textEnabled && translator.engine === 0 && !translator.textModelReady;
        const needsSpeech = translator.speechEnabled && !translator.speechModelReady;
        if (needsText || needsSpeech) {
            showStatus(qsTr("Live translation on. Download the AI models in Settings (Tab) > Translation first."));
            if (studio) store.sideTab = 3; else panelOpen = true;
        } else {
            showStatus(qsTr("Live translation on"));
        }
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
        case Qt.Key_E:
            cycleEnhance(); event.accepted = true; break;
        case Qt.Key_H:
            uiVisible = !uiVisible; event.accepted = true; break;
        case Qt.Key_Tab:
            if (studio) store.sideTab = (store.sideTab + 1) % 5;
            else if (!mini) panelOpen = !panelOpen;
            event.accepted = true; break;
        case Qt.Key_M:
            toggleStudio(); event.accepted = true; break;
        case Qt.Key_V:
            toggleVsr(); event.accepted = true; break;
        case Qt.Key_F9:
            saveReplay(); event.accepted = true; break;
        case Qt.Key_P:
            toggleMini(); event.accepted = true; break;
        case Qt.Key_T:
            toggleTranslate(); event.accepted = true; break;
        }
    }

    // ---------- media pipeline ----------
    CaptureSession {
        id: session
        camera: Camera {
            id: camera
            active: view.currentDevice !== null && !view.useDshow && !view.closing
            cameraDevice: view.currentDevice ? view.currentDevice : devices.defaultVideoInput
            onErrorOccurred: (error, errorString) => view.showStatus(qsTr("Capture card error: %1").arg(errorString)
                + "\n" + qsTr("Close other apps that use the card (OBS, Discord, camera app) and check Windows Settings > Privacy > Camera > allow desktop apps."))
        }
        // Live sound goes through AudioPassthrough (low latency, drift-free); the session
        // only needs the audio input while recording.
        audioInput: view.recordAudio && view.currentAudio ? audioIn : null
        videoOutput: view.useDshow ? null : enhancer.inputSink
        videoFrameInput: view.useDshow ? dshow.frameInput : null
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
            property real lastDuration: 0
            onDurationChanged: lastDuration = duration
            onRecorderStateChanged: {
                if (recorderState !== MediaRecorder.StoppedState) {
                    if (recorderState === MediaRecorder.RecordingState && !view.replayActive)
                        view.showStatus(qsTr("Recording..."));
                    return;
                }
                view.recordAudio = false;
                if (view.rotating) {
                    view.rotating = false;
                    if (view.segPath !== "" && lastDuration > 0) {
                        let segs = view.segments.slice();
                        segs.push({ id: view.segId, path: view.segPath, durationMs: lastDuration });
                        view.segments = segs;
                    }
                    if (view.pendingSave) {
                        const save = view.pendingSave;
                        view.pendingSave = null;
                        view.performSave(save);
                    }
                    view.pruneSegments();
                    view.startRolling();
                } else if (view.restartPending) {
                    view.restartPending = false;
                    view.startRolling();
                } else if (!view.replayActive && actualLocation.toString() !== "") {
                    const path = clipper.localPath(actualLocation);
                    view.lastClip = path;
                    view.showStatus(qsTr("Recording saved: %1").arg(path));
                }
            }
            onErrorOccurred: (error, errorString) => view.showStatus(qsTr("Recording failed: %1").arg(errorString))
        }
    }

    Binding { target: camera; property: "cameraFormat"; value: view.qtFormat; when: view.qtFormat !== null && !view.useDshow }

    DShowCapture {
        id: dshow
        enabled: store.captureEngine === 0 && !view.dsFailed && view.currentDevice !== null && !view.closing
        deviceId: view.currentDevice ? String(view.currentDevice.id) : ""
        deviceName: view.currentDevice ? view.currentDevice.description : ""
        modeKey: store.dsModeKey
        screenSize: Qt.size(view.screenW, view.screenH)
        outputSink: enhancer.inputSink
        onErrorStringChanged: if (errorString !== "") dsFailTimer.restart()
    }
    // DirectShow could not open the card: fall back to Media Foundation for this session
    Timer {
        id: dsFailTimer
        interval: 2500
        onTriggered: {
            if (view.useDshow && !dshow.active && dshow.errorString !== "") {
                view.dsFailed = true;
                view.showStatus(qsTr("DirectShow could not open the card (%1). Continuing with Windows Media Foundation.").arg(dshow.errorString));
            }
        }
    }

    ClipExtractor {
        id: clipper
        onFinished: (ok, outPath, error) => {
            if (view.closeAfterSave) {
                view.closeAfterSave = false;
                Qt.callLater(view.close);
            }
            if (ok) {
                view.lastClip = outPath;
                view.showStatus(qsTr("Clip saved: %1").arg(outPath));
            } else {
                view.showStatus(qsTr("Could not save the clip: %1").arg(error));
            }
        }
    }

    onReplayActiveChanged: {
        if (replayActive)
            Qt.callLater(startRolling);
        else
            stopRolling();
    }
    Connections {
        target: store
        function onRecCodecChanged() { view.restartRolling(); }
        function onRecBitrateMbpsChanged() { view.restartRolling(); }
    }

    // rotate the rolling segments
    Timer {
        interval: 5000
        repeat: true
        running: view.replayActive
        onTriggered: {
            if (view.recorderRunning && !view.rotating && !view.pendingSave && recorder.duration > view.rotateMs)
                view.rotate();
        }
    }

    AudioInput { id: audioIn; device: view.currentAudio ? view.currentAudio : devices.defaultAudioInput; volume: 1.0 }
    AudioPassthrough {
        id: monitor
        device: view.currentAudio ? view.currentAudio : devices.defaultAudioInput
        active: view.currentAudio !== null && view.currentDevice !== null
        volume: store.volume
        delayMs: store.audioDelayMs
        onErrorStringChanged: if (errorString !== "") view.showStatus(errorString)
    }

    GameTranslator {
        id: translator
        videoSink: videoOutput.videoSink
        audioSource: monitor
        enabled: store.translateOn && view.live
        onErrorStringChanged: if (errorString !== "") view.showStatus(errorString)
    }

    // capture -> (RTX Video Super Resolution) -> preview
    VideoEnhancer {
        id: enhancer
        outputSink: videoOutput.videoSink
        mode: store.vsrMode
        smartScale: store.vsrSmartScale
        compare: store.vsrCompare
        targetSize: Qt.size(view.screenW, view.screenH)
    }

    FrameStats {
        id: stats
        videoSink: videoOutput.videoSink
        window: view.Window.window
        running: view.live
    }

    // ======================================================================
    // Layout: "studio" (top bar, preview, side panel, live statistics) or
    // "game" (full picture with a floating control bar).
    // ======================================================================

    readonly property int gap: 10
    readonly property int sideWidth: Math.max(330, Math.min(400, width * 0.27))
    readonly property int statsHeight: height > 820 ? 176 : 150

    // ---------- shared building blocks ----------
    component SectionTitle: Label {
        font.pixelSize: 11
        font.bold: true
        font.letterSpacing: 1.4
        opacity: 0.5
        Layout.topMargin: 6
    }

    component Chip: Rectangle {
        property string text
        property color tint: "white"
        property bool strong: false
        implicitHeight: 26
        implicitWidth: chipLabel.implicitWidth + 20
        radius: 7
        color: strong ? Qt.rgba(tint.r, tint.g, tint.b, 0.16) : "#1F2026"
        border.color: strong ? Qt.rgba(tint.r, tint.g, tint.b, 0.45) : view.hairline
        Label { id: chipLabel; anchors.centerIn: parent; text: parent.text; font.pixelSize: 12; font.weight: Font.Medium; color: parent.strong ? parent.tint : "#D8DAE0" }
    }

    component PillButton: AbstractButton {
        id: pill
        property string iconPath
        property bool active: false
        property color tint: view.accent
        property bool keepColors: false
        property string tip
        implicitHeight: 34
        implicitWidth: pillRow.implicitWidth + 22
        focusPolicy: Qt.NoFocus
        hoverEnabled: true
        background: Rectangle {
            radius: 9
            color: pill.active ? Qt.rgba(pill.tint.r, pill.tint.g, pill.tint.b, 0.16) : (pill.down ? "#30323A" : (pill.hovered ? "#26272E" : "#1C1D23"))
            border.color: pill.active ? Qt.rgba(pill.tint.r, pill.tint.g, pill.tint.b, 0.6) : view.hairline
            Behavior on color { ColorAnimation { duration: 120 } }
        }
        contentItem: RowLayout {
            id: pillRow
            spacing: 7
            IconImage {
                visible: pill.iconPath !== ""
                source: pill.iconPath
                sourceSize: Qt.size(18, 18)
                Layout.preferredWidth: 18; Layout.preferredHeight: 18
                color: pill.keepColors ? "transparent" : (pill.active ? pill.tint : "#E6E8EE")
            }
            Label { visible: pill.text !== ""; text: pill.text; font.pixelSize: 13; font.weight: Font.Medium; color: pill.active ? pill.tint : "#E6E8EE" }
        }
        ToolTip.visible: hovered && tip !== ""
        ToolTip.delay: 400
        ToolTip.text: tip
    }

    component SettingCard: Rectangle {
        id: card
        property string title
        property string subtitle
        property string iconPath
        property color tint: view.accent
        property bool switchable: false
        property bool checked: false
        signal toggled(bool on)
        default property alias content: cardBody.data
        Layout.fillWidth: true
        implicitHeight: cardCol.implicitHeight + 24
        radius: 14
        color: view.cardColor
        border.color: card.switchable && card.checked ? Qt.rgba(tint.r, tint.g, tint.b, 0.35) : view.hairline
        ColumnLayout {
            id: cardCol
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
            spacing: 10
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Rectangle {
                    visible: card.iconPath !== ""
                    Layout.alignment: Qt.AlignTop
                    width: 34; height: 34; radius: 10
                    color: Qt.rgba(card.tint.r, card.tint.g, card.tint.b, 0.16)
                    IconImage { anchors.centerIn: parent; source: card.iconPath; sourceSize: Qt.size(19, 19); width: 19; height: 19; color: card.tint }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Label { Layout.fillWidth: true; text: card.title; font.pixelSize: 14; font.weight: Font.DemiBold; wrapMode: Text.Wrap }
                    Label { visible: card.subtitle !== ""; Layout.fillWidth: true; wrapMode: Text.Wrap; text: card.subtitle; font.pixelSize: 12; opacity: 0.55 }
                }
                Switch {
                    visible: card.switchable
                    Layout.alignment: Qt.AlignTop
                    checked: card.checked
                    focusPolicy: Qt.NoFocus
                    onToggled: card.toggled(checked)
                }
            }
            ColumnLayout {
                id: cardBody
                Layout.fillWidth: true
                spacing: 8
                visible: children.length > 0
            }
        }
    }

    component CompactCombo: ComboBox {
        implicitHeight: 38
        topInset: 0
        bottomInset: 0
        font.pixelSize: 13
        Material.background: "#1F2026"
        Material.roundedScale: Material.SmallScale
    }

    component CompactField: TextField {
        implicitHeight: 40
        topInset: 0
        bottomInset: 0
        font.pixelSize: 13
        leftPadding: 12
        Material.containerStyle: Material.Outlined
    }

    component OptionRow: RowLayout {
        property string label
        default property alias control: optSlot.data
        Layout.fillWidth: true
        spacing: 10
        Label { text: parent.label; font.pixelSize: 13; opacity: 0.85; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Item { id: optSlot; implicitWidth: childrenRect.width; implicitHeight: childrenRect.height }
    }

    component StatRow: RowLayout {
        property string label
        property string value
        property color valueColor: "#E6E8EE"
        Layout.fillWidth: true
        Label { text: parent.label; font.pixelSize: 12; opacity: 0.55; Layout.fillWidth: true; elide: Text.ElideRight }
        Label { text: parent.value; font.pixelSize: 12; font.family: "Consolas, Menlo, monospace"; color: parent.valueColor }
    }

    component MeterRow: RowLayout {
        property string label
        property real value: 0
        property real maximum: 1
        property string valueText
        property color tint: view.accent
        Layout.fillWidth: true
        spacing: 10
        Label { text: parent.label; font.pixelSize: 12; opacity: 0.55; Layout.preferredWidth: 104; elide: Text.ElideRight }
        Rectangle {
            Layout.fillWidth: true
            height: 4; radius: 2
            color: "#2A2C33"
            Rectangle {
                height: parent.height; radius: 2
                width: parent.width * Math.max(0, Math.min(1, parent.parent.maximum > 0 ? parent.parent.value / parent.parent.maximum : 0))
                color: parent.parent.tint
                Behavior on width { NumberAnimation { duration: 240 } }
            }
        }
        Label { text: parent.valueText; font.pixelSize: 12; font.family: "Consolas, Menlo, monospace"; Layout.preferredWidth: 64; horizontalAlignment: Text.AlignRight }
    }

    component RingGauge: Item {
        id: ring
        property real value: 0      // 0..1
        property string valueText
        property string label
        property color tint: view.accent
        implicitWidth: 72
        implicitHeight: 88
        onValueChanged: ringCanvas.requestPaint()
        onTintChanged: ringCanvas.requestPaint()
        Canvas {
            id: ringCanvas
            width: 62; height: 62
            anchors.horizontalCenter: parent.horizontalCenter
            onPaint: {
                const ctx = getContext("2d");
                ctx.reset();
                ctx.lineWidth = 5;
                ctx.lineCap = "round";
                ctx.strokeStyle = "#2A2C33";
                ctx.beginPath(); ctx.arc(31, 31, 26, 0, 2 * Math.PI); ctx.stroke();
                ctx.strokeStyle = ring.tint;
                ctx.beginPath();
                ctx.arc(31, 31, 26, -Math.PI / 2, -Math.PI / 2 + 2 * Math.PI * Math.max(0.001, Math.min(1, ring.value)));
                ctx.stroke();
            }
            Label { anchors.centerIn: parent; text: ring.valueText; font.pixelSize: 13; font.bold: true }
        }
        Label {
            anchors { top: ringCanvas.bottom; topMargin: 5; horizontalCenter: parent.horizontalCenter }
            text: ring.label; font.pixelSize: 11; opacity: 0.55
        }
    }

    component StatsCard: Rectangle {
        property string title
        default property alias content: statsBody.data
        radius: 14
        color: view.surfaceColor
        border.color: view.hairline
        Label {
            id: statsTitle
            anchors { left: parent.left; top: parent.top; leftMargin: 16; topMargin: 12 }
            text: parent.title; font.pixelSize: 11; font.bold: true; font.letterSpacing: 1.4; opacity: 0.5
        }
        Item {
            id: statsBody
            anchors { left: parent.left; right: parent.right; top: statsTitle.bottom; bottom: parent.bottom; leftMargin: 16; rightMargin: 16; topMargin: 8; bottomMargin: 12 }
        }
    }

    component BarButton: ToolButton {
        id: bb
        property string iconPath
        property string tip
        property bool active: false
        property bool keepColors: false   // multi-colour icons (record / stop)
        implicitWidth: 56; implicitHeight: 56
        focusPolicy: Qt.NoFocus
        icon.source: iconPath
        icon.width: 26; icon.height: 26
        icon.color: keepColors ? "transparent" : (active ? view.accent : "white")
        background: Rectangle {
            radius: width / 2
            color: bb.down ? "#40FFFFFF" : (bb.hovered || bb.active ? "#24FFFFFF" : "transparent")
            Behavior on color { ColorAnimation { duration: 120 } }
        }
        ToolTip.visible: hovered && tip !== ""
        ToolTip.delay: 300
        ToolTip.text: tip
    }

    // processing steps currently applied to the picture (shown as a pipeline)
    readonly property var pipeline: {
        const steps = [];
        steps.push({ text: qsTr("Input") + "  " + (stats.resolution.width > 0 ? stats.resolution.width + "×" + stats.resolution.height : modeLabel(currentFormat)), strong: false });
        if (enhancer.active) steps.push({ text: "RTX VSR  " + enhancer.innerSize.height + "p → " + enhancer.outputSize.height + "p", strong: true });
        if (store.levelsFix) steps.push({ text: qsTr("Full color range"), strong: true });
        if (denoiseAmount > 0) steps.push({ text: qsTr("Noise reduction"), strong: true });
        if (enhance.sharp > 0) steps.push({ text: qsTr("Sharpening") + " · " + enhance.name, strong: true });
        if (enhance.sat !== 1.0) steps.push({ text: qsTr("Vivid colors"), strong: true });
        if (translator.enabled) steps.push({ text: qsTr("Translation"), strong: true });
        if (replayActive) steps.push({ text: qsTr("Instant Replay"), strong: true });
        if (recording) steps.push({ text: qsTr("Recording"), strong: true });
        steps.push({ text: qsTr("Output") + "  " + Math.round(videoOutput.contentRect.width * Screen.devicePixelRatio) + "×" + Math.round(videoOutput.contentRect.height * Screen.devicePixelRatio), strong: false });
        return steps;
    }

    // ---------- studio: top bar ----------
    Rectangle {
        id: topBar
        visible: view.studio
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: 56
        color: view.surfaceColor
        Rectangle { anchors { left: parent.left; right: parent.right; bottom: parent.bottom } height: 1; color: view.hairline }

        RowLayout {
            anchors { fill: parent; leftMargin: 14; rightMargin: 14 }
            spacing: 8

            PillButton { iconPath: "qrc:/icons/vp-back.svg"; tip: qsTr("Back") + " (Esc)"; onClicked: view.close() }
            Rectangle {
                Layout.leftMargin: 4
                width: 8; height: 8; radius: 4
                color: view.recording ? "#FF453A" : (view.live ? "#30D158" : "#8E8E93")
                SequentialAnimation on opacity { running: view.recording; loops: Animation.Infinite; NumberAnimation { to: 0.25; duration: 600 } NumberAnimation { to: 1; duration: 600 } }
            }
            Label {
                text: view.currentDevice ? view.currentDevice.description : ""
                font.pixelSize: 14
                font.weight: Font.DemiBold
                elide: Text.ElideRight
                Layout.maximumWidth: 260
            }
            Chip { text: view.modeLabel(view.currentFormat).replace("  ·  ", " · "); visible: text !== "" }
            Chip { text: view.pixelFormatName(view.currentFormat); visible: text !== "" }
            Chip { text: view.enhance.name; strong: store.enhanceMode > 0; tint: view.accent }
            Chip { visible: enhancer.active; text: store.vsrMode === 2 ? "SMART SR" : "RTX VSR"; strong: true; tint: "#76B900" }
            Chip { visible: view.recording; text: qsTr("REC"); strong: true; tint: "#FF453A" }
            Chip { visible: translator.enabled; text: qsTr("TRANSLATION"); strong: true; tint: view.accent2 }

            Item { Layout.fillWidth: true }

            PillButton { iconPath: "qrc:/icons/vp-camera.svg"; text: qsTr("Screenshot"); tip: "S"; enabled: view.live; onClicked: view.takeScreenshot() }
            PillButton {
                iconPath: view.recording ? "qrc:/icons/vp-stop.svg" : "qrc:/icons/vp-record.svg"
                keepColors: true
                text: view.recording ? qsTr("Stop") : qsTr("Record")
                tip: "R"
                active: view.recording
                tint: "#FF453A"
                enabled: view.live
                onClicked: view.toggleRecording()
            }
            PillButton {
                iconPath: "qrc:/icons/vp-replay.svg"
                text: qsTr("Save the last %1 s").arg(store.replaySeconds)
                tip: "F9"
                visible: view.replayActive
                enabled: view.recorderRunning && !clipper.busy
                onClicked: view.saveReplay()
            }
            PillButton { iconPath: "qrc:/icons/vp-vsr.svg"; text: "RTX VSR"; tip: qsTr("RTX Video Super Resolution") + " (V)"; active: store.vsrMode > 0; tint: "#76B900"; onClicked: view.toggleVsr() }
            PillButton { iconPath: "qrc:/icons/vp-translate.svg"; text: qsTr("Translate"); tip: "T"; active: store.translateOn; tint: view.accent2; onClicked: view.toggleTranslate() }
            Rectangle { width: 1; height: 24; color: view.hairline }
            PillButton { iconPath: "qrc:/icons/vp-pip.svg"; tip: qsTr("Mini window (always on top)") + " (P)"; onClicked: view.toggleMini() }
            PillButton { iconPath: "qrc:/icons/vp-sparkle.svg"; text: qsTr("Game mode"); tip: qsTr("Only the picture, controls appear on mouse move") + " (M)"; onClicked: view.toggleStudio() }
            PillButton { iconPath: view.fullscreen ? "qrc:/icons/vp-fullscreen-exit.svg" : "qrc:/icons/vp-fullscreen.svg"; tip: (view.fullscreen ? qsTr("Window") : qsTr("Fullscreen")) + " (F11)"; onClicked: view.toggleFullscreen() }
        }
    }

    // ---------- the picture ----------
    Rectangle {
        id: stage
        x: view.studio ? view.gap + 2 : 0
        y: view.studio ? topBar.height + view.gap : 0
        width: view.studio ? sidebar.x - view.gap - x : view.width
        height: view.studio ? statsRow.y - view.gap - y : view.height
        radius: view.studio ? 14 : 0
        color: "black"
        border.color: view.studio ? view.hairline : "transparent"

        VideoOutput {
            id: videoOutput
            // PS5 always sends 16:9; some cards deliver e.g. 2048x1080 which would look stretched
            readonly property real srcAspect: stats.resolution.height > 0 ? stats.resolution.width / stats.resolution.height : 16 / 9
            readonly property bool aspectFixed: store.fixAspect && Math.abs(srcAspect - 16 / 9) > 0.01 && Math.abs(srcAspect - 16 / 9) < 0.25
            readonly property real areaW: parent.width - (view.studio ? 2 : 0)
            readonly property real areaH: parent.height - (view.studio ? 2 : 0)
            width: aspectFixed ? Math.min(areaW, areaH * 16 / 9) : areaW
            height: aspectFixed ? Math.min(areaH, areaW * 9 / 16) : areaH
            anchors.centerIn: parent
            fillMode: aspectFixed ? VideoOutput.Stretch : VideoOutput.PreserveAspectFit

            // GPU picture enhancement (sharpening / color) rendered at screen resolution
            layer.enabled: view.enhance.sharp > 0 || view.enhance.sat !== 1.0 || view.enhance.con !== 1.0 || store.levelsFix || view.denoiseAmount > 0
            layer.smooth: true
            layer.effect: ShaderEffect {
                property real sharpness: view.enhance.sharp
                property real saturation: view.enhance.sat
                property real contrast: view.enhance.con
                property real levels: store.levelsFix ? 1.0 : 0.0
                property real denoise: view.denoiseAmount
                property point texel: Qt.point(1.0 / Math.max(1, width), 1.0 / Math.max(1, height))
                fragmentShader: "qrc:/shaders/capture_enhance.frag.qsb"
            }
        }

        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton
            cursorShape: view.uiVisible || view.studio ? Qt.ArrowCursor : Qt.BlankCursor
            onPositionChanged: view.poke()
            onClicked: { view.poke(); view.panelOpen = false; view.forceActiveFocus(); }
            onDoubleClicked: view.toggleFullscreen()
        }

        // translation overlay (placed over the original text)
        Item {
            id: translationOverlay
            x: videoOutput.x + videoOutput.contentRect.x
            y: videoOutput.y + videoOutput.contentRect.y
            width: videoOutput.contentRect.width
            height: videoOutput.contentRect.height
            visible: translator.enabled && translator.textEnabled

            Repeater {
                model: translator.blocks
                delegate: Rectangle {
                    required property var modelData
                    readonly property real lineH: Math.max(12, modelData.lh * translationOverlay.height)
                    x: modelData.x * translationOverlay.width - 6
                    y: modelData.y * translationOverlay.height - 4
                    width: Math.max(modelData.w * translationOverlay.width + 12, 90)
                    height: Math.max(modelData.h * translationOverlay.height + 8, lineH + 8)
                    radius: 6
                    color: "#FA111216"
                    border.color: Qt.rgba(view.accent2.r, view.accent2.g, view.accent2.b, 0.45)
                    opacity: 0
                    Component.onCompleted: opacity = 1
                    Behavior on opacity { NumberAnimation { duration: 160 } }
                    Text {
                        anchors { fill: parent; leftMargin: 6; rightMargin: 6; topMargin: 2; bottomMargin: 2 }
                        text: modelData.text
                        color: "white"
                        wrapMode: Text.WordWrap
                        fontSizeMode: Text.Fit
                        minimumPixelSize: 10
                        font.pixelSize: Math.min(48, parent.lineH * 0.95)
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }

        // RTX VSR compare divider
        Item {
            visible: enhancer.active && store.vsrCompare
            x: videoOutput.x + videoOutput.contentRect.x
            y: videoOutput.y + videoOutput.contentRect.y
            width: videoOutput.contentRect.width
            height: videoOutput.contentRect.height
            Rectangle { x: parent.width / 2 - 1; width: 2; height: parent.height; color: "#CCFFFFFF" }
            Rectangle {
                anchors { right: parent.horizontalCenter; rightMargin: 12; top: parent.top; topMargin: 12 }
                radius: 8; color: "#B3000000"; width: origLabel.implicitWidth + 20; height: 30
                Label { id: origLabel; anchors.centerIn: parent; text: qsTr("Original"); font.pixelSize: 13; font.bold: true }
            }
            Rectangle {
                anchors { left: parent.horizontalCenter; leftMargin: 12; top: parent.top; topMargin: 12 }
                radius: 8; color: "#B3000000"; width: vsrLabel.implicitWidth + 20; height: 30
                Label { id: vsrLabel; anchors.centerIn: parent; text: store.vsrMode === 2 ? "Smart SR" : "RTX VSR"; font.pixelSize: 13; font.bold: true; color: "#76B900" }
            }
        }

        // capture health warning
        Rectangle {
            id: healthBanner
            visible: view.struggling && !view.healthDismissed && view.currentDevice !== null
            anchors { top: parent.top; horizontalCenter: parent.horizontalCenter; topMargin: view.studio ? 14 : 80 }
            width: Math.min(parent.width - 40, healthRow.implicitWidth + 28)
            height: healthRow.implicitHeight + 20
            radius: 12
            color: "#F2201A12"
            border.color: "#80FF9F0A"
            RowLayout {
                id: healthRow
                anchors.centerIn: parent
                width: Math.min(implicitWidth, healthBanner.parent.width - 68)
                spacing: 12
                Label { text: "⚠"; color: "#FF9F0A"; font.pixelSize: 20 }
                Label {
                    Layout.fillWidth: true
                    Layout.maximumWidth: 640
                    wrapMode: Text.Wrap
                    font.pixelSize: 13
                    text: (enhancer.active && enhancer.processMs > 1000 / Math.max(24, view.fps(view.currentFormat)))
                          ? qsTr("RTX VSR cannot keep up (%1 ms per frame). Choose a lighter \"Rebuild from\" level or turn it off (V).").arg(enhancer.processMs.toFixed(1))
                          : qsTr("The card cannot deliver this mode at full speed (%1 of %2 fps, %3 dropped frames in 10 s). Choose a lower mode in Source, e.g. 1920 × 1080 at 30 fps or 1280 × 720 at 60 fps.")
                                .arg(stats.fps.toFixed(0)).arg(view.fps(view.currentFormat)).arg(stats.droppedFrames)
                            + (view.usb2Card ? " " + qsTr("This is a USB 2.0 card: it cannot send 1080p at 50-60 fps without compression (MJPEG).") : "")
                }
                Button {
                    text: qsTr("Modes")
                    flat: true
                    focusPolicy: Qt.NoFocus
                    onClicked: { store.sideTab = 4; if (!view.studio) view.panelOpen = true; }
                }
                ToolButton {
                    text: "✕"
                    focusPolicy: Qt.NoFocus
                    onClicked: view.healthDismissed = true
                }
            }
        }

        // translated speech subtitles
        Rectangle {
            id: subtitleBar
            anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: view.studio ? 22 : (view.uiVisible ? 118 : 46) }
            Behavior on anchors.bottomMargin { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
            visible: translator.enabled && translator.speechEnabled && (translator.subtitle !== "" || translator.listening)
            width: Math.min(subtitleText.implicitWidth + 56, parent.width * 0.86)
            height: subtitleText.implicitHeight + 26
            radius: 16
            color: "#D9000000"
            Rectangle {
                visible: translator.listening
                anchors { left: parent.left; leftMargin: 18; verticalCenter: parent.verticalCenter }
                width: 10; height: 10; radius: 5
                color: view.accent2
                SequentialAnimation on opacity { running: translator.listening; loops: Animation.Infinite; NumberAnimation { to: 0.2; duration: 450 } NumberAnimation { to: 1; duration: 450 } }
            }
            Label {
                id: subtitleText
                anchors.centerIn: parent
                width: Math.min(implicitWidth, subtitleBar.parent.width * 0.86 - 56)
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                font.pixelSize: Math.max(20, Math.min(34, view.height / 34))
                color: "white"
                text: translator.subtitle !== "" ? translator.subtitle : qsTr("Listening...")
                opacity: translator.subtitle !== "" ? 1 : 0.6
            }
        }

        // empty state
        ColumnLayout {
            anchors.centerIn: parent
            width: Math.min(parent.width - 80, 760)
            spacing: 22
            visible: !view.currentDevice

            Image {
                Layout.alignment: Qt.AlignHCenter
                source: "qrc:/icons/capture-card.svg"
                sourceSize: Qt.size(110, 110)
                opacity: 0.85
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                font.pixelSize: 32
                font.weight: Font.DemiBold
                text: qsTr("No capture card found")
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                opacity: 0.7
                font.pixelSize: 17
                lineHeight: 1.2
                text: qsTr("Connect the PS5 HDMI output to your capture card's HDMI IN and the card to this PC (USB 3.0 or PCIe). It appears here automatically.")
                      + "\n\n" + qsTr("Tip: in PS5 Settings > System > HDMI, turn off \"Enable HDCP\", otherwise the card shows a black picture.")
            }
            Button {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Back")
                highlighted: true
                Material.roundedScale: Material.FullScale
                leftPadding: 36; rightPadding: 36
                onClicked: view.close()
            }
        }
    }

    // ---------- studio: live statistics ----------
    RowLayout {
        id: statsRow
        visible: view.studio
        x: view.gap + 2
        width: sidebar.x - view.gap - x
        height: view.statsHeight
        y: view.height - statusBar.height - view.gap - height
        spacing: view.gap

        StatsCard {
            title: qsTr("SIGNAL")
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredWidth: 3
            ColumnLayout {
                anchors.fill: parent
                spacing: 3
                StatRow {
                    label: qsTr("Input")
                    readonly property size src: enhancer.active ? enhancer.sourceSize : stats.resolution
                    value: src.width > 0 ? src.width + "×" + src.height + " · " + stats.fps.toFixed(1) + " fps" : "—"
                    valueColor: view.struggling ? "#FF9F0A" : "#E6E8EE"
                }
                StatRow { label: qsTr("Mode"); value: view.modeLabel(view.currentFormat).replace("  ·  ", " · ") + " · " + view.pixelFormatName(view.currentFormat) }
                StatRow { label: qsTr("Display"); value: view.screenW + "×" + view.screenH + (isFinite(Screen.refreshRate) && Screen.refreshRate > 0 ? " · " + Math.round(Screen.refreshRate) + " Hz" : "") }
                StatRow { label: qsTr("Audio"); value: monitor.running ? qsTr("%1 ms latency").arg(monitor.latencyMs) + (store.audioDelayMs > 0 ? " · +" + store.audioDelayMs + " ms" : "") : qsTr("off") }
                StatRow {
                    label: qsTr("Status")
                    value: view.recording ? qsTr("Recording") : (view.replayActive ? qsTr("Replay %1 s").arg(store.replaySeconds) : (view.live ? qsTr("Live") : "—"))
                    valueColor: view.recording ? "#FF453A" : (view.live ? "#30D158" : "#E6E8EE")
                }
                Item { Layout.fillHeight: true }
            }
        }

        StatsCard {
            title: qsTr("TIMING")
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredWidth: 4
            ColumnLayout {
                anchors.fill: parent
                spacing: 7
                MeterRow { label: qsTr("Frame time"); value: stats.frameTimeMs; maximum: 50; valueText: stats.frameTimeMs.toFixed(1) + " ms" }
                MeterRow { label: qsTr("Jitter"); value: stats.jitterMs; maximum: 8; valueText: stats.jitterMs.toFixed(2) + " ms"; tint: stats.jitterMs > 4 ? "#FF9F0A" : "#30D158" }
                MeterRow { label: qsTr("Display rate"); value: stats.renderFps; maximum: isFinite(Screen.refreshRate) ? Math.max(60, Screen.refreshRate) : 60; valueText: stats.renderFps.toFixed(0) + " fps"; tint: "#64D2FF" }
                MeterRow { label: qsTr("Audio latency"); value: monitor.running ? monitor.latencyMs : 0; maximum: 200; valueText: monitor.running ? monitor.latencyMs + " ms" : "—"; tint: "#BF5AF2" }
                MeterRow { visible: view.useDshow; label: qsTr("MJPEG decode"); value: dshow.decodeMs; maximum: 20; valueText: dshow.active ? dshow.decodeMs.toFixed(1) + " ms" : "—"; tint: "#64D2FF" }
                MeterRow { label: "RTX VSR"; value: enhancer.active ? enhancer.processMs : 0; maximum: 16; valueText: enhancer.active ? enhancer.processMs.toFixed(1) + " ms" : "—"; tint: "#76B900" }
                MeterRow { label: qsTr("Translation"); value: translator.enabled ? translator.lastLatencyMs : 0; maximum: 3000; valueText: translator.enabled && translator.lastLatencyMs > 0 ? translator.lastLatencyMs + " ms" : "—"; tint: view.accent2 }
                Item { Layout.fillHeight: true }
            }
        }

        StatsCard {
            title: qsTr("FRAME PACING")
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredWidth: 5
            RowLayout {
                anchors.fill: parent
                spacing: 12
                Canvas {
                    id: pacing
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    property var values: stats.history
                    onValuesChanged: requestPaint()
                    onWidthChanged: requestPaint()
                    onPaint: {
                        const ctx = getContext("2d");
                        ctx.reset();
                        const v = values || [];
                        const w = width, h = height;
                        const target = stats.frameTimeMs > 0 ? stats.frameTimeMs : 16.7;
                        const top = Math.max(target * 2.2, 10);
                        // grid + target line
                        ctx.strokeStyle = "#24262D";
                        ctx.lineWidth = 1;
                        for (let g = 1; g < 4; g++) { const gy = Math.round(h * g / 4) + 0.5; ctx.beginPath(); ctx.moveTo(0, gy); ctx.lineTo(w, gy); ctx.stroke(); }
                        const ty = h - (target / top) * h;
                        ctx.setLineDash([4, 4]);
                        ctx.strokeStyle = "#5A5D66";
                        ctx.beginPath(); ctx.moveTo(0, ty); ctx.lineTo(w, ty); ctx.stroke();
                        ctx.setLineDash([]);
                        if (v.length < 2)
                            return;
                        const step = w / (v.length - 1);
                        const grad = ctx.createLinearGradient(0, 0, 0, h);
                        grad.addColorStop(0, Qt.rgba(view.accent.r, view.accent.g, view.accent.b, 0.35));
                        grad.addColorStop(1, Qt.rgba(view.accent.r, view.accent.g, view.accent.b, 0.0));
                        ctx.beginPath();
                        ctx.moveTo(0, h);
                        for (let i = 0; i < v.length; i++)
                            ctx.lineTo(i * step, h - Math.min(1, v[i] / top) * h);
                        ctx.lineTo(w, h);
                        ctx.closePath();
                        ctx.fillStyle = grad;
                        ctx.fill();
                        ctx.beginPath();
                        for (let i = 0; i < v.length; i++) {
                            const py = h - Math.min(1, v[i] / top) * h;
                            if (i === 0) ctx.moveTo(0, py); else ctx.lineTo(i * step, py);
                        }
                        ctx.strokeStyle = view.accent;
                        ctx.lineWidth = 1.6;
                        ctx.stroke();
                        // spikes (dropped / late frames)
                        ctx.fillStyle = "#FF453A";
                        for (let i = 0; i < v.length; i++)
                            if (v[i] > target * 1.6)
                                ctx.fillRect(i * step - 1, 0, 2, 4);
                    }
                    Label {
                        anchors { right: parent.right; top: parent.top }
                        text: qsTr("target %1 ms").arg((stats.frameTimeMs > 0 ? stats.frameTimeMs : 16.7).toFixed(1))
                        font.pixelSize: 10; opacity: 0.45
                    }
                }
                RingGauge {
                    Layout.alignment: Qt.AlignVCenter
                    label: qsTr("Input FPS")
                    valueText: stats.fps.toFixed(0)
                    value: view.currentFormat ? stats.fps / Math.max(1, view.fps(view.currentFormat)) : 0
                    tint: view.accent
                }
                RingGauge {
                    Layout.alignment: Qt.AlignVCenter
                    label: qsTr("Display FPS")
                    valueText: stats.renderFps.toFixed(0)
                    value: stats.renderFps / (isFinite(Screen.refreshRate) ? Math.max(30, Screen.refreshRate) : 60)
                    tint: "#64D2FF"
                }
                RingGauge {
                    Layout.alignment: Qt.AlignVCenter
                    label: qsTr("Dropped (10 s)")
                    valueText: stats.droppedFrames
                    value: Math.min(1, stats.droppedFrames / 30)
                    tint: stats.droppedFrames > 5 ? "#FF453A" : "#30D158"
                }
            }
        }
    }

    // ---------- studio: status bar ----------
    Rectangle {
        id: statusBar
        visible: view.studio
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: view.studio ? 30 : 0
        color: view.surfaceColor
        Rectangle { anchors { left: parent.left; right: parent.right; top: parent.top } height: 1; color: view.hairline }
        RowLayout {
            anchors { fill: parent; leftMargin: 16; rightMargin: 16 }
            spacing: 10
            Rectangle { width: 7; height: 7; radius: 4; color: view.live ? "#30D158" : "#8E8E93" }
            Label {
                font.pixelSize: 12
                opacity: 0.7
                text: (view.live ? qsTr("Live") : qsTr("Stopped"))
                      + "  ·  " + qsTr("Input") + " " + (stats.resolution.width > 0 ? stats.resolution.width + "×" + stats.resolution.height : "—")
                      + "  |  " + qsTr("Output") + " " + Math.round(videoOutput.contentRect.width * Screen.devicePixelRatio) + "×" + Math.round(videoOutput.contentRect.height * Screen.devicePixelRatio)
                      + (view.lastClip !== "" ? "  ·  " + qsTr("Last clip saved") : "")
            }
            Item { Layout.fillWidth: true }
            Label {
                font.pixelSize: 12
                opacity: 0.45
                text: "S · R · F9 · T · V · E · P · M · F11"
            }
            Label { font.pixelSize: 12; opacity: 0.45; text: Qt.application.name + " " + Qt.application.version }
        }
    }

    // ---------- side panel (docked in studio mode, sliding in game mode) ----------
    Rectangle {
        id: sidebar
        width: view.studio ? view.sideWidth : Math.min(440, view.width - 40)
        x: view.studio ? view.width - width - view.gap - 2 : (view.panelOpen && !view.mini ? view.width - width - 20 : view.width + 10)
        y: view.studio ? topBar.height + view.gap : 20
        height: view.studio ? view.height - y - statusBar.height - view.gap : view.height - 140
        Behavior on x { enabled: !view.studio; NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
        visible: view.studio || x < view.width
        radius: 16
        color: view.studio ? view.surfaceColor : view.panelColor
        border.color: view.hairline

        MouseArea { anchors.fill: parent; hoverEnabled: true; onPositionChanged: { view.poke(); hideTimer.stop(); } } // keep clicks off the video

        ColumnLayout {
            anchors { fill: parent; margins: 14 }
            spacing: 12

            // tabs
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 38
                radius: 10
                color: "#111216"
                border.color: view.hairline
                RowLayout {
                    anchors { fill: parent; margins: 3 }
                    spacing: 3
                    Repeater {
                        model: [qsTr("Picture"), qsTr("Audio"), qsTr("Recording"), qsTr("Translate"), qsTr("Source")]
                        delegate: AbstractButton {
                            id: tabBtn
                            required property string modelData
                            required property int index
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            focusPolicy: Qt.NoFocus
                            hoverEnabled: true
                            onClicked: store.sideTab = index
                            background: Rectangle {
                                radius: 8
                                color: store.sideTab === tabBtn.index ? "#26272E" : (tabBtn.hovered ? "#1B1C21" : "transparent")
                                border.color: store.sideTab === tabBtn.index ? view.hairline : "transparent"
                            }
                            contentItem: Label {
                                text: tabBtn.modelData
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                font.pixelSize: 12
                                font.weight: store.sideTab === tabBtn.index ? Font.DemiBold : Font.Normal
                                color: store.sideTab === tabBtn.index ? "white" : "#9A9DA6"
                                elide: Text.ElideRight
                            }
                        }
                    }
                }
            }

            // processing pipeline
            Flow {
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: view.pipeline
                    delegate: Row {
                        required property var modelData
                        required property int index
                        spacing: 6
                        Label { visible: index > 0; text: "›"; opacity: 0.35; font.pixelSize: 14; anchors.verticalCenter: parent.verticalCenter }
                        Chip { text: modelData.text; strong: modelData.strong; tint: view.accent }
                    }
                }
            }

            Flickable {
                id: sideFlick
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentHeight: sideCol.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                ColumnLayout {
                    id: sideCol
                    width: sideFlick.width - 6
                    spacing: 10

                    // ===== Picture =====
                    ColumnLayout {
                        visible: store.sideTab === 0
                        Layout.fillWidth: true
                        spacing: 10
                        SettingCard {
                            iconPath: "qrc:/icons/vp-sparkle.svg"
                            title: qsTr("PICTURE (GPU)")
                            subtitle: view.enhance.hint
                            GridLayout {
                                Layout.fillWidth: true
                                columns: 2
                                rowSpacing: 6
                                columnSpacing: 6
                                Repeater {
                                    model: view.enhanceModes
                                    delegate: Rectangle {
                                        required property var modelData
                                        required property int index
                                        Layout.fillWidth: true
                                        implicitHeight: 40
                                        radius: 9
                                        color: store.enhanceMode === index ? Qt.rgba(view.accent.r, view.accent.g, view.accent.b, 0.14) : (modeHover.hovered ? "#26272E" : "#1F2026")
                                        border.color: store.enhanceMode === index ? view.accent : view.hairline
                                        HoverHandler { id: modeHover }
                                        TapHandler { onTapped: store.enhanceMode = index }
                                        Label {
                                            anchors.centerIn: parent
                                            text: modelData.name
                                            font.pixelSize: 13
                                            font.weight: Font.DemiBold
                                            color: store.enhanceMode === index ? view.accent : "white"
                                        }
                                    }
                                }
                            }
                        }
                        SettingCard {
                            iconPath: "qrc:/icons/vp-sparkle.svg"
                            tint: "#76B900"
                            title: qsTr("RTX Video Super Resolution")
                            subtitle: qsTr("The graphics card's AI upscaler (NVIDIA RTX) rebuilds detail and removes compression artifacts. Shortcut: V")
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                Repeater {
                                    model: [qsTr("Off"), "RTX VSR", "Smart SR"]
                                    delegate: Rectangle {
                                        required property string modelData
                                        required property int index
                                        Layout.fillWidth: true
                                        implicitHeight: 36
                                        radius: 9
                                        color: store.vsrMode === index ? "#2476B900" : (vsrHover.hovered ? "#26272E" : "#1F2026")
                                        border.color: store.vsrMode === index ? "#76B900" : view.hairline
                                        HoverHandler { id: vsrHover }
                                        TapHandler {
                                            onTapped: {
                                                if (index > 0) store.vsrLastMode = index;
                                                store.vsrMode = index;
                                            }
                                        }
                                        Label {
                                            anchors.centerIn: parent
                                            text: modelData
                                            font.pixelSize: 13
                                            font.weight: Font.DemiBold
                                            color: store.vsrMode === index ? "#9BE22D" : "white"
                                        }
                                    }
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                font.pixelSize: 12
                                opacity: 0.6
                                text: store.vsrMode === 2
                                      ? qsTr("Smart SR scales the picture down first and lets RTX VSR rebuild it at full size. Use this when your screen has the same resolution as the capture (e.g. 1080p card on a 1080p monitor).")
                                      : qsTr("RTX VSR enlarges the picture to your screen's resolution. If your screen is not larger than the capture, it automatically rebuilds the picture like Smart SR.")
                            }
                            OptionRow {
                                visible: store.vsrMode > 0
                                label: qsTr("Rebuild from")
                                CompactCombo {
                                    width: 170
                                    focusPolicy: Qt.NoFocus
                                    readonly property var values: [0.8333, 0.75, 0.6667, 0.5]
                                    model: [qsTr("900p (light)"), qsTr("810p"), qsTr("720p (recommended)"), qsTr("540p (strong)")]
                                    currentIndex: {
                                        let best = 2;
                                        for (let i = 0; i < values.length; i++)
                                            if (Math.abs(values[i] - store.vsrSmartScale) < 0.01) best = i;
                                        return best;
                                    }
                                    onActivated: (i) => store.vsrSmartScale = values[i]
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                visible: store.vsrMode > 0
                                Label { text: qsTr("Compare (left: original, right: AI)"); font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap }
                                Switch { checked: store.vsrCompare; focusPolicy: Qt.NoFocus; onToggled: store.vsrCompare = checked }
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: store.vsrMode > 0
                                wrapMode: Text.Wrap
                                font.pixelSize: 12
                                color: enhancer.active ? "#9BE22D" : "#FF9F0A"
                                text: {
                                    if (!enhancer.available)
                                        return qsTr("Not available on this PC: %1").arg(enhancer.errorString !== "" ? enhancer.errorString : qsTr("needs Windows and a D3D11 video driver"));
                                    if (enhancer.adapter !== "" && !enhancer.nvidia)
                                        return qsTr("No NVIDIA RTX graphics card found (%1). The picture is scaled normally.").arg(enhancer.adapter);
                                    if (enhancer.errorString !== "")
                                        return enhancer.errorString;
                                    if (enhancer.active && store.vsrMode === 1 && enhancer.innerSize.width < enhancer.sourceSize.width)
                                        return qsTr("Your screen is not larger than the capture, so RTX VSR works as Smart SR: %1 → %2 · %3 ms")
                                               .arg(enhancer.innerSize.width + "×" + enhancer.innerSize.height)
                                               .arg(enhancer.outputSize.width + "×" + enhancer.outputSize.height)
                                               .arg(enhancer.processMs.toFixed(1));
                                    if (enhancer.active)
                                        return qsTr("Active on %1 · %2 → %3 · %4 ms")
                                               .arg(enhancer.adapter)
                                               .arg(enhancer.innerSize.width + "×" + enhancer.innerSize.height)
                                               .arg(enhancer.outputSize.width + "×" + enhancer.outputSize.height)
                                               .arg(enhancer.processMs.toFixed(1));
                                    if (store.vsrMode === 1 && enhancer.sourceSize.width > 0)
                                        return qsTr("Your screen has the same resolution as the capture, so there is nothing to enlarge. Use Smart SR.");
                                    return qsTr("Starting...");
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: store.vsrMode > 0 && enhancer.nvidia
                                wrapMode: Text.Wrap
                                font.pixelSize: 11
                                opacity: 0.55
                                text: qsTr("Requires an RTX 20 series or newer card and a current driver. In the NVIDIA App turn on Graphics > RTX Video Enhancement > Super Resolution; the quality level (1-4) is also chosen there. Adds about one frame of delay.")
                            }
                        }
                        SettingCard {
                            iconPath: "qrc:/icons/vp-tune.svg"
                            tint: "#64D2FF"
                            title: qsTr("Fix washed-out colors")
                            subtitle: qsTr("Turn on if blacks look grey (limited RGB range). Or set PS5 Video Output > RGB Range to match.")
                            switchable: true
                            checked: store.levelsFix
                            onToggled: (on) => store.levelsFix = on
                        }
                        SettingCard {
                            iconPath: "qrc:/icons/vp-sparkle.svg"
                            tint: "#BF5AF2"
                            title: qsTr("Compression noise reduction")
                            subtitle: view.isMjpeg ? qsTr("This mode is MJPEG compressed: noise reduction helps.") : qsTr("This mode is uncompressed: not needed.")
                            CompactCombo {
                                Layout.fillWidth: true
                                focusPolicy: Qt.NoFocus
                                model: [qsTr("Off"), qsTr("Auto"), qsTr("On")]
                                currentIndex: store.denoiseMode
                                onActivated: (i) => store.denoiseMode = i
                            }
                        }
                    }

                    // ===== Audio =====
                    ColumnLayout {
                        visible: store.sideTab === 1
                        Layout.fillWidth: true
                        spacing: 10
                        SettingCard {
                            iconPath: "qrc:/icons/vp-volume.svg"
                            tint: "#30D158"
                            title: qsTr("AUDIO")
                            subtitle: monitor.running ? qsTr("Current audio latency: ~%1 ms.").arg(monitor.latencyMs) : ""
                            CompactCombo {
                                Layout.fillWidth: true
                                focusPolicy: Qt.NoFocus
                                model: [qsTr("No audio")].concat(view.audioInputs.map(a => a.description))
                                currentIndex: view.currentAudio ? view.indexOfDevice(view.audioInputs, view.currentAudio) + 1 : 0
                                onActivated: (i) => store.audioDeviceId = (i === 0 ? "__none__" : view.deviceId(view.audioInputs[i - 1]))
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                enabled: view.currentAudio !== null
                                IconImage { source: "qrc:/icons/vp-volume.svg"; sourceSize: Qt.size(20, 20); width: 20; height: 20; color: "#C8CAD0" }
                                Slider {
                                    Layout.fillWidth: true
                                    from: 0; to: 1
                                    value: store.volume
                                    focusPolicy: Qt.NoFocus
                                    onMoved: store.volume = value
                                }
                                Label { text: Math.round(store.volume * 100) + "%"; opacity: 0.7; Layout.preferredWidth: 40 }
                            }
                        }
                        SettingCard {
                            iconPath: "qrc:/icons/vp-tune.svg"
                            tint: "#BF5AF2"
                            title: qsTr("Lip sync: delay audio by %1 ms").arg(store.audioDelayMs)
                            subtitle: qsTr("If the sound comes before the picture, increase the delay until it matches.")
                            Slider {
                                Layout.fillWidth: true
                                enabled: view.currentAudio !== null
                                from: 0; to: 300; stepSize: 10
                                value: store.audioDelayMs
                                focusPolicy: Qt.NoFocus
                                onMoved: store.audioDelayMs = Math.round(value)
                            }
                        }
                    }

                    // ===== Recording =====
                    ColumnLayout {
                        visible: store.sideTab === 2
                        Layout.fillWidth: true
                        spacing: 10
                        SettingCard {
                            iconPath: "qrc:/icons/vp-replay.svg"
                            tint: view.accent
                            title: qsTr("Instant Replay")
                            subtitle: qsTr("Keeps the last moments in the background; save them any time with F9. Uses the graphics card's video encoder continuously.")
                            switchable: true
                            checked: store.replayEnabled
                            onToggled: (on) => store.replayEnabled = on
                            OptionRow {
                                visible: store.replayEnabled
                                label: qsTr("Replay length")
                                CompactCombo {
                                    width: 150
                                    focusPolicy: Qt.NoFocus
                                    readonly property var values: [30, 60, 120]
                                    model: [qsTr("30 seconds"), qsTr("1 minute"), qsTr("2 minutes")]
                                    currentIndex: Math.max(0, values.indexOf(store.replaySeconds))
                                    onActivated: (i) => store.replaySeconds = values[i]
                                }
                            }
                        }
                        SettingCard {
                            iconPath: "qrc:/icons/vp-record.svg"
                            tint: "#FF453A"
                            title: qsTr("RECORDING & INSTANT REPLAY")
                            subtitle: qsTr("Recordings and replays are saved to your Videos folder. The graphics card's hardware encoder (NVENC on NVIDIA) is used automatically when available.")
                            OptionRow {
                                label: qsTr("Video codec")
                                CompactCombo {
                                    width: 190
                                    focusPolicy: Qt.NoFocus
                                    enabled: !view.recording
                                    model: [qsTr("H.264 (most compatible)"), qsTr("HEVC (half the size)"), qsTr("AV1 (RTX 40, most efficient)")]
                                    currentIndex: store.recCodec
                                    onActivated: (i) => store.recCodec = i
                                }
                            }
                            OptionRow {
                                label: qsTr("Recording quality")
                                CompactCombo {
                                    width: 190
                                    focusPolicy: Qt.NoFocus
                                    enabled: !view.recording
                                    readonly property var values: [20, 40, 80]
                                    model: [qsTr("Good (20 Mbps)"), qsTr("High (40 Mbps)"), qsTr("Maximum (80 Mbps)")]
                                    currentIndex: Math.max(0, values.indexOf(store.recBitrateMbps))
                                    onActivated: (i) => store.recBitrateMbps = values[i]
                                }
                            }
                            Button {
                                visible: view.lastClip !== ""
                                flat: true
                                icon.source: "qrc:/icons/vp-folder.svg"
                                text: qsTr("Show last recording")
                                focusPolicy: Qt.NoFocus
                                onClicked: clipper.showInFolder(view.lastClip)
                            }
                        }
                    }

                    // ===== Translation =====
                    ColumnLayout {
                        visible: store.sideTab === 3
                        Layout.fillWidth: true
                        spacing: 10
                        SettingCard {
                            iconPath: "qrc:/icons/vp-translate.svg"
                            tint: view.accent2
                            title: qsTr("Translate to Turkish")
                            subtitle: qsTr("Reads the text on the screen and the spoken dialogue and shows them in Turkish. Shortcut: T")
                            switchable: true
                            checked: store.translateOn
                            onToggled: (on) => { if (on !== store.translateOn) view.toggleTranslate(); }
                            RowLayout {
                                Layout.fillWidth: true
                                Label { text: qsTr("Text on the screen"); font.pixelSize: 13; Layout.fillWidth: true }
                                Switch { checked: translator.textEnabled; focusPolicy: Qt.NoFocus; onToggled: translator.textEnabled = checked }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Label { text: qsTr("Spoken dialogue (subtitles)"); font.pixelSize: 13; Layout.fillWidth: true }
                                Switch { checked: translator.speechEnabled; enabled: translator.speechCompiled; focusPolicy: Qt.NoFocus; onToggled: translator.speechEnabled = checked }
                            }
                        }
                        SettingCard {
                            iconPath: "qrc:/icons/vp-sparkle.svg"
                            tint: "#64D2FF"
                            title: qsTr("Translator")
                            subtitle: translator.engine === 0
                                      ? qsTr("Runs on this PC, no internet needed after the download. Good for menus and descriptions; wording can be literal.")
                                      : qsTr("Understands context and game terms and gives natural Turkish. Needs internet; the AI service charges a small amount per use.")
                            CompactCombo {
                                Layout.fillWidth: true
                                focusPolicy: Qt.NoFocus
                                model: [qsTr("Offline (free)"), qsTr("Claude (API key)"), qsTr("OpenAI or compatible (API key)")]
                                currentIndex: translator.engine
                                onActivated: (i) => translator.engine = i
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                visible: translator.engine !== 0
                                spacing: 6
                                CompactField {
                                    Layout.fillWidth: true
                                    placeholderText: translator.engine === 1 ? qsTr("Claude API key (sk-ant-...)") : qsTr("API key")
                                    echoMode: TextInput.Password
                                    text: translator.apiKey
                                    onEditingFinished: translator.apiKey = text
                                }
                                CompactField {
                                    Layout.fillWidth: true
                                    placeholderText: qsTr("Model (default: %1)").arg(translator.engine === 1 ? "claude-haiku-5-5" : "gpt-4.1-mini")
                                    text: translator.apiModel
                                    onEditingFinished: translator.apiModel = text
                                }
                                CompactField {
                                    Layout.fillWidth: true
                                    visible: translator.engine === 2
                                    placeholderText: qsTr("Server address (default: https://api.openai.com/v1)")
                                    text: translator.apiBaseUrl
                                    onEditingFinished: translator.apiBaseUrl = text
                                }
                                Label {
                                    Layout.fillWidth: true
                                    wrapMode: Text.Wrap
                                    font.pixelSize: 11
                                    opacity: 0.55
                                    text: qsTr("The key is stored only on this PC. Speech is still recognised on this PC; only the text is sent for translation.")
                                }
                            }
                            CompactField {
                                Layout.fillWidth: true
                                placeholderText: qsTr("Game name (optional, e.g. Gran Turismo 7)")
                                text: translator.gameName
                                onEditingFinished: translator.gameName = text
                            }
                        }
                        SettingCard {
                            iconPath: "qrc:/icons/vp-update.svg"
                            tint: "#30D158"
                            title: qsTr("AI models")
                            subtitle: qsTr("Text recognition: %1").arg(translator.ocrAvailable ? translator.ocrInfo : qsTr("not available"))
                                      + (translator.lastLatencyMs > 0 ? "  ·  " + qsTr("last translation %1 ms").arg(translator.lastLatencyMs) : "")
                            Label {
                                visible: translator.engine === 0
                                text: (translator.textModelReady ? "✓  " : "•  ") + qsTr("Translation model (about 240 MB)")
                                color: translator.textModelReady ? "#30D158" : "white"
                                font.pixelSize: 13
                            }
                            Label {
                                Layout.fillWidth: true
                                text: (translator.speechModelReady ? "✓  " : "•  ") + qsTr("Speech model (about 190 MB)")
                                      + (translator.speechModelReady && translator.speechDevice !== "" ? "  ·  " + translator.speechDevice : "")
                                color: translator.speechModelReady ? "#30D158" : "white"
                                font.pixelSize: 13
                                elide: Text.ElideRight
                            }
                            ProgressBar {
                                Layout.fillWidth: true
                                visible: translator.downloading
                                value: translator.downloadProgress
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: translator.downloadText !== ""
                                wrapMode: Text.Wrap
                                font.pixelSize: 12
                                opacity: 0.7
                                text: translator.downloadText + (translator.downloading ? "  " + Math.round(translator.downloadProgress * 100) + "%" : "")
                            }
                            RowLayout {
                                spacing: 8
                                Button {
                                    visible: !translator.downloading && ((translator.engine === 0 && !translator.textModelReady) || !translator.speechModelReady)
                                    text: qsTr("Download models")
                                    highlighted: true
                                    focusPolicy: Qt.NoFocus
                                    Material.roundedScale: Material.FullScale
                                    onClicked: translator.downloadModels(translator.engine === 0, true)
                                }
                                Button {
                                    visible: translator.downloading
                                    text: qsTr("Cancel")
                                    flat: true
                                    focusPolicy: Qt.NoFocus
                                    onClicked: translator.cancelDownload()
                                }
                            }
                            Button {
                                visible: Qt.platform.os === "windows" && !translator.ocrEnglish
                                flat: true
                                text: qsTr("Install English text recognition (Windows)")
                                focusPolicy: Qt.NoFocus
                                onClicked: translator.installEnglishOcr()
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: translator.errorString !== "" || translator.status !== ""
                                wrapMode: Text.Wrap
                                font.pixelSize: 12
                                color: translator.errorString !== "" ? "#FF9F0A" : "white"
                                text: translator.errorString !== "" ? translator.errorString : translator.status
                            }
                        }
                    }

                    // ===== Source =====
                    ColumnLayout {
                        visible: store.sideTab === 4
                        Layout.fillWidth: true
                        spacing: 10
                        SettingCard {
                            iconPath: "qrc:/icons/vp-camera.svg"
                            tint: view.accent
                            title: qsTr("SOURCE")
                            subtitle: view.currentDevice ? view.currentDevice.description : ""
                            CompactCombo {
                                Layout.fillWidth: true
                                focusPolicy: Qt.NoFocus
                                model: view.videoInputs.map(d => d.description)
                                currentIndex: view.indexOfDevice(view.videoInputs, view.currentDevice)
                                onActivated: (i) => { store.videoDeviceId = view.deviceId(view.videoInputs[i]); store.formatKey = "auto"; store.audioDeviceId = "__auto__"; }
                            }
                        }
                        SettingCard {
                            iconPath: "qrc:/icons/vp-tune.svg"
                            tint: "#64D2FF"
                            title: qsTr("QUALITY")
                            subtitle: qsTr("Auto matches your screen (%1 × %2) so the picture is shown 1:1 without scaling, at the card's highest frame rate.").arg(view.screenW).arg(view.screenH)
                            CompactCombo {
                                id: modeBox
                                Layout.fillWidth: true
                                focusPolicy: Qt.NoFocus
                                model: view.useDshow
                                       ? [qsTr("Auto: %1").arg(view.dsLabel(dshow.autoKey))].concat(dshow.modes.map(m => m.label))
                                       : [qsTr("Auto: %1").arg(view.modeChoiceLabel(view.autoFormat))].concat(view.modes.map(f => view.modeChoiceLabel(f)))
                                currentIndex: {
                                    if (view.useDshow) {
                                        if (store.dsModeKey === "auto")
                                            return 0;
                                        for (let j = 0; j < dshow.modes.length; j++)
                                            if (dshow.modes[j].key === store.dsModeKey)
                                                return j + 1;
                                        return 0;
                                    }
                                    if (store.formatKey === "auto")
                                        return 0;
                                    for (let i = 0; i < view.modes.length; i++)
                                        if (view.modeKey(view.modes[i]) === store.formatKey)
                                            return i + 1;
                                    return 0;
                                }
                                onActivated: (i) => {
                                    if (view.useDshow)
                                        store.dsModeKey = (i === 0 ? "auto" : dshow.modes[i - 1].key);
                                    else
                                        store.formatKey = (i === 0 ? "auto" : view.modeKey(view.modes[i - 1]));
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Label { text: qsTr("Show every mode of the card"); font.pixelSize: 13; Layout.fillWidth: true }
                                Switch { id: allModesSwitch; focusPolicy: Qt.NoFocus }
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: allModesSwitch.checked
                                text: view.allFormatsText()
                                font.pixelSize: 11
                                font.family: "Consolas, Menlo, monospace"
                                opacity: 0.7
                                wrapMode: Text.Wrap
                            }
                        }
                        SettingCard {
                            visible: dshow.available
                            iconPath: "qrc:/icons/vp-sparkle.svg"
                            tint: "#30D158"
                            title: qsTr("Capture engine")
                            subtitle: qsTr("DirectShow + FFmpeg reads the card's own modes (like OBS) and decodes MJPEG itself: smoother, fewer dropped frames. Media Foundation is the old Windows path.")
                            CompactCombo {
                                Layout.fillWidth: true
                                focusPolicy: Qt.NoFocus
                                model: [qsTr("DirectShow + FFmpeg (recommended)"), qsTr("Windows Media Foundation")]
                                currentIndex: store.captureEngine
                                onActivated: (i) => { view.dsFailed = false; store.captureEngine = i; }
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: store.captureEngine === 0
                                wrapMode: Text.Wrap
                                font.pixelSize: 12
                                color: dshow.active ? "#30D158" : (dshow.errorString !== "" || view.dsFailed ? "#FF9F0A" : "white")
                                text: view.dsFailed ? qsTr("Could not be opened, Media Foundation is used: %1").arg(dshow.errorString)
                                      : dshow.errorString !== "" ? dshow.errorString
                                      : dshow.opening ? qsTr("Opening the card...")
                                      : dshow.active ? qsTr("Running: %1 · driver %2 fps · decode %3 ms").arg(dshow.currentMode.label || "").arg(dshow.deviceFps.toFixed(0)).arg(dshow.decodeMs.toFixed(1))
                                      : ""
                            }
                        }
                        SettingCard {
                            iconPath: "qrc:/icons/vp-pip.svg"
                            tint: "#FF9F0A"
                            title: qsTr("Show as 16:9")
                            subtitle: qsTr("The PS5 always sends 16:9. Turn on if your card delivers a slightly wider picture (e.g. 2048 × 1080) and the image looks stretched.")
                            switchable: true
                            checked: store.fixAspect
                            onToggled: (on) => store.fixAspect = on
                        }
                        SettingCard {
                            iconPath: "qrc:/icons/vp-fullscreen.svg"
                            tint: "#BF5AF2"
                            title: qsTr("Studio layout")
                            subtitle: qsTr("Preview, settings and live statistics side by side. Turn off for the clean full-picture game mode (M).")
                            switchable: true
                            checked: store.studioMode
                            onToggled: (on) => store.studioMode = on
                        }
                        SettingCard {
                            title: qsTr("SHORTCUTS")
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                font.pixelSize: 12
                                opacity: 0.6
                                lineHeight: 1.3
                                text: qsTr("F11 fullscreen · S screenshot · R record · F9 save replay · T translate · V RTX VSR · E picture mode · P mini window · M studio / game mode · Tab settings · H hide · Esc back")
                            }
                        }
                    }
                    Item { implicitHeight: 4 }
                }
            }
        }
    }

    // ---------- game mode: top-left live chip ----------
    Rectangle {
        anchors { left: parent.left; top: parent.top; margins: 22 }
        visible: view.live && !view.mini && !view.studio
        opacity: view.uiVisible ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 250 } }
        radius: height / 2
        color: view.panelColor
        border.color: view.hairline
        height: 44
        width: chipRow.implicitWidth + 32

        RowLayout {
            id: chipRow
            anchors.centerIn: parent
            spacing: 10
            Rectangle {
                width: 10; height: 10; radius: 5
                color: view.recording ? "#FF453A" : "#30D158"
                SequentialAnimation on opacity { running: view.recording; loops: Animation.Infinite; NumberAnimation { to: 0.25; duration: 600 } NumberAnimation { to: 1; duration: 600 } }
            }
            Label { text: view.recording ? qsTr("REC") : qsTr("LIVE"); font.bold: true; font.letterSpacing: 1.5; font.pixelSize: 14 }
            Label { text: "·"; opacity: 0.5 }
            Label { text: view.modeLabel(view.currentFormat) + "  ·  " + view.pixelFormatName(view.currentFormat); font.pixelSize: 14; opacity: 0.85 }
            Label { text: "·"; opacity: 0.5 }
            Label { text: view.enhance.name; font.pixelSize: 14; color: view.accent }
            Label { text: "·"; opacity: 0.5; visible: translator.enabled }
            Label { visible: translator.enabled; text: qsTr("TRANSLATION"); font.pixelSize: 14; font.bold: true; color: view.accent2 }
            Label { text: "·"; opacity: 0.5; visible: view.replayActive }
            Label {
                visible: view.replayActive
                text: view.recorderRunning ? qsTr("Replay %1 s").arg(store.replaySeconds) : qsTr("Replay starting...")
                font.pixelSize: 14
                color: view.recorderRunning ? "#30D158" : "#FF9F0A"
            }
        }
    }

    // ---------- game mode: floating control bar ----------
    Rectangle {
        id: controlBar
        visible: !view.studio
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: view.uiVisible ? (view.mini ? 12 : 28) : -height }
        Behavior on anchors.bottomMargin { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
        height: 72
        width: barRow.implicitWidth + 28
        radius: height / 2
        color: view.panelColor
        border.color: view.hairline

        HoverHandler { onHoveredChanged: if (hovered) { view.poke(); hideTimer.stop(); } else hideTimer.restart() }

        RowLayout {
            id: barRow
            anchors.centerIn: parent
            spacing: 6

            BarButton { iconPath: "qrc:/icons/vp-back.svg"; tip: qsTr("Back") + " (Esc)"; onClicked: view.close() }
            Rectangle { width: 1; height: 32; color: view.hairline; visible: view.currentDevice !== null }
            BarButton { iconPath: "qrc:/icons/vp-camera.svg"; tip: qsTr("Screenshot") + " (S)"; enabled: view.live; visible: view.currentDevice !== null; onClicked: view.takeScreenshot() }
            BarButton {
                iconPath: view.recording ? "qrc:/icons/vp-stop.svg" : "qrc:/icons/vp-record.svg"
                tip: (view.recording ? qsTr("Stop") : qsTr("Record")) + " (R)"
                enabled: view.live; visible: view.currentDevice !== null
                active: view.recording
                keepColors: true
                onClicked: view.toggleRecording()
            }
            BarButton {
                iconPath: "qrc:/icons/vp-replay.svg"
                tip: qsTr("Save the last %1 s").arg(store.replaySeconds) + " (F9)"
                visible: view.replayActive
                enabled: view.recorderRunning && !clipper.busy
                onClicked: view.saveReplay()
            }
            BarButton { iconPath: "qrc:/icons/vp-translate.svg"; tip: qsTr("Live translation") + " (T)"; active: store.translateOn; visible: view.currentDevice !== null; onClicked: view.toggleTranslate() }
            BarButton { iconPath: "qrc:/icons/vp-vsr.svg"; tip: qsTr("RTX Video Super Resolution") + " (V)"; active: store.vsrMode > 0; visible: view.currentDevice !== null; onClicked: view.toggleVsr() }
            BarButton { iconPath: "qrc:/icons/vp-sparkle.svg"; tip: qsTr("Picture: %1").arg(view.enhance.name) + " (E)"; active: store.enhanceMode > 0; visible: view.currentDevice !== null; onClicked: view.cycleEnhance() }
            BarButton { iconPath: "qrc:/icons/vp-tune.svg"; tip: qsTr("Settings") + " (Tab)"; active: view.panelOpen; visible: view.currentDevice !== null && !view.mini; onClicked: view.panelOpen = !view.panelOpen }
            BarButton { iconPath: "qrc:/icons/vp-pip.svg"; tip: (view.mini ? qsTr("Normal window") : qsTr("Mini window (always on top)")) + " (P)"; active: view.mini; visible: view.currentDevice !== null; onClicked: view.toggleMini() }
            BarButton { iconPath: "qrc:/icons/vp-studio.svg"; tip: qsTr("Studio layout") + " (M)"; visible: view.currentDevice !== null && !view.mini; onClicked: view.toggleStudio() }
            BarButton { iconPath: view.fullscreen ? "qrc:/icons/vp-fullscreen-exit.svg" : "qrc:/icons/vp-fullscreen.svg"; tip: (view.fullscreen ? qsTr("Window") : qsTr("Fullscreen")) + " (F11)"; onClicked: view.toggleFullscreen() }
        }
    }

    // ---------- status toast ----------
    Rectangle {
        anchors { horizontalCenter: stage.horizontalCenter; bottom: view.studio ? stage.bottom : controlBar.top; bottomMargin: 16 }
        width: Math.min(statusLabel.implicitWidth + 44, stage.width - 80)
        height: statusLabel.implicitHeight + 24
        radius: height > 60 ? 18 : height / 2
        color: view.panelColor
        border.color: view.hairline
        visible: view.statusText !== ""
        Label {
            id: statusLabel
            anchors.centerIn: parent
            width: Math.min(implicitWidth, stage.width - 124)
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            text: view.statusText
        }
    }

    Timer { id: hideTimer; interval: 3000; onTriggered: if (view.currentDevice && !view.panelOpen && !view.studio) view.uiVisible = false }
    Timer { id: statusTimer; interval: 5000; onTriggered: view.statusText = "" }
}
