// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "Presets.js" as Presets

ScrollView {
    id: panel
    required property var studio
    readonly property var item: studio.current ?? ({})
    readonly property bool shader: item.type === "shader"
    readonly property bool clock: item.type === "clock"
    readonly property var sliders: item.sliders?.length ? item.sliders : ["X","Y","Z","W"].map((n,i) => [n,-2,2,0,i])
    clip: true
    contentWidth: availableWidth
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
    Connections {
        target: panel.studio
        function onSelectedChanged() { panel.contentItem.contentY = 0 }
    }
    component Adjustment: ColumnLayout {
        id: adjustment
        required property string label
        required property real value
        property real low: 0
        property real high: 1
        property bool percent: false
        signal edited(real input)
        spacing: 0
        Layout.fillWidth: true
        RowLayout {
            Label {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                elide: Text.ElideRight
                textFormat: Text.PlainText
                text: adjustment.label
            }
            Label {
                text: adjustment.percent ? Math.round(adjustment.value * 100) + "%" : Number(adjustment.value.toFixed(3)).toString()
                opacity: 0.75
            }
        }
        Slider {
            Layout.fillWidth: true
            Accessible.name: adjustment.label
            from: adjustment.low
            to: adjustment.high
            value: adjustment.value
            onMoved: adjustment.edited(value)
        }
    }
    ColorDialog {
        id: chooseColor
        title: qsTr("选择图层颜色")
        onAccepted: panel.studio.update({color: selectedColor.toString()})
    }
    ColumnLayout {
        width: panel.availableWidth - 8
        spacing: 10
        Label { text: qsTr("图层属性"); font.pixelSize: 16; font.bold: true }
        Label { visible: !panel.studio.current; text: qsTr("尚未选择图层"); opacity: 0.7 }
        ColumnLayout {
            visible: !!panel.studio.current
            Layout.fillWidth: true
            spacing: 8
            TextField {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Accessible.name: qsTr("图层名")
                placeholderText: qsTr("图层名称")
                maximumLength: 80
                text: panel.item.name ?? ""
                onTextEdited: if (text.trim()) panel.studio.update({name: text})
                onEditingFinished: {
                    if (text.trim() && text.trim() !== panel.item.name)
                        panel.studio.update({name: text.trim()})
                    text = Qt.binding(() => panel.item.name ?? "")
                }
            }
            Adjustment {
                label: qsTr("不透明度")
                percent: true
                value: panel.item.opacity ?? 1
                onEdited: v => panel.studio.update({opacity:v})
            }
        }
        ColumnLayout {
            visible: panel.item.type === "image"
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                text: visible ? panel.studio.fileName(panel.item.source) : ""
            }
            Button { text: qsTr("更换图片…"); Layout.fillWidth: true; onClicked: panel.studio.pickImage(true) }
        }
        Button {
            visible: panel.item.type === "color"
            Layout.fillWidth: true
            text: qsTr("选择颜色  %1").arg(panel.item.color ?? "")
            onClicked: { chooseColor.selectedColor = panel.item.color; chooseColor.open() }
        }
        ColumnLayout {
            visible: panel.clock
            Layout.fillWidth: true
            ComboBox {
                Layout.fillWidth: true
                Accessible.name: qsTr("时钟样式")
                model: Presets.clockNames
                currentIndex: Presets.clocks.indexOf(panel.item.style)
                onActivated: panel.studio.update({style: Presets.clocks[currentIndex]})
            }
            Adjustment { label: qsTr("大小"); percent: true; low: 0.4; high: 2; value: panel.item.scale ?? 1; onEdited: v => panel.studio.update({scale:v}) }
            Adjustment { label: qsTr("水平位置"); percent: true; value: panel.item.x ?? 0.5; onEdited: v => panel.studio.update({x:v}) }
            Adjustment { label: qsTr("垂直位置"); percent: true; value: panel.item.y ?? 0.115; onEdited: v => panel.studio.update({y:v}) }
        }
        ColumnLayout {
            visible: panel.shader
            Layout.fillWidth: true
            spacing: 8
            RowLayout {
                Label { text: qsTr("效果参数"); font.bold: true; Layout.fillWidth: true }
                Button {
                    text: qsTr("重置")
                    onClicked: panel.studio.update({parameters: Presets.defaults(panel.sliders)})
                }
            }
            Repeater {
                model: panel.shader ? panel.sliders.length : 0
                delegate: Adjustment {
                    required property int index
                    readonly property var spec: panel.sliders[index] ?? ["",0,1,0,0]
                    label: spec[0]
                    low: spec[1]
                    high: spec[2]
                    value: panel.item.parameters?.[spec[4]] ?? 0
                    onEdited: v => {
                        const values = panel.item.parameters.slice()
                        values[spec[4]] = v
                        panel.studio.update({parameters: values})
                    }
                }
            }
            RowLayout {
                CheckBox {
                    text: qsTr("时间")
                    Layout.fillWidth: true
                    checked: !!panel.item.animated
                    onToggled: panel.studio.update({animated:checked})
                }
                CheckBox {
                    text: qsTr("鼠标交互")
                    Layout.fillWidth: true
                    checked: !!panel.item.pointer
                    onToggled: panel.studio.update({pointer:checked})
                }
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                opacity: 0.72
                text: panel.item.textured ? qsTr("读取下方所有可见图层的合成画面。") : qsTr("独立生成画面，无需底图。")
            }
            RowLayout {
                Button { Layout.fillWidth: true; text: qsTr("替换…"); onClicked: panel.studio.importFile(true) }
                Button {
                    visible: !!panel.item.origin
                    Layout.fillWidth: true
                    text: qsTr("重新加载")
                    onClicked: panel.studio.reload()
                }
                Button {
                    visible: !!panel.item.preset
                    Layout.fillWidth: true
                    text: qsTr("导出源码…")
                    onClicked: panel.studio.exportSource()
                }
            }
        }
    }
}
