import QtCore
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Controls.Material

import org.streetpea.chiaking

Pane {
    padding: 0
    id: consolePane
    // VektorPlay
    Settings {
        id: setupStore
        category: "setup"
        property bool wizardDone: false
    }
    readonly property int visibleHostCount: Chiaki.hosts.filter(h => h.display).length
    readonly property bool anyRegisteredHost: Chiaki.hosts.some(h => h.registered)

    StackView.onActivated: {
        forceActiveFocus(Qt.TabFocusReason);
        if(!Chiaki.autoConnect && !root.initialAsk && !Chiaki.window.directStream)
        {
            root.initialAsk = true;
            if(!setupStore.wizardDone && !anyRegisteredHost)
                root.showSetupWizard();
            else if(Chiaki.settings.addSteamShortcutAsk && (typeof Chiaki.createSteamShortcut === "function"))
                root.showRemindDialog(qsTr("Official Steam artwork + controller layout"), qsTr("Would you like to either create a new non-Steam game for %1\nor update an existing non-Steam game with the official artwork and controller layout?").arg(Qt.application.name) + "\n\n" + qsTr("(Note: If you select no now and want to do this later, click the button or press R3 from the main menu.)"), false, () => root.showSteamShortcutDialog(true));
            else if(Chiaki.settings.remotePlayAsk)
            {
                if(!Chiaki.settings.psnRefreshToken || !Chiaki.settings.psnAuthToken || !Chiaki.settings.psnAuthTokenExpiry || !Chiaki.settings.psnAccountId)
                    root.showRemindDialog(qsTr("Remote Play via PSN"), qsTr("Would you like to connect to PSN?\nThis enables:\n- Automatic registration\n- Playing outside of your home network without port forwarding?") + "\n\n" + qsTr("(Note: If you select no now and want to do this later, go to the Config section of the settings.)"), true, () => root.showPSNTokenDialog(false));
                else
                    Chiaki.settings.remotePlayAsk = false;
            }
        }
    }
    Keys.onUpPressed: {
        if(hostsView.currentItem && hostsView.currentItem.visible)
        {
            hostsView.decrementCurrentIndex()
            while(!hostsView.currentItem.visible)
                hostsView.decrementCurrentIndex()
        }
    }
    Keys.onDownPressed: {
        if(hostsView.currentItem && hostsView.currentItem.visible)
        {
            hostsView.incrementCurrentIndex()
            while(!hostsView.currentItem.visible)
                 hostsView.incrementCurrentIndex()
        }
    }
    Keys.onMenuPressed: settingsButton.clicked()
    Keys.onReturnPressed: if (hostsView.currentItem) hostsView.currentItem.connectToHost()
    Keys.onYesPressed: if (hostsView.currentItem) hostsView.currentItem.wakeUpHost()
    Keys.onNoPressed: if (hostsView.currentItem) hostsView.currentItem.deleteHost()
    Keys.onEscapePressed: root.showConfirmDialog(qsTr("Quit"), qsTr("Are you sure you want to quit?"), () => Qt.quit())
    Keys.onPressed: (event) => {
        if (event.modifiers)
            return;
        switch (event.key) {
        case Qt.Key_PageUp:
            if (hostsView.currentItem) hostsView.currentItem.setConsolePin();
            event.accepted = true;
            break;
        case Qt.Key_PageDown:
            if (Chiaki.settings.psnAuthToken) Chiaki.refreshPsnToken();
            event.accepted = true;
            break;
        case Qt.Key_F1:
            if (typeof Chiaki.createSteamShortcut === "function") root.showSteamShortcutDialog(false);
            event.accepted = true;
            break;
        case Qt.Key_F2:
            root.showManualHostDialog();
            event.accepted = true;
            break;
        }
    }

    ToolBar {
        id: toolBar
        anchors {
            top: parent.top
            left: parent.left
            right: parent.right
        }
        height: 80
        background: Rectangle {
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#171C3A" }
                GradientStop { position: 1.0; color: "#10142A" }
            }
            Rectangle { anchors { left: parent.left; right: parent.right; bottom: parent.bottom } height: 1; color: "#1FFFFFFF" }
        }

        RowLayout {
            anchors {
                fill: parent
                leftMargin: 10
                rightMargin: 10
            }

            Button {
                Layout.fillHeight: true
                Layout.preferredWidth: 100
                flat: true
                text: "×"
                font.pixelSize: 60
                focusPolicy: Qt.NoFocus
                onClicked: Qt.quit()
                Material.roundedScale: Material.SmallScale
            }

            Item { Layout.fillWidth: true }

            Button {
                Layout.fillHeight: true
                Layout.preferredWidth: 350
                flat: true
                text: qsTr("Create Steam Shortcut")
                focusPolicy: Qt.NoFocus
                onClicked: root.showSteamShortcutDialog(false)
                Material.roundedScale: Material.SmallScale
                visible: typeof Chiaki.createSteamShortcut === "function"
                Image {
                    anchors {
                        right: parent.right
                        verticalCenter: parent.verticalCenter
                        leftMargin: 12
                    }
                    width: 28
                    height: 28
                    sourceSize: Qt.size(width, height)
                    source: "qrc:/icons/l3.svg"
                }
            }

            Button {
                Layout.fillHeight: true
                Layout.preferredWidth: 400
                flat: true
                text: qsTr("Refresh PSN Hosts")
                icon.source: "qrc:/icons/r1.svg"
                focusPolicy: Qt.NoFocus
                onClicked: Chiaki.refreshPsnToken();
                Material.roundedScale: Material.SmallScale
                visible: Chiaki.settings.psnAuthToken
            }

            Button {
                Layout.fillHeight: true
                Layout.preferredWidth: 400
                flat: true
                focusPolicy: Qt.NoFocus
                Material.roundedScale: Material.SmallScale
                visible: !Chiaki.settings.psnAuthToken
            }

            Button {
                Layout.fillHeight: true
                Layout.preferredWidth: 300
                flat: true
                text: qsTr("Add Manual Host")
                focusPolicy: Qt.NoFocus
                onClicked: root.showManualHostDialog()
                Material.roundedScale: Material.SmallScale
                Image {
                    anchors {
                        left: parent.left
                        verticalCenter: parent.verticalCenter
                        leftMargin: 12
                    }
                    width: 28
                    height: 28
                    sourceSize: Qt.size(width, height)
                    source: "qrc:/icons/r3.svg"
                }
            }

            Button {
                id: setupWizardButton
                Layout.fillHeight: true
                Layout.preferredWidth: 76
                flat: true
                icon.source: "qrc:/icons/vp-wizard.svg"
                icon.width: 40
                icon.height: 40
                focusPolicy: Qt.NoFocus
                onClicked: root.showSetupWizard()
                Material.roundedScale: Material.SmallScale
                ToolTip.visible: hovered
                ToolTip.delay: 500
                ToolTip.text: qsTr("Setup wizard")
            }

            Button {
                id: captureCardButton
                Layout.fillHeight: true
                Layout.preferredWidth: 230
                flat: true
                text: qsTr("Capture Card")
                icon.source: "qrc:/icons/capture-card.svg"
                icon.width: 34
                icon.height: 34
                focusPolicy: Qt.NoFocus
                onClicked: root.showCaptureCardView()
                Material.roundedScale: Material.SmallScale
            }

            Button {
                id: settingsButton
                Layout.fillHeight: true
                Layout.preferredWidth: 100
                flat: true
                icon.source: "qrc:/icons/settings-20px.svg";
                icon.width: 50
                icon.height: 50
                focusPolicy: Qt.NoFocus
                onClicked: root.showSettingsDialog()
                Material.roundedScale: Material.SmallScale
            }
        }
    }

    // VektorPlay: update banner
    Rectangle {
        id: updateBanner
        anchors {
            top: toolBar.bottom
            left: parent.left
            right: parent.right
            margins: visible ? 16 : 0
        }
        visible: root.updateInfo !== null
        height: visible ? 72 : 0
        radius: 16
        color: "#16304A"
        border.color: "#2FD8FF"
        RowLayout {
            anchors { fill: parent; leftMargin: 20; rightMargin: 12 }
            spacing: 14
            Image { source: "qrc:/icons/vp-update.svg"; sourceSize: Qt.size(32, 32) }
            Label {
                Layout.fillWidth: true
                elide: Text.ElideRight
                font.pixelSize: 18
                text: root.updateInfo ? qsTr("A new version of %1 is available: %2 (you have %3)").arg(Qt.application.name).arg(root.updateInfo.version).arg(Qt.application.version) : ""
            }
            Button {
                text: qsTr("What's new?")
                flat: true
                focusPolicy: Qt.NoFocus
                onClicked: Qt.openUrlExternally(root.updateInfo.notesUrl)
            }
            Button {
                text: qsTr("Download")
                highlighted: true
                focusPolicy: Qt.NoFocus
                Material.roundedScale: Material.FullScale
                onClicked: Qt.openUrlExternally(root.updateInfo.url)
            }
            Button {
                text: qsTr("Later")
                flat: true
                focusPolicy: Qt.NoFocus
                onClicked: root.dismissUpdate()
            }
        }
    }

    // VektorPlay: shown while no console is listed
    Rectangle {
        id: emptyState
        z: 2
        anchors.centerIn: hostsView
        width: Math.min(parent.width - 80, 900)
        height: emptyCol.implicitHeight + 56
        radius: 22
        color: "#131731"
        border.color: "#1FFFFFFF"
        visible: consolePane.visibleHostCount === 0
        ColumnLayout {
            id: emptyCol
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 28 }
            spacing: 10
            Label {
                text: Chiaki.discoveryEnabled ? qsTr("Looking for your PS5...") : qsTr("Console search is off")
                font.pixelSize: 26
                font.weight: Font.DemiBold
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                opacity: 0.7
                font.pixelSize: 16
                text: Chiaki.discoveryEnabled
                      ? qsTr("If it does not appear within a few seconds:")
                      : qsTr("Turn on the search button at the bottom left, or add the console by IP address.")
            }
            Repeater {
                model: Chiaki.discoveryEnabled ? [
                    qsTr("Turn on Remote Play on the PS5: Settings > System > Remote Play."),
                    qsTr("The PC and the PS5 must be on the same network (not a guest network, VPN off)."),
                    qsTr("Allow %1 in Windows Firewall for private networks.").arg(Qt.application.name),
                    qsTr("Find the PS5's IP: Settings > Network > Connection Status > View Connection Status.")
                ] : []
                delegate: Label {
                    required property string modelData
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    font.pixelSize: 15
                    opacity: 0.85
                    text: "•  " + modelData
                }
            }
            RowLayout {
                Layout.topMargin: 8
                spacing: 12
                Button {
                    text: qsTr("Setup wizard")
                    highlighted: true
                    focusPolicy: Qt.NoFocus
                    Material.roundedScale: Material.FullScale
                    onClicked: root.showSetupWizard()
                }
                Button {
                    text: qsTr("Add by IP address")
                    flat: true
                    focusPolicy: Qt.NoFocus
                    onClicked: root.showManualHostDialog()
                }
                Button {
                    text: qsTr("Capture Card")
                    flat: true
                    focusPolicy: Qt.NoFocus
                    onClicked: root.showCaptureCardView()
                }
            }
        }
    }

    ListView {
        id: hostsView
        keyNavigationWraps: true
        anchors {
            top: updateBanner.bottom
            left: parent.left
            right: parent.right
            bottom: parent.bottom
            bottomMargin: 50
        }
        clip: true
        spacing: 4
        topMargin: 16
        model: Chiaki.hosts
        onCountChanged: {
            if(!hostsView.currentItem)
                hostsView.incrementCurrentIndex();
            if(!hostsView.currentItem)
                return;
            if(!hostsView.currentItem.visible)
            {
                for(var i = 0; i < hostsView.count; i++)
                {
                    hostsView.incrementCurrentIndex()
                    if(hostsView.currentItem.visible)
                    {
                        break;
                    }
                }
            }
        }
        delegate: ItemDelegate {
            visible: modelData.display
            id: delegate
            width: parent ? parent.width : 0
            height: modelData.display ? 176 : 0
            highlighted: ListView.isCurrentItem
            onClicked: connectToHost()

            // VektorPlay: card style
            background: Item {
                Rectangle {
                    anchors { fill: parent; leftMargin: 24; rightMargin: 24; topMargin: 6; bottomMargin: 6 }
                    radius: 22
                    color: delegate.highlighted ? "#1D2348" : (delegate.hovered ? "#181D3B" : "#131731")
                    border.width: delegate.highlighted ? 2 : 1
                    border.color: delegate.highlighted ? Material.accent : "#1AFFFFFF"
                    Behavior on color { ColorAnimation { duration: 150 } }
                }
            }

            function connectToHost() {
                if(modelData.discovered)
                    Chiaki.connectToHost(index, modelData.name);
                else
                    Chiaki.connectToHost(index);
            }

            function wakeUpHost() {
                if(!modelData.discovered && !modelData.duid)
                    Chiaki.wakeUpHost(index);
            }

            function deleteHost() {
                if (modelData.manual)
                    root.showConfirmDialog(qsTr("Delete Console"), qsTr("Are you sure you want to delete this console?"), () => {Chiaki.deleteHost(index)});
                        
                else if (modelData.discovered && !modelData.registered)
                    root.showConfirmDialog(qsTr("Hide Console"), qsTr("Are you sure you want to hide this console?") + "\n\n" + qsTr("Note: You can unhide from the Consoles section of the Settings under Hidden Consoles"), () => Chiaki.hideHost(modelData.mac, modelData.name));

            }

            function setConsolePin() {
                root.showConsolePinDialog(index);
            }

            RowLayout {
                anchors {
                    fill: parent
                    leftMargin: 56
                    rightMargin: 40
                    topMargin: 18
                    bottomMargin: 18
                }
                spacing: 40

                Image {
                    Layout.fillHeight: true
                    Layout.preferredWidth: 150
                    fillMode: Image.PreserveAspectFit
                    source: "image://svg/console-ps" + (modelData.ps5 ? "5" : "4") + (modelData.state == "standby" ? "#light_standby" : "#light_on")
                    sourceSize: Qt.size(width, height)
                }

                ColumnLayout {
                    Layout.alignment: Qt.AlignLeft | Qt.AlignVCenter
                    spacing: 6

                    RowLayout {
                        spacing: 12
                        Label {
                            text: modelData.name ? modelData.name : (modelData.ps5 ? "PS5" : "PS4")
                            font.pixelSize: 26
                            font.weight: Font.DemiBold
                        }
                        Rectangle {
                            visible: !modelData.duid
                            radius: height / 2
                            height: 26
                            width: stateLabel.implicitWidth + 22
                            color: modelData.state == "ready" ? "#2630D158" : (modelData.state == "standby" ? "#26FF9F0A" : "#1AFFFFFF")
                            border.color: modelData.state == "ready" ? "#8030D158" : (modelData.state == "standby" ? "#80FF9F0A" : "#33FFFFFF")
                            Label {
                                id: stateLabel
                                anchors.centerIn: parent
                                font.pixelSize: 13
                                font.bold: true
                                color: modelData.state == "ready" ? "#30D158" : (modelData.state == "standby" ? "#FF9F0A" : "#C0FFFFFF")
                                text: modelData.state == "ready" ? qsTr("Ready") : (modelData.state == "standby" ? qsTr("Standby") : (modelData.registered ? qsTr("Registered") : qsTr("Not registered")))
                            }
                        }
                    }

                Label {
                    opacity: 0.65
                    font.pixelSize: 15
                    lineHeight: 1.15
                    text: {
                        let t = "";
                        if (modelData.address)
                            t += qsTr("Address: %1").arg(Chiaki.settings.streamerMode ? "hidden" : modelData.address);
                        if (modelData.mac)
                            t += "\n" + qsTr("ID: %1 (%2)").arg(Chiaki.settings.streamerMode ? "hidden" : modelData.mac).arg(modelData.registered ? qsTr("registered") : qsTr("unregistered"));
                        if (modelData.duid)
                        {
                            if(modelData.discovered)
                                t += "\n" + qsTr("Automatic Registration Available");
                            else
                                t += "\n" + qsTr("Remote Connection via PSN");
                        } 
                        else
                        {
                            t += "\n";
                            if(modelData.discovered)
                            {
                                if(modelData.manual)
                                    t += qsTr("discovered + manual")
                                else
                                    t += qsTr("discovered");
                            }
                            else
                                t += qsTr("manual");
                        }
                        return t;
                    }
                }
                }

                Label {
                    Layout.alignment: Qt.AlignLeft | Qt.AlignVCenter
                    opacity: 0.8
                    font.pixelSize: 15
                    text: {
                        let t = "";
                        if(modelData.duid || !modelData.discovered)
                            return t;
                        if (modelData.app)
                            t += qsTr("App: %1").arg(modelData.app);
                        if (modelData.titleId)
                            t += "\n" + qsTr("Title ID: %1").arg(modelData.titleId);
                        return t;
                    }
                }

                Item { Layout.fillWidth: true }

                ColumnLayout {
                    Layout.fillHeight: true
                    spacing: 0

                    Button {
                        Layout.alignment: Qt.AlignCenter
                        text: modelData.manual ? qsTr("Delete") : qsTr("Hide")
                        flat: true
                        padding: 20
                        leftPadding: delegate.highlighted ? 50 : undefined
                        focusPolicy: Qt.NoFocus
                        visible: modelData.manual || (modelData.discovered && !modelData.registered)
                        onClicked: delegate.deleteHost()
                        Material.roundedScale: Material.SmallScale

                        Image {
                            anchors {
                                left: parent.left
                                verticalCenter: parent.verticalCenter
                                leftMargin: 12
                            }
                            width: 28
                            height: 28
                            sourceSize: Qt.size(width, height)
                            source: root.controllerButton("box")
                            visible: delegate.highlighted
                        }
                    }

                    Button {
                        Layout.alignment: Qt.AlignCenter
                        text: qsTr("Wake Up")
                        flat: true
                        padding: 20
                        leftPadding: delegate.highlighted ? 50 : undefined
                        visible: modelData.registered && !modelData.duid && !modelData.discovered
                        focusPolicy: Qt.NoFocus
                        onClicked: delegate.wakeUpHost()
                        Material.roundedScale: Material.SmallScale

                        Image {
                            anchors {
                                left: parent.left
                                verticalCenter: parent.verticalCenter
                                leftMargin: 12
                            }
                            width: 28
                            height: 28
                            sourceSize: Qt.size(width, height)
                            source: root.controllerButton("pyramid")
                            visible: delegate.highlighted
                        }
                    }

                    Button {
                        Layout.alignment: Qt.AlignCenter
                        text: qsTr("Update Console Pin")
                        flat: true
                        padding: 20
                        leftPadding: delegate.highlighted ? 50 : undefined
                        visible: modelData.registered
                        focusPolicy: Qt.NoFocus
                        onClicked: delegate.setConsolePin()
                        Material.roundedScale: Material.SmallScale

                        Image {
                            anchors {
                                left: parent.left
                                verticalCenter: parent.verticalCenter
                                leftMargin: 12
                            }
                            width: 28
                            height: 28
                            sourceSize: Qt.size(width, height)
                            source: "qrc:/icons/l1.svg"
                            visible: delegate.highlighted
                        }
                    }
                } 
            } 
        }
    }     

    RoundButton {
        anchors {
            left: parent.left
            bottom: parent.bottom
            margins: 20
        }
        icon.source: "qrc:/icons/discover-" + (checked ? "" : "off-") + "24px.svg"
        icon.width: 50
        icon.height: 50
        padding: 20
        focusPolicy: Qt.NoFocus
        checkable: true
        checked: Chiaki.discoveryEnabled
        onToggled: Chiaki.discoveryEnabled = !Chiaki.discoveryEnabled
        Material.background: Material.accent
    }

    Label {
        anchors {
            right: parent.right
            bottom: parent.bottom
            margins: 20
        }
        text: Qt.application.version
    }

    Image {
        id: logoImage
        anchors.centerIn: parent
        source: "qrc:/icons/chiaking-logo-white.svg"
        sourceSize: Qt.size(Math.min(parent.width, parent.height) / 2, Math.min(parent.width, parent.height) / 2)

        PropertyAnimation {
            target: logoImage
            property: "opacity"
            from: 0.05
            to: 0.20
            duration: 1000
            easing.type: Easing.OutCubic
            running: true
        }
    }
}
