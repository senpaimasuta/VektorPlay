// VektorPlay: first-run setup wizard (PS5 Remote Play), with network diagnostics.
import QtCore
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Controls.Material

import org.streetpea.chiaking

Rectangle {
    id: wizard
    color: "#0B0E1A"
    focus: true

    readonly property color accent: "#2FD8FF"
    readonly property color cardColor: "#131731"
    readonly property color hairline: "#1FFFFFFF"

    Settings {
        id: setupStore
        category: "setup"
        property bool wizardDone: false
    }

    property int step: 0          // 0 welcome, 1 prepare PS5, 2 find PS5, 3 register, 4 done
    readonly property int stepCount: 5
    property var selectedHost: null
    property int searchSeconds: 0

    // PS consoles found on the local network (not PSN-only entries)
    readonly property var localHosts: Chiaki.hosts.filter(h => h.display && h.address)
    readonly property bool selectedRegistered: {
        if (!selectedHost)
            return false;
        for (let i = 0; i < Chiaki.hosts.length; i++) {
            const h = Chiaki.hosts[i];
            if (h.address === selectedHost.address && h.registered)
                return true;
        }
        return false;
    }

    onLocalHostsChanged: {
        if (!selectedHost && localHosts.length === 1)
            selectedHost = localHosts[0];
    }
    onSelectedRegisteredChanged: if (selectedRegistered && step === 3) step = 4
    onStepChanged: {
        if (step === 2) {
            searchSeconds = 0;
            if (!Chiaki.discoveryEnabled)
                Chiaki.discoveryEnabled = true;
        }
    }

    function finish() {
        setupStore.wizardDone = true;
        root.closeSetupWizard();
    }

    function next() {
        if (step === 2 && selectedHost && selectedHost.registered) {
            step = 4;
            return;
        }
        if (step < stepCount - 1)
            step++;
    }

    function back() {
        if (step > 0)
            step--;
        else
            finish();
    }

    Keys.onEscapePressed: back()
    Keys.onBackPressed: back()
    StackView.onActivated: forceActiveFocus()

    Timer {
        interval: 1000
        repeat: true
        running: wizard.step === 2
        onTriggered: wizard.searchSeconds++
    }

    component Card: Rectangle {
        radius: 20
        color: wizard.cardColor
        border.color: wizard.hairline
    }

    component StepText: Label {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        font.pixelSize: 18
        lineHeight: 1.3
    }

    component NumberedRow: RowLayout {
        property int number: 1
        property string text
        property string hint: ""
        Layout.fillWidth: true
        spacing: 18
        Rectangle {
            Layout.alignment: Qt.AlignTop
            width: 40; height: 40; radius: 20
            color: "#1F2FD8FF"
            border.color: wizard.accent
            Label { anchors.centerIn: parent; text: parent.parent.number; font.bold: true; color: wizard.accent; font.pixelSize: 18 }
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            Label { Layout.fillWidth: true; wrapMode: Text.Wrap; text: parent.parent.text; font.pixelSize: 19; font.weight: Font.DemiBold }
            Label { Layout.fillWidth: true; wrapMode: Text.Wrap; visible: parent.parent.hint !== ""; text: parent.parent.hint; font.pixelSize: 15; opacity: 0.65 }
        }
    }

    ColumnLayout {
        anchors { fill: parent; margins: 40 }
        spacing: 24

        // ---- header with progress ----
        RowLayout {
            Layout.fillWidth: true
            spacing: 16
            Label {
                text: qsTr("First-time setup")
                font.pixelSize: 28
                font.weight: Font.DemiBold
            }
            Item { Layout.fillWidth: true }
            Repeater {
                model: wizard.stepCount
                delegate: Rectangle {
                    required property int index
                    Layout.preferredWidth: index === wizard.step ? 34 : 12
                    Layout.preferredHeight: 12
                    radius: 6
                    color: index <= wizard.step ? wizard.accent : "#33FFFFFF"
                }
            }
            Item { width: 20 }
            Button {
                flat: true
                text: qsTr("Skip setup")
                focusPolicy: Qt.NoFocus
                onClicked: wizard.finish()
            }
        }

        // ---- pages ----
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            // 0: welcome
            ColumnLayout {
                anchors.fill: parent
                visible: wizard.step === 0
                spacing: 28
                Item { Layout.fillHeight: true }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("Welcome to %1").arg(Qt.application.name)
                    font.pixelSize: 40
                    font.weight: Font.Bold
                }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("How do you want to play your PlayStation on this PC?")
                    font.pixelSize: 20
                    opacity: 0.7
                }
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    spacing: 24
                    Repeater {
                        model: [
                            { title: qsTr("Remote Play"), text: qsTr("Over your home network or the internet. No cables needed. Up to 1080p 60 fps."), action: "remote" },
                            { title: qsTr("Capture Card"), text: qsTr("PS5 HDMI -> capture card -> PC. Lowest latency, no network needed."), action: "capture" }
                        ]
                        delegate: Card {
                            required property var modelData
                            Layout.preferredWidth: 420
                            Layout.preferredHeight: 220
                            border.color: choiceHover.hovered ? wizard.accent : wizard.hairline
                            border.width: choiceHover.hovered ? 2 : 1
                            HoverHandler { id: choiceHover }
                            TapHandler {
                                onTapped: {
                                    if (modelData.action === "remote") {
                                        wizard.step = 1;
                                    } else {
                                        setupStore.wizardDone = true;
                                        root.closeSetupWizard();
                                        root.showCaptureCardView();
                                    }
                                }
                            }
                            ColumnLayout {
                                anchors { fill: parent; margins: 28 }
                                spacing: 12
                                Image {
                                    source: modelData.action === "remote" ? "qrc:/icons/vp-wifi.svg" : "qrc:/icons/capture-card.svg"
                                    sourceSize: Qt.size(48, 48)
                                }
                                Label { text: modelData.title; font.pixelSize: 24; font.weight: Font.DemiBold }
                                Label { Layout.fillWidth: true; wrapMode: Text.Wrap; text: modelData.text; font.pixelSize: 16; opacity: 0.7 }
                            }
                        }
                    }
                }
                Item { Layout.fillHeight: true }
            }

            // 1: prepare the PS5
            ColumnLayout {
                anchors.fill: parent
                visible: wizard.step === 1
                spacing: 24
                Label { text: qsTr("Prepare your PS5"); font.pixelSize: 32; font.weight: Font.DemiBold }
                StepText { opacity: 0.7; text: qsTr("Do this once on the console:") }
                Card {
                    Layout.fillWidth: true
                    Layout.preferredHeight: prepCol.implicitHeight + 56
                    ColumnLayout {
                        id: prepCol
                        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 28 }
                        spacing: 26
                        NumberedRow {
                            number: 1
                            text: qsTr("Turn on Remote Play")
                            hint: qsTr("PS5: Settings > System > Remote Play > Enable Remote Play")
                        }
                        NumberedRow {
                            number: 2
                            text: qsTr("Allow waking the PS5 from rest mode (recommended)")
                            hint: qsTr("PS5: Settings > System > Power Saving > Features Available in Rest Mode > turn on \"Stay Connected to the Internet\" and \"Enable Turning On PS5 from Network\"")
                        }
                        NumberedRow {
                            number: 3
                            text: qsTr("Connect the PS5 and this PC to the same router")
                            hint: qsTr("A cable for the PS5 gives the best picture. Guest Wi-Fi and VPNs can block the connection.")
                        }
                    }
                }
                Item { Layout.fillHeight: true }
            }

            // 2: find the PS5
            ColumnLayout {
                anchors.fill: parent
                visible: wizard.step === 2
                spacing: 20
                Label { text: qsTr("Find your PS5"); font.pixelSize: 32; font.weight: Font.DemiBold }
                RowLayout {
                    spacing: 14
                    BusyIndicator { running: wizard.step === 2; implicitWidth: 40; implicitHeight: 40 }
                    StepText {
                        text: wizard.localHosts.length > 0
                              ? qsTr("Found %n console(s). Select yours:", "", wizard.localHosts.length)
                              : qsTr("Searching your network for a PS5... (%1 s)").arg(wizard.searchSeconds)
                    }
                }

                ListView {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(contentHeight, 320)
                    visible: wizard.localHosts.length > 0
                    spacing: 12
                    clip: true
                    model: wizard.localHosts
                    delegate: Card {
                        required property var modelData
                        width: ListView.view.width
                        height: 96
                        readonly property bool selected: wizard.selectedHost && wizard.selectedHost.address === modelData.address
                        border.color: selected ? wizard.accent : wizard.hairline
                        border.width: selected ? 2 : 1
                        color: selected ? "#1D2348" : wizard.cardColor
                        TapHandler { onTapped: wizard.selectedHost = modelData }
                        RowLayout {
                            anchors { fill: parent; leftMargin: 26; rightMargin: 26 }
                            spacing: 18
                            Label { text: modelData.ps5 === undefined ? "IP" : (modelData.ps5 ? "PS5" : "PS4"); font.pixelSize: 22; font.bold: true; color: wizard.accent }
                            ColumnLayout {
                                spacing: 2
                                Label { text: modelData.name; font.pixelSize: 20; font.weight: Font.DemiBold }
                                Label { visible: modelData.address !== modelData.name; text: modelData.address; font.pixelSize: 14; opacity: 0.6 }
                            }
                            Item { Layout.fillWidth: true }
                            Label {
                                text: modelData.registered ? qsTr("Registered") : (modelData.state === "standby" ? qsTr("Standby") : (modelData.state === "ready" ? qsTr("Ready") : qsTr("Added manually")))
                                color: modelData.registered || modelData.state === "ready" ? "#30D158" : (modelData.state === "standby" ? "#FF9F0A" : "#9AA3C7")
                                font.bold: true
                            }
                        }
                    }
                }

                // diagnostics if nothing shows up
                Card {
                    Layout.fillWidth: true
                    Layout.preferredHeight: diagCol.implicitHeight + 48
                    visible: wizard.localHosts.length === 0 && wizard.searchSeconds >= 10
                    ColumnLayout {
                        id: diagCol
                        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 24 }
                        spacing: 10
                        Label { text: qsTr("No PS5 found yet. Check:"); font.pixelSize: 19; font.weight: Font.DemiBold; color: "#FF9F0A" }
                        Repeater {
                            model: [
                                qsTr("The PS5 is on or in rest mode with the network options from the previous step turned on."),
                                qsTr("The PC and the PS5 are on the same network (not a guest network; Wi-Fi \"AP/client isolation\" off)."),
                                qsTr("Windows Firewall allows %1 on private networks, and any VPN is turned off.").arg(Qt.application.name),
                                qsTr("Still nothing? Add the PS5 by its IP address: PS5 Settings > Network > Connection Status > View Connection Status.")
                            ]
                            delegate: Label {
                                required property string modelData
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                text: "•  " + modelData
                                font.pixelSize: 15
                                opacity: 0.8
                            }
                        }
                        RowLayout {
                            Layout.topMargin: 6
                            spacing: 12
                            Button {
                                text: qsTr("Add by IP address")
                                highlighted: true
                                Material.roundedScale: Material.FullScale
                                onClicked: root.showManualHostDialog()
                            }
                            Button {
                                text: qsTr("Search again")
                                flat: true
                                onClicked: {
                                    wizard.searchSeconds = 0;
                                    Chiaki.discoveryEnabled = false;
                                    Chiaki.discoveryEnabled = true;
                                }
                            }
                        }
                    }
                }
                Item { Layout.fillHeight: true }
            }

            // 3: register
            ColumnLayout {
                anchors.fill: parent
                visible: wizard.step === 3
                spacing: 22
                Label { text: qsTr("Link this PC with your PS5"); font.pixelSize: 32; font.weight: Font.DemiBold }
                StepText { opacity: 0.7; text: wizard.selectedHost ? (wizard.selectedHost.name === wizard.selectedHost.address ? qsTr("Console: %1").arg(wizard.selectedHost.address) : qsTr("Console: %1 (%2)").arg(wizard.selectedHost.name).arg(wizard.selectedHost.address)) : "" }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 24
                    Card {
                        Layout.fillWidth: true
                        Layout.preferredHeight: pinCol.implicitHeight + 56
                        border.color: wizard.accent
                        ColumnLayout {
                            id: pinCol
                            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 28 }
                            spacing: 16
                            Label { text: qsTr("With a PIN (recommended)"); font.pixelSize: 22; font.weight: Font.DemiBold; color: wizard.accent }
                            NumberedRow { number: 1; text: qsTr("On the PS5 open Settings > System > Remote Play > Link Device"); hint: qsTr("An 8-digit code appears on the TV.") }
                            NumberedRow { number: 2; text: qsTr("Click the button below and enter your PSN online ID and the code"); hint: qsTr("Use \"Public Lookup\" to fill in the account ID automatically.") }
                            Button {
                                text: qsTr("Enter the PIN")
                                highlighted: true
                                Material.roundedScale: Material.FullScale
                                enabled: wizard.selectedHost !== null
                                onClicked: root.showRegistDialog(wizard.selectedHost.address, wizard.selectedHost.ps5 !== false)
                            }
                        }
                    }
                    Card {
                        Layout.fillWidth: true
                        Layout.preferredHeight: pinCol.implicitHeight + 56
                        ColumnLayout {
                            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 28 }
                            spacing: 16
                            Label { text: qsTr("With your PSN account"); font.pixelSize: 22; font.weight: Font.DemiBold }
                            StepText {
                                font.pixelSize: 16
                                opacity: 0.75
                                text: qsTr("Signs in to PlayStation Network once. Needed for playing away from home without router setup. If the sign-in page does not open, the app switches to your normal browser.")
                            }
                            Button {
                                text: qsTr("Sign in to PSN")
                                Material.roundedScale: Material.FullScale
                                onClicked: root.showPSNTokenDialog(false)
                            }
                        }
                    }
                }
                StepText {
                    font.pixelSize: 15
                    opacity: 0.6
                    text: qsTr("This page moves on by itself when the PS5 is linked.")
                }
                Item { Layout.fillHeight: true }
            }

            // 4: done
            ColumnLayout {
                anchors.fill: parent
                visible: wizard.step === 4
                spacing: 24
                Item { Layout.fillHeight: true }
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    width: 110; height: 110; radius: 55
                    color: "#2630D158"
                    border.color: "#30D158"
                    border.width: 3
                    Label { anchors.centerIn: parent; text: "✓"; font.pixelSize: 58; color: "#30D158" }
                }
                Label { Layout.alignment: Qt.AlignHCenter; text: qsTr("You're all set!"); font.pixelSize: 36; font.weight: Font.Bold }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 760
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    font.pixelSize: 18
                    opacity: 0.75
                    text: qsTr("Double-click your PS5 on the main screen to start playing. Tip: the quality profiles are in Settings > Stream, and the stream menu opens with L1 + R1 + L3 + R3.")
                }
                Button {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("Start playing")
                    highlighted: true
                    Material.roundedScale: Material.FullScale
                    leftPadding: 40; rightPadding: 40
                    onClicked: wizard.finish()
                }
                Item { Layout.fillHeight: true }
            }
        }

        // ---- footer navigation ----
        RowLayout {
            Layout.fillWidth: true
            visible: wizard.step > 0 && wizard.step < wizard.stepCount - 1
            Button {
                text: qsTr("Back")
                flat: true
                onClicked: wizard.back()
            }
            Item { Layout.fillWidth: true }
            Button {
                text: wizard.step === 2 && wizard.selectedHost && wizard.selectedHost.registered ? qsTr("Finish") : (wizard.step === 3 ? qsTr("Do it later") : qsTr("Next"))
                highlighted: true
                Material.roundedScale: Material.FullScale
                leftPadding: 36; rightPadding: 36
                enabled: wizard.step !== 2 || wizard.selectedHost !== null
                onClicked: wizard.next()
            }
        }
    }
}
