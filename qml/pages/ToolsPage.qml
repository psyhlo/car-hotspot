import QtQuick 2.0
import Sailfish.Silica 1.0

Page {
    id: toolsPage
    allowedOrientations: Orientation.All

    // Used only by the screenshot mode (CARHOTSPOT_SHOTDIR in main.cpp).
    function devPrepare(step) {
        if (step === 3) {
            toolsFlickable.contentY = Math.max(0, toolsFlickable.contentHeight - toolsFlickable.height)
        }
        console.log("ToolsPage devPrepare", step, "contentHeight", toolsFlickable.contentHeight,
                    "height", toolsFlickable.height, "contentY", toolsFlickable.contentY)
    }

    SilicaFlickable {
        id: toolsFlickable
        anchors.fill: parent
        contentHeight: contentCol.height + Theme.paddingLarge

        PullDownMenu {
            MenuItem {
                text: qsTr("Refresh Status")
                onClicked: {
                    bluetoothManager.refreshDevices()
                    hotspotManager.checkStatus()
                    hotspotManager.refreshTetheringClients()
                    systemMonitor.refreshStatus()
                    appController.checkDaemonStatus()
                    appController.reloadSharedLog()
                }
            }
        }

        Column {
            id: contentCol
            width: toolsPage.width
            spacing: Theme.paddingMedium

            PageHeader {
                title: qsTr("Manual Control & Diagnostics")
            }

            SectionHeader {
                text: qsTr("Bluetooth Subsystem Recovery")
            }

            Label {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.horizontalPageMargin
                anchors.rightMargin: Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                color: Theme.secondaryColor
                font.pixelSize: Theme.fontSizeExtraSmall
                text: qsTr("Performs a low-level reset of the Bluetooth daemon, unblocks kernel rfkill state, and re-initializes ConnMan. Use this if the Bluetooth connection hangs or the system toggle gets stuck.")
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                enabled: !bluetoothManager.isRestartingBluetooth
                text: bluetoothManager.isRestartingBluetooth
                      ? qsTr("Restarting Bluetooth...")
                      : qsTr("Restart Bluetooth Subsystem")
                onClicked: {
                    appController.restartBluetooth()
                }
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Small
                running: bluetoothManager.isRestartingBluetooth
                visible: running
            }

            Label {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: bluetoothManager.isRestartingBluetooth
                color: Theme.highlightColor
                font.pixelSize: Theme.fontSizeSmall
                text: qsTr("Recovering Bluetooth subsystem...")
            }

            // Same notice as on the main page: this build has no background service.
            Column {
                visible: !appController.serviceBuild
                width: toolsPage.width - 2 * Theme.horizontalPageMargin
                anchors.horizontalCenter: toolsPage.horizontalCenter
                spacing: Theme.paddingSmall

                Label {
                    width: parent.width
                    text: qsTr("Background automation is available in the OpenRepos version")
                    color: Theme.highlightColor
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.Wrap
                }

                Label {
                    width: parent.width
                    text: qsTr("This version monitors the car while the app is running (also in background). The OpenRepos version adds a user service that starts on boot and works after the app is closed.")
                    color: Theme.secondaryColor
                    wrapMode: Text.Wrap
                    font.pixelSize: Theme.fontSizeExtraSmall
                }

                Button {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("Open OpenRepos page")
                    onClicked: Qt.openUrlExternally(appController.openReposUrl)
                }
            }

            SectionHeader {
                text: qsTr("Hotspot Manual Control")
            }

            Label {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.horizontalPageMargin
                anchors.rightMargin: Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                color: Theme.secondaryColor
                font.pixelSize: Theme.fontSizeExtraSmall
                text: qsTr("Current State: ") + (hotspotManager.isHotspotActive ? qsTr("Hotspot ACTIVE") : qsTr("Hotspot INACTIVE"))
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: hotspotManager.isHotspotActive ? qsTr("Turn Hotspot OFF") : qsTr("Turn Hotspot ON")
                onClicked: appController.toggleHotspotManual(!hotspotManager.isHotspotActive)
            }

            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: Theme.paddingMedium

                Button {
                    preferredWidth: (toolsPage.width - 2 * Theme.horizontalPageMargin - Theme.paddingMedium) / 2
                    text: qsTr("Restart Hotspot")
                    onClicked: appController.restartHotspotManual()
                }

                Button {
                    preferredWidth: (toolsPage.width - 2 * Theme.horizontalPageMargin - Theme.paddingMedium) / 2
                    text: qsTr("New Password")
                    onClicked: appController.rotateHotspotPassphrase()
                }
            }

            Label {
                visible: hotspotManager.tetheringIdentifier.length > 0
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.horizontalPageMargin
                anchors.rightMargin: Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                color: Theme.secondaryColor
                font.pixelSize: Theme.fontSizeExtraSmall
                text: qsTr("SSID: %1").arg(hotspotManager.tetheringIdentifier)
                      + (hotspotManager.tetheringPassphrase.length > 0
                         ? "  •  " + qsTr("Password: %1").arg(hotspotManager.tetheringPassphrase)
                         : "")
            }

            TextSwitch {
                visible: appController.serviceBuild
                text: qsTr("Fixed Hotspot MAC address")
                description: qsTr("Keep a constant Hotspot BSSID (derived from Wi-Fi hardware MAC) so car head units reconnect faster. Applies on next Hotspot start.")
                checked: appController.fixedHotspotMac
                onCheckedChanged: appController.fixedHotspotMac = checked
            }

            SectionHeader {
                text: qsTr("Connected Hotspot Clients (%1)").arg(hotspotManager.tetheringClientsCount)
            }

            Label {
                visible: hotspotManager.tetheringClientsCount === 0
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.horizontalPageMargin
                anchors.rightMargin: Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                color: Theme.secondaryColor
                font.pixelSize: Theme.fontSizeExtraSmall
                text: hotspotManager.isHotspotActive
                      ? qsTr("No clients currently connected to the hotspot.")
                      : qsTr("Hotspot is currently inactive.")
            }

            Repeater {
                model: hotspotManager.tetheringClients

                delegate: Item {
                    width: toolsPage.width
                    height: clientRow.height + Theme.paddingSmall * 2

                    property bool isBlocked: appController.blockedHotspotMacs.indexOf(modelData.mac) !== -1

                    Row {
                        id: clientRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.horizontalPageMargin
                        anchors.rightMargin: Theme.horizontalPageMargin
                        spacing: Theme.paddingSmall

                        Column {
                            width: parent.width - blockClientBtn.width - Theme.paddingSmall
                            anchors.verticalCenter: parent.verticalCenter

                            Label {
                                width: parent.width
                                text: (modelData.address && modelData.address.length > 0
                                       ? modelData.address
                                       : qsTr("Pending IP"))
                                      + (modelData.band && modelData.band.length > 0
                                         ? "  •  " + modelData.band
                                         : (modelData.technology ? "  •  " + modelData.technology.toUpperCase() : ""))
                                color: isBlocked ? "#ff6b6b" : Theme.primaryColor
                                font.pixelSize: Theme.fontSizeSmall
                                truncationMode: TruncationMode.Fade
                            }

                            Label {
                                width: parent.width
                                text: modelData.mac + (isBlocked ? "  [" + qsTr("BLOCKED") + "]" : "")
                                color: isBlocked ? "#ff6b6b" : Theme.secondaryColor
                                font.pixelSize: Theme.fontSizeExtraSmall
                                truncationMode: TruncationMode.Fade
                            }
                        }

                        Button {
                            id: blockClientBtn
                            preferredWidth: Theme.buttonWidthExtraSmall
                            anchors.verticalCenter: parent.verticalCenter
                            text: isBlocked ? qsTr("Unblock") : qsTr("Block")
                            onClicked: {
                                if (isBlocked) {
                                    appController.unblockHotspotMac(modelData.mac)
                                } else {
                                    appController.blockHotspotMac(modelData.mac)
                                }
                            }
                        }
                    }
                }
            }

            TextSwitch {
                text: qsTr("Auto-stop Hotspot on blocked client")
                description: qsTr("Sailfish OS does not allow kicking individual Wi-Fi clients without root. Blocking a MAC sends an alert and, if enabled, stops the hotspot; use Restart Hotspot or New Password to drop unwanted clients immediately.")
                checked: appController.autoStopOnBlockedClient
                onClicked: appController.setAutoStopOnBlockedClient(checked)
            }

            Column {
                visible: appController.blockedHotspotMacs.length > 0
                width: toolsPage.width
                spacing: Theme.paddingSmall

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: Theme.horizontalPageMargin
                    anchors.rightMargin: Theme.horizontalPageMargin
                    color: Theme.highlightColor
                    font.pixelSize: Theme.fontSizeExtraSmall
                    text: qsTr("Blocked Hotspot MACs (%1)").arg(appController.blockedHotspotMacs.length)
                }

                Repeater {
                    model: appController.blockedHotspotMacs

                    delegate: Item {
                        width: toolsPage.width
                        height: Math.max(blockedMacLbl.height, unblockMacBtn.height) + Theme.paddingSmall

                        Label {
                            id: blockedMacLbl
                            anchors.left: parent.left
                            anchors.right: unblockMacBtn.left
                            anchors.leftMargin: Theme.horizontalPageMargin
                            anchors.rightMargin: Theme.paddingSmall
                            anchors.verticalCenter: parent.verticalCenter
                            text: modelData
                            color: Theme.secondaryColor
                            font.pixelSize: Theme.fontSizeExtraSmall
                            truncationMode: TruncationMode.Fade
                        }

                        Button {
                            id: unblockMacBtn
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.horizontalPageMargin
                            anchors.verticalCenter: parent.verticalCenter
                            preferredWidth: Theme.buttonWidthExtraSmall
                            text: qsTr("Unblock")
                            onClicked: appController.unblockHotspotMac(modelData)
                        }
                    }
                }

                Button {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("Clear Blocked List")
                    onClicked: appController.clearBlockedHotspotMacs()
                }
            }

            SectionHeader {
                text: qsTr("System Diagnostics Log")
            }

            Rectangle {
                width: parent.width - 2 * Theme.horizontalPageMargin
                anchors.horizontalCenter: parent.horizontalCenter
                height: Math.min(Math.max(diagLogText.height + Theme.paddingSmall * 2, Theme.itemSizeMedium), Theme.itemSizeLarge * 4)
                color: Theme.rgba(Theme.highlightBackgroundColor, 0.1)
                radius: Theme.paddingSmall
                clip: true

                SilicaFlickable {
                    anchors.fill: parent
                    anchors.margins: Theme.paddingSmall
                    contentHeight: diagLogText.height
                    clip: true

                    TextArea {
                        id: diagLogText
                        width: parent.width
                        readOnly: true
                        text: appController.logStatus
                        font.pixelSize: Theme.fontSizeTiny
                        color: Theme.secondaryHighlightColor
                    }

                    VerticalScrollDecorator { }
                }
            }
        }
    }
}
