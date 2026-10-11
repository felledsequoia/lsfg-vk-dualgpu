import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window

import "dialogs"
import "panes"
import "widgets"

ApplicationWindow {
    title: "Configure lsfg-vk"
    width: 900
    height: 550
    minimumWidth: 700
    minimumHeight: 400
    visible: true

    CenteredDialog {
        id: createProfileDialog
        name: "Create New Profile"
        onConfirm: cinterface.createProfile(createProfileName.text)

        TextField {
            Layout.fillWidth: true
            id: createProfileName
            placeholderText: "Choose a profile name"
            focus: true
        }
    }

    CenteredDialog {
        id: renameProfileDialog
        name: "Rename Profile"
        onConfirm: cinterface.renameProfile(renameProfileName.text)

        TextField {
            Layout.fillWidth: true
            id: renameProfileName
            placeholderText: "Choose a profile name"
            focus: true
        }
    }

    CenteredDialog {
        id: deleteProfileDialog
        name: "Confirm Deletion"
        onConfirm: cinterface.deleteProfile()

        Label {
            Layout.fillWidth: true
            text: "Are you sure you want to delete the selected profile?"
            horizontalAlignment: Text.AlignHCenter
        }
    }

    LargeDialog {
        id: editActiveInDialog
        onConfirm: cinterface.createProfile(createProfileName.text)

        List {
            Layout.fillWidth: true
            Layout.fillHeight: true

            model: cinterface.activeIn
            selected: cinterface.activeInIndex
            onSelect: (index) => {
                cinterface.activeInIndex = index
                var idx = cinterface.activeIn.index(index, 0);
                editActiveInName.text = cinterface.activeIn.data(idx);
            }
        }

        RowLayout {
            spacing: 8

            TextField {
                Layout.fillWidth: true
                id: editActiveInName
                placeholderText: "Specify linux binary / exe file / process name"
                focus: true
            }
            Button {
                icon.name: "list-add"
                onClicked: cinterface.addActiveIn(editActiveInName.text)
            }
            Button {
                icon.name: "list-remove"
                onClicked: cinterface.removeActiveIn()
            }
        }
    }

    SplitView {
        anchors.fill: parent
        orientation: Qt.Horizontal

        Pane {
            SplitView.minimumWidth: 200
            SplitView.preferredWidth: 250
            SplitView.maximumWidth: 300

            Label {
                text: "Profiles"
                Layout.fillWidth: true
                font.bold: true
                horizontalAlignment: Text.AlignHCenter
            }

            List {
                model: cinterface.profiles
                selected: cinterface.profileIndex
                onSelect: (index) => cinterface.profileIndex = index
            }

            Button {
                Layout.fillWidth: true
                text: "Create New Profile"
                onClicked: {
                    createProfileName.text = ""
                    createProfileDialog.open()
                }
            }
            Button {
                Layout.fillWidth: true
                text: "Rename Profile"
                onClicked: {
                    var idx = cinterface.profiles.index(cinterface.profileIndex, 0);
                    renameProfileName.text = cinterface.profiles.data(idx);
                    renameProfileDialog.open()
                }
            }
            Button {
                Layout.fillWidth: true
                text: "Delete Profile"
                onClicked: {
                    deleteProfileDialog.open()
                }
            }
        }

        Pane {
            SplitView.fillWidth: true

            Group {
                name: "Global Settings"

                GroupEntry {
                    title: "Path to Lossless Scaling"
                    description: "Change the location of lsfg-vk.dll"

                    FileEdit {
                        Layout.fillWidth: true

                        title: "Select lsfg-vk.dll"
                        filter: "Dynamic Link Library Files (*.dll)"

                        text: cinterface.dll
                        onUpdate: (text) => cinterface.dll = text
                    }
                }

                GroupEntry {
                    title: "Allow half-precision"
                    description: "Allow acceleration through half-precision"

                    CheckBox {
                        Layout.alignment: Qt.AlignRight

                        checked: cinterface.allowHalfPrecision
                        onToggled: cinterface.allowHalfPrecision = checked
                    }
                }
            }

            Group {
                name: "Profile Settings"
                enabled: cinterface.profileSelected

                GroupEntry {
                    title: "Active In"
                    description: "Specify which applications this profile is active in"

                    Button {
                        Layout.alignment: Qt.AlignRight

                        text: "Edit..."
                        onClicked: editActiveInDialog.open()
                    }
                }

                GroupEntry {
                    title: "Multiplier"
                    description: "Control the amount of generated frames"

                    SpinBox {
                        Layout.alignment: Qt.AlignRight

                        from: 1
                        to: 100

                        value: cinterface.multiplier
                        onValueModified: cinterface.multiplier = value
                    }
                }

                GroupEntry {
                    title: "Flow Scale"
                    description: "Lower the internal motion estimation resolution"

                    FlowSlider {
                        Layout.fillWidth: true

                        from: 0.25
                        to: 1.00

                        value: cinterface.flowScale
                        onUpdate: (value) => cinterface.flowScale = value
                    }
                }

                GroupEntry {
                    title: "Performance Mode"
                    description: "Use a significantly lighter frame generation model"

                    CheckBox {
                        Layout.alignment: Qt.AlignRight

                        checked: cinterface.performanceMode
                        onToggled: cinterface.performanceMode = checked
                    }
                }

                GroupEntry {
                    title: "Pacing Mode"
                    description: "Change how frames are presented to the display"

                    ComboBox {
                        Layout.fillWidth: true

                        model: ["Vsync"]
                        currentIndex: cinterface.pacingMode
                        onActivated: (index) => cinterface.pacingMode = index
                    }
                }

                GroupEntry {
                    title: "Quirks: Override Present Mode"
                    description: "Force the game to use Vsync (Required for nearly all games)"
                    visible: cinterface.pacingMode == 0

                    CheckBox {
                        Layout.alignment: Qt.AlignRight

                        checked: cinterface.overridePresentMode
                        onToggled: cinterface.overridePresentMode = checked
                    }
                }

                GroupEntry {
                    title: "Quirks: Preserve Swapchain Image Count"
                    description: "May prevent crashes in some games (Required for some Vulkan games)"
                    visible: cinterface.pacingMode == 0

                    CheckBox {
                        Layout.alignment: Qt.AlignRight

                        checked: cinterface.preserveSwapchainImageCount
                        onToggled: cinterface.preserveSwapchainImageCount = checked
                    }
                }
            }

            Item {
                Layout.fillHeight: true
            }
        }
    }
}
