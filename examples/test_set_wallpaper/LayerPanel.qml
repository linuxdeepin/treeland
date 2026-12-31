// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Presets.js" as Presets

ColumnLayout {
    id: panel
    required property var studio
    spacing: 8
    RowLayout {
        visible: !panel.studio.compact
        Label { text: qsTr("图层"); font.bold: true; font.pixelSize: 16; Layout.fillWidth: true }
        Label { text: panel.studio.layers.length + " / 8"; opacity: 0.65 }
        Button {
            id: add
            text: qsTr("＋ 添加")
            enabled: panel.studio.layers.length < 8
            onClicked: panel.studio.openMenu(add)
        }
    }
    ListView {
        id: list
        clip: true
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 45
        boundsBehavior: Flickable.StopAtBounds
        model: panel.studio.layers.length
        currentIndex: count - 1 - panel.studio.selected
        onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
        spacing: 4
        ScrollBar.vertical: ScrollBar {}
        Label {
            visible: !list.count
            anchors.centerIn: parent
            text: qsTr("添加图片、纯色或 Shader")
            opacity: 0.7
        }
        delegate: ItemDelegate {
            id: row
            required property int index
            readonly property int slot: list.count - index - 1
            readonly property var dataLayer: panel.studio.layers[slot] ?? ({})
            width: list.width - 6
            height: panel.studio.shortView ? 44 : 62
            verticalPadding: 4
            checkable: false
            autoExclusive: false
            highlighted: slot === panel.studio.selected
            Rectangle {
                anchors.fill: parent
                radius: 7
                visible: row.highlighted
                color: row.palette.highlight
                opacity: 0.14
                z: -0.5
            }
            ToolTip.visible: hovered && !offset
            ToolTip.delay: 650
            ToolTip.text: dataLayer.name ?? ""
            Accessible.name: dataLayer.name ?? ""
            onClicked: panel.studio.select(slot)
            contentItem: RowLayout {
                spacing: 6
                Label {
                    text: "⠿"
                    opacity: 0.55
                    font.pixelSize: 20
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -5
                        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                        preventStealing: true
                        property real startY
                        onPressed: mouse => {
                            startY = mapToItem(list.contentItem, mouse.x, mouse.y).y
                            panel.studio.selected = row.slot
                        }
                        onPositionChanged: mouse => {
                            if (pressed) row.offset = mapToItem(list.contentItem, mouse.x, mouse.y).y - startY
                        }
                        onReleased: {
                            const delta = Math.round(row.offset / (row.height+list.spacing))
                            row.offset = 0
                            panel.studio.move(row.slot, Math.max(0,Math.min(list.count-1,row.slot-delta)))
                        }
                        onCanceled: row.offset = 0
                    }
                }
                Rectangle {
                    Layout.preferredWidth: 30
                    Layout.preferredHeight: 30
                    radius: 5
                    color: row.dataLayer.type === "color" ? row.dataLayer.color : row.palette.alternateBase
                    Image {
                        anchors.fill: parent
                        source: row.dataLayer.type === "image" ? row.dataLayer.source : ""
                        sourceSize: Qt.size(64,64)
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                        clip: true
                    }
                    Label {
                        anchors.centerIn: parent
                        font.bold: true
                        font.pixelSize: 12
                        color: row.palette.text
                        text: row.dataLayer.type === "clock" ? "12" : row.dataLayer.type !== "shader" ? ""
                              : row.dataLayer.textured ? "ƒx" : "{}"
                    }
                }
                ColumnLayout {
                    spacing: 2
                    opacity: row.dataLayer.visible ? 1 : 0.48
                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: row.dataLayer.name ?? ""
                        font.bold: row.highlighted
                        color: row.palette.text
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: Presets.describe(row.dataLayer) + " · " + Math.round((row.dataLayer.opacity ?? 1)*100) + "%"
                        color: row.palette.text
                        font.pixelSize: 12
                        opacity: 0.7
                        elide: Text.ElideRight
                    }
                }
                CheckBox {
                    checked: !!row.dataLayer.visible
                    Accessible.name: qsTr("显示 %1").arg(row.dataLayer.name ?? "")
                    onToggled: panel.studio.update({visible: checked},row.slot)
                }
            }
            property real offset: 0
            z: offset ? 2 : 0
            transform: Translate { y: row.offset }
        }
    }
    Label {
        visible: !panel.studio.compact
        text: qsTr("拖动手柄排序 · 从下往上合成")
        opacity: 0.65
        font.pixelSize: 12
        Layout.fillWidth: true
        wrapMode: Text.Wrap
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 4
        Repeater {
            model: [qsTr("上移"), qsTr("下移"), qsTr("复制"), qsTr("删除")]
            delegate: Button {
                required property int index
                required property string modelData
                text: modelData
                Layout.fillWidth: true
                Layout.minimumWidth: 42
                Layout.preferredWidth: 49
                enabled: !!panel.studio.current && (index === 0 ? panel.studio.selected < list.count-1
                    : index === 1 ? panel.studio.selected > 0 : index === 2 ? panel.studio.canAdd(panel.studio.current.type) : true)
                onClicked: {
                    const i = panel.studio.selected
                    if (index < 2) panel.studio.move(i,i+(index === 0 ? 1 : -1))
                    else if (index === 2) panel.studio.duplicate()
                    else panel.studio.remove()
                }
            }
        }
    }
}
