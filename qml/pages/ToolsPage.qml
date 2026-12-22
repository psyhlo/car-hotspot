import QtQuick 2.0
import Sailfish.Silica 1.0

Page {
    id: toolsPage
    allowedOrientations: Orientation.All

    function showHotspotErrorDialog(reason) {
        var msg = (reason && reason.length > 0)
                ? reason
                : qsTr("Sailfish OS Sailjail sandbox (Jolla Store) blocks Wi-Fi Hotspot control. Use the Top Menu toggle, or install the full version from GitHub / OpenRepos.")
        pageStack.push(hotspotErrorDialogComponent, { message: msg })
    }

    // Used only by the screenshot mode (CARHOTSPOT_SHOTDIR in main.cpp).
    function devPrepare(step) {
        if (step === 3) {
            toolsFlickable.contentY = Math.max(0, toolsFlickable.contentHeight - toolsFlickable.height)
        }
        console.log("ToolsPage devPrepare", step, "contentHeight", toolsFlickable.contentHeight,
                    "height", toolsFlickable.height, "contentY", toolsFlickable.contentY)
    }

    Connections {
        target: appController
        onDirectRpmReady: {
            if ((toolsPage.status === PageStatus.Active || toolsPage.status === PageStatus.Activating) && url.length > 0) {
                Qt.openUrlExternally(url)
            }
        }
    }

    Connections {
        target: hotspotManager
        onHotspotStartFailed: {
            if (toolsPage.status === PageStatus.Active) {
                toolsPage.showHotspotErrorDialog(reason)
            }
        }
    }

    Component {
        id: hotspotErrorDialogComponent

        Dialog {
            id: hotspotErrorDialog
            property string message: ""

            SilicaFlickable {
                anchors.fill: parent
                contentHeight: dialogCol.height + Theme.paddingLarge

                Column {
                    id: dialogCol
                    width: parent.width
                    spacing: Theme.paddingMedium

                    DialogHeader {
                        title: qsTr("Hotspot unavailable")
                        acceptText: qsTr("OK")
                        cancelText: ""
                    }

                    Label {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: Theme.horizontalPageMargin
                        anchors.rightMargin: Theme.horizontalPageMargin
                        text: hotspotErrorDialog.message
                        color: Theme.primaryColor
                        font.pixelSize: Theme.fontSizeSmall
                        wrapMode: Text.Wrap
                    }

                    Label {
                        visible: appController.devicePackageTarget.length > 0
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: Theme.horizontalPageMargin
                        anchors.rightMargin: Theme.horizontalPageMargin
                        text: qsTr("Device target: %1").arg(appController.devicePackageTarget)
                        color: Theme.secondaryHighlightColor
                        font.pixelSize: Theme.fontSizeExtraSmall
                        wrapMode: Text.Wrap
                    }

                    Button {
                        visible: !appController.serviceBuild
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: qsTr("Download full version (GitHub)")
                        onClicked: {
                            appController.checkForUpdates(true)
                            hotspotErrorDialog.accept()
                        }
                    }

                    Button {
                        visible: !appController.serviceBuild
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: qsTr("Open OpenRepos page")
                        onClicked: {
                            Qt.openUrlExternally(appController.openReposUrl)
                            hotspotErrorDialog.accept()
                        }
                    }
                }
            }
        }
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
                enabled: appController.serviceBuild && !bluetoothManager.isRestartingBluetooth
                text: bluetoothManager.isRestartingBluetooth
                      ? qsTr("Restarting Bluetooth...")
                      : qsTr("Restart Bluetooth Subsystem")
                onClicked: {
                    appController.restartBluetooth()
                }
            }

            Label {
                visible: !appController.serviceBuild
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.horizontalPageMargin
                anchors.rightMargin: Theme.horizontalPageMargin
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Disabled in Jolla Store build due to Sailjail restrictions")
                color: Theme.secondaryHighlightColor
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeTiny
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

            // Same notice as on the main page: Jolla Store Sailjail blocks tethering & services.
            Column {
                visible: !appController.serviceBuild
                width: toolsPage.width - 2 * Theme.horizontalPageMargin
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: Theme.paddingSmall

                Rectangle {
                    width: parent.width
                    height: toolsNoticeCol.height + 2 * Theme.paddingMedium
                    radius: Theme.paddingSmall
                    color: Theme.rgba(Theme.highlightBackgroundColor, 0.12)

                    Column {
                        id: toolsNoticeCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.paddingMedium
                        spacing: Theme.paddingSmall

                        Label {
                            width: parent.width
                            text: qsTr("Full automation requires the GitHub or OpenRepos build")
                            color: Theme.highlightColor
                            font.pixelSize: Theme.fontSizeSmall
                            wrapMode: Text.Wrap
                        }

                        Label {
                            width: parent.width
                            text: qsTr("Jolla Store's Sailjail sandbox blocks Wi-Fi Hotspot toggling and background services. Install the full version from GitHub Releases or OpenRepos for 24/7 background monitoring and automatic Hotspot control.")
                            color: Theme.secondaryColor
                            wrapMode: Text.Wrap
                            font.pixelSize: Theme.fontSizeExtraSmall
                        }

                        Label {
                            width: parent.width
                            visible: appController.devicePackageTarget.length > 0
                            text: qsTr("Device target: %1").arg(appController.devicePackageTarget)
                            color: Theme.secondaryHighlightColor
                            wrapMode: Text.Wrap
                            font.pixelSize: Theme.fontSizeTiny
                        }

                        Label {
                            width: parent.width
                            visible: appController.updateStatusText.length > 0
                            text: appController.updateStatusText
                            color: Theme.highlightColor
                            wrapMode: Text.Wrap
                            font.pixelSize: Theme.fontSizeTiny
                        }

                        Button {
                            anchors.horizontalCenter: parent.horizontalCenter
                            enabled: !appController.updateCheckBusy
                            text: appController.updateCheckBusy
                                  ? qsTr("Checking GitHub...")
                                  : qsTr("Download full version (GitHub)")
                            onClicked: appController.checkForUpdates(true)
                        }

                        Button {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("Open GitHub Releases")
                            onClicked: Qt.openUrlExternally(appController.githubReleasesUrl)
                        }

                        Button {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("Open OpenRepos page")
                            onClicked: Qt.openUrlExternally(appController.openReposUrl)
                        }
                    }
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
                onClicked: {
                    if (!appController.serviceBuild && !hotspotManager.isHotspotActive && hotspotManager.sandboxBlocked) {
                        toolsPage.showHotspotErrorDialog("")
                    } else {
                        appController.toggleHotspotManual(!hotspotManager.isHotspotActive)
                    }
                }
            }

            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: Theme.paddingMedium

                Button {
                    preferredWidth: (toolsPage.width - 2 * Theme.horizontalPageMargin - Theme.paddingMedium) / 2
                    enabled: appController.serviceBuild
                    text: qsTr("Restart Hotspot")
                    onClicked: appController.restartHotspotManual()
                }

                Button {
                    preferredWidth: (toolsPage.width - 2 * Theme.horizontalPageMargin - Theme.paddingMedium) / 2
                    enabled: appController.serviceBuild
                    text: qsTr("New Password")
                    onClicked: appController.rotateHotspotPassphrase()
                }
            }

            Label {
                visible: !appController.serviceBuild
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.horizontalPageMargin
                anchors.rightMargin: Theme.horizontalPageMargin
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Disabled in Jolla Store build due to Sailjail restrictions")
                color: Theme.secondaryHighlightColor
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeTiny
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
                enabled: appController.serviceBuild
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

            SectionHeader {
                text: qsTr("Updates (GitHub)")
            }

            Label {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.horizontalPageMargin
                anchors.rightMargin: Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                color: Theme.secondaryColor
                font.pixelSize: Theme.fontSizeExtraSmall
                text: qsTr("Installed version: v%1").arg(typeof appVersion !== "undefined" ? appVersion : "")
                      + (appController.devicePackageTarget.length > 0
                         ? "\n" + qsTr("Device target: %1").arg(appController.devicePackageTarget)
                         : "")
            }

            Label {
                visible: appController.updateStatusText.length > 0
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.horizontalPageMargin
                anchors.rightMargin: Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                color: appController.updateAvailable ? Theme.highlightColor : Theme.secondaryHighlightColor
                font.pixelSize: Theme.fontSizeExtraSmall
                text: appController.updateStatusText
                      + (appController.latestRpmFileName.length > 0
                         ? "\n" + appController.latestRpmFileName
                         : "")
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                enabled: !appController.updateCheckBusy
                text: appController.updateCheckBusy
                      ? qsTr("Checking GitHub...")
                      : qsTr("Check for Updates")
                onClicked: appController.checkForUpdates(false)
            }

            Button {
                visible: appController.updateAvailable || (!appController.serviceBuild && appController.latestDirectRpmUrl.length > 0)
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Download %1").arg(
                          appController.latestVersion.length > 0
                          ? ("v" + appController.latestVersion)
                          : qsTr("latest release"))
                onClicked: Qt.openUrlExternally(appController.latestDirectRpmUrl.length > 0
                                                ? appController.latestDirectRpmUrl
                                                : appController.githubReleasesUrl)
            }

            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: Theme.paddingMedium

                Button {
                    preferredWidth: (toolsPage.width - 2 * Theme.horizontalPageMargin - Theme.paddingMedium) / 2
                    text: qsTr("Open GitHub Releases")
                    onClicked: Qt.openUrlExternally(appController.githubReleasesUrl)
                }

                Button {
                    preferredWidth: (toolsPage.width - 2 * Theme.horizontalPageMargin - Theme.paddingMedium) / 2
                    text: qsTr("Open OpenRepos page")
                    onClicked: Qt.openUrlExternally(appController.openReposUrl)
                }
            }
        }
    }
}
