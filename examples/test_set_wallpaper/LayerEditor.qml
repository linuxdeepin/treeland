// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Dialogs
import "Presets.js" as Presets

Item {
    id: studio
    required property QtObject editor
    required property url photo
    required property real aspect
    property var layers: []
    property int selected: -1
    readonly property var current: layers[selected] ?? null
    readonly property int shaderCount: layers.filter(l => l.type === "shader").length
    readonly property bool compact: width < 950
    readonly property bool shortView: compact && height < 500
    readonly property bool ready: preview.valid
    property string message
    property string title: ""
    property bool dirty: false
    property bool replacing: false
    property var deferred
    readonly property bool previewOnly: compact && mobile.currentIndex === 0
    readonly property string problem: {
        if (!layers.length) return qsTr("添加一个图层，或从预设开始")
        const base = layers.find(l => l.visible && l.opacity > 0)
        if (!base) return qsTr("请至少显示一个图层")
        if (base.textured) return qsTr("「%1」需要下方有可见的图片、纯色或生成图层").arg(base.name)
        return ready ? "" : qsTr("请检查图片和 Shader 是否可用")
    }
    function fileName(url) { return url ? decodeURIComponent(url.toString().split("/").pop()) : "" }
    function pickFile(url) {
        const path = url.toString().toLowerCase()
        if (path.endsWith(".json")) confirmReplace(() => openFile(url))
        else if (path.endsWith(".frag") || path.endsWith(".qsb")) {
            replacing = false
            loadShader(url,0,false)
        } else fail(qsTr("请选择 .frag、.qsb 或 .json 工程文件。"))
    }
    DropArea {
        anchors.fill: parent
        z: 3
        onEntered: drag => drag.accepted = drag.hasUrls && drag.urls.length === 1
        onDropped: drop => studio.pickFile(drop.urls[0])
    }
    function select(i) {
        selected = i
        if (compact) mobile.currentIndex = 2
    }
    function canAdd(type) { return layers.length < 8 && (type !== "shader" || shaderCount < 4) }
    function modify(list, i) {
        layers = list
        selected = i
        dirty = true
        message = ""
    }
    function update(patch, index = selected) {
        const copy = layers.slice()
        copy[index] = Object.assign({},copy[index],patch)
        modify(copy,selected)
    }
    function add(item) {
        if (!canAdd(item.type)) {
            message = qsTr("最多 8 个图层，其中 Shader 最多 4 个。")
            return
        }
        const copy = layers.slice()
        const index = selected + 1
        copy.splice(index,0,item)
        modify(copy,index)
        select(index)
    }
    function move(from,to) {
        if (from === to || from < 0 || to < 0 || to >= layers.length) return
        const copy = layers.slice()
        copy.splice(to,0,copy.splice(from,1)[0])
        modify(copy,to)
    }
    function duplicate() { add(Object.assign({},current,{name:current.name + qsTr(" 副本")})) }
    function remove() {
        const copy = layers.slice()
        copy.splice(selected,1)
        modify(copy,Math.min(selected,copy.length-1))
    }
    function replaceScene(list,name) {
        layers = list
        selected = list.length - 1
        props.contentItem.contentY = 0
        title = name
        dirty = false
        message = ""
        mobile.currentIndex = 0
        preview.paused = false
        restart()
    }
    function confirmReplace(action) {
        if (!dirty) { action(); return }
        deferred = action
        discard.open()
    }
    function useTemplate(index) {
        const preset = Presets.templates[index]
        const list = preset.layers.map(k => Presets.layer(k === "image" && !photo.toString() ? "color" : k, photo))
        replaceScene(list,preset.name)
    }
    function restart() { preview.time = 0; preview.clearHistory() }
    function pickImage(change) { replacing = change; imagePicker.open() }
    function importFile(change) { replacing = change; importDialog.open() }
    function loadShader(url,format,reloading) {
        if (!reloading && !replacing && !canAdd("shader")) {
            message = qsTr("最多 8 个图层，其中 Shader 最多 4 个。")
            return
        }
        const item = editor.importShader(url,format !== 0,format === 2)
        if (item.error) { fail(item.error); return }
        if (reloading || replacing) {
            item.opacity = current.opacity
            item.visible = current.visible
            if (reloading) {
                item.name = current.name
                item.animated = current.animated
                item.pointer = current.pointer
                for (const slider of item.sliders) {
                    const i = slider[4]
                    item.parameters[i] = Math.max(slider[1], Math.min(slider[2],current.parameters[i]))
                }
            }
            const copy = layers.slice()
            copy[selected] = item
            modify(copy,selected)
        } else add(item)
    }
    function reload() { loadShader(current.origin,current.format ?? 0,true) }
    function fail(reason) { diagnostics.text = reason; errorDialog.open() }
    function openMenu(button) {
        addMenu.parent = button
        addMenu.popup(0,button.height)
    }
    function exportSource() {
        sourceDialog.currentFile = Qt.resolvedUrl(sourceDialog.currentFolder + "/" + current.preset + ".frag")
        sourceDialog.open()
    }
    function openFile(url) {
        const project = editor.openProject(url)
        if (!project.length) { fail(qsTr("无法打开工程，请检查图层、资源和文件权限。")); return }
        replaceScene(project,fileName(url))
    }
    function saveFile(url) {
        const error = editor.saveProject(url,layers)
        if (error) { fail(error); return }
        dirty = false
        title = fileName(url)
        message = qsTr("已保存 %1，移动工程时请保留同目录的图层文件。").arg(title)
    }
    Dialog {
        id: discard
        parent: Overlay.overlay
        anchors.centerIn: parent
        title: qsTr("放弃未保存的修改？")
        modal: true
        standardButtons: Dialog.Discard | Dialog.Cancel
        onDiscarded: { close(); studio.deferred() }
    }
    FileDialog {
        id: imagePicker
        title: qsTr("选择图层图片")
        nameFilters: [qsTr("图片 (*.jpg *.jpeg *.webp *.png *.bmp)"), qsTr("所有文件 (*)")]
        onAccepted: {
            if (studio.replacing) studio.update({source:selectedFile})
            else studio.add(Presets.layer("image",selectedFile))
        }
    }
    FileDialog {
        id: loadDialog
        title: qsTr("打开壁纸工程")
        nameFilters: [qsTr("壁纸工程 (*.json)")]
        onAccepted: studio.openFile(selectedFile)
    }
    FileDialog {
        id: saveDialog
        title: qsTr("将工程和图层素材保存到同一目录")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("壁纸工程 (*.json)")]
        defaultSuffix: "json"
        onAccepted: studio.saveFile(selectedFile)
    }
    FileDialog {
        id: sourceDialog
        title: qsTr("另存独立源码")
        fileMode: FileDialog.SaveFile
        nameFilters: ["GLSL (*.frag)"]
        defaultSuffix: "frag"
        onAccepted: studio.message = studio.editor.saveSource(studio.current.preset, selectedFile, studio.current.sliders)
            ? qsTr("源码已导出") : qsTr("无法导出源码")
    }
    FileDialog {
        id: shaderPicker
        title: qsTr("导入可信的片段着色器")
        nameFilters: [formatPicker.currentIndex === 0 ? "Shader (*.frag *.qsb)" : "Shadertoy (*.frag)"]
        onAccepted: studio.loadShader(selectedFile,formatPicker.currentIndex,false)
    }
    Dialog {
        id: importDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(studio.width-24,520)
        title: qsTr("导入 Shader 图层")
        height: Math.min(parent.height - 16, implicitHeight)
        modal: true
        standardButtons: Dialog.Open | Dialog.Cancel
        onAccepted: shaderPicker.open()
        ColumnLayout {
            width: parent.width
            spacing: 10
            ComboBox {
                id: formatPicker
                Layout.fillWidth: true
                model: [qsTr("原生 · .frag 或 .qsb"), qsTr("Shadertoy · 无纹理"), qsTr("Shadertoy · 使用下方画面")]
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: formatPicker.currentIndex === 0
                      ? qsTr("实现 vec4 render(vec2 uv)，用 texture0 读取下方画面。可选滑块声明：")
                      : qsTr("支持 mainImage、iTime、iResolution、iMouse 和可选 iChannel0。")
            }
            Label { visible: !formatPicker.currentIndex; text: "// @param x 强度 0 1 0.8"; font.family: "monospace" }
            Label { text: qsTr("仅打开可信文件，编译源码需要 Qt 6 qsb。"); Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.7 }
        }
    }
    Dialog {
        id: errorDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(studio.width-24,580)
        height: Math.min(parent.height-28,320)
        title: qsTr("无法完成操作")
        modal: true
        standardButtons: Dialog.Close
        ScrollView {
            anchors.fill: parent
            clip: true
            TextArea { id: diagnostics; readOnly: true; selectByMouse: true; wrapMode: TextEdit.Wrap }
        }
    }
    Menu {
        id: addMenu
        MenuItem { text: qsTr("图片…"); onTriggered: studio.pickImage(false) }
        MenuItem { text: qsTr("纯色"); onTriggered: studio.add(Presets.layer("color")) }
        MenuItem { text: qsTr("时钟"); onTriggered: studio.add(Presets.layer("rolling")) }
        MenuSeparator {}
        Repeater {
            model: Presets.effects
            delegate: MenuItem {
                required property var modelData
                text: modelData.name
                enabled: studio.canAdd("shader")
                onTriggered: studio.add(Presets.layer(modelData.file))
            }
        }
        MenuItem { text: qsTr("导入 Shader…"); enabled: studio.canAdd("shader"); onTriggered: studio.importFile(false) }
    }
    Menu {
        id: templates
        Repeater {
            model: Presets.templates
            delegate: MenuItem {
                required property var modelData
                required property int index
                text: modelData.name
                onTriggered: studio.confirmReplace(() => studio.useTemplate(index))
            }
        }
    }
    RowLayout {
        id: tools
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 10 }
        spacing: 6
        Button {
            Layout.preferredWidth: studio.compact ? 76 : 92
            text: qsTr("工程")
            onClicked: fileMenu.popup(0,height)
            Menu {
                id: fileMenu
                MenuItem { text: qsTr("新建"); onTriggered: studio.confirmReplace(() => studio.replaceScene([],qsTr("新建壁纸"))) }
                MenuItem { text: qsTr("打开…"); onTriggered: studio.confirmReplace(() => loadDialog.open()) }
                MenuItem { text: qsTr("保存为…"); enabled: studio.ready; onTriggered: saveDialog.open() }
            }
        }
        Button {
            Layout.preferredWidth: studio.compact ? 76 : 92
            text: qsTr("预设")
            onClicked: { templates.parent = this; templates.popup(0,height) }
        }
        Button { Layout.preferredWidth: 92; visible: studio.width >= 620; text: qsTr("保存…"); enabled: studio.ready; onClicked: saveDialog.open() }
        Label {
            visible: studio.width >= 760
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            text: studio.title + (studio.dirty ? qsTr(" · 已修改") : "")
            horizontalAlignment: Text.AlignHCenter
            textFormat: Text.PlainText
            font.bold: true
            elide: Text.ElideMiddle
        }
        Item { Layout.fillWidth: true; visible: studio.width < 760 }
        Button {
            Layout.preferredWidth: 76
            visible: studio.compact
            text: qsTr("添加")
            enabled: studio.layers.length < 8
            onClicked: studio.openMenu(this)
        }
        Button {
            Layout.preferredWidth: studio.width < 540 ? 78 : 144
            text: studio.width < 540 ? qsTr("导入") : qsTr("导入 Shader…")
            enabled: studio.canAdd("shader")
            onClicked: studio.importFile(false)
        }
    }
    Item {
        id: body
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom; top: tools.bottom; topMargin: 10 }
        readonly property int inset: studio.compact ? 10 : 16
        readonly property int split: studio.shortView ? 0 : Math.min(height * 0.48, width / studio.aspect + 52)
        LayerPanel {
            id: panel
            studio: studio
            visible: !studio.compact || mobile.currentIndex === 1
            x: body.inset
            y: studio.compact ? mobile.height + body.split + 6 : body.inset
            width: studio.compact ? body.width-2*x : 230
            height: Math.max(0,body.height-y-body.inset)
        }
        LayerProperties {
            id: props
            studio: studio
            visible: !studio.compact || mobile.currentIndex === 2
            width: studio.compact ? body.width-2*body.inset : 264
            x: body.width-width-body.inset
            y: panel.y
            height: panel.height
        }
        TabBar {
            id: mobile
            visible: studio.compact
            width: parent.width
            y: 0
            TabButton { text: qsTr("预览") }
            TabButton { text: qsTr("图层") }
            TabButton { text: qsTr("属性") }
        }
        Pane {
            id: canvas
            visible: !studio.shortView || mobile.currentIndex === 0
            x: studio.compact ? 0 : panel.x + panel.width + body.inset
            width: studio.compact ? body.width : props.x-x-body.inset
            y: studio.compact ? mobile.height : 0
            height: studio.compact && !studio.previewOnly ? body.split : body.height-y
            padding: studio.compact ? 6 : 14
            ColumnLayout {
                anchors.fill: parent
                spacing: 9
                RowLayout {
                    visible: !studio.compact
                    Label { text: qsTr("实时预览"); font.pixelSize: 16; font.bold: true; Layout.fillWidth: true }
                    Label { text: studio.shaderCount + " / 4 Shader"; opacity: 0.65 }
                }
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 24
                    Shader {
                        id: preview
                        anchors.centerIn: parent
                        width: Math.min(parent.width,parent.height*studio.aspect)
                        height: width / studio.aspect
                        controls: null
                        layers: studio.layers
                        pointerActive: hover.containsMouse ? 1 : 0
                        pointer: pointerActive ? Qt.vector2d(hover.mouseX/width,hover.mouseY/height) : Qt.vector2d(0,0)
                        MouseArea {
                            id: hover
                            anchors.fill: parent
                            hoverEnabled: true
                            onPressed: mouse => preview.press(mouse.x/width,mouse.y/height)
                            onDoubleClicked: mouse => mouse.accepted = false
                        }
                    }
                    Label {
                        visible: !!studio.problem
                        anchors.centerIn: parent
                        width: parent.width-18
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        text: studio.problem
                    }
                }
                Label {
                    visible: !studio.compact && studio.ready
                    Layout.fillWidth: true
                    opacity: 0.68
                    font.pixelSize: 13
                    elide: Text.ElideRight
                    text: studio.layers.some(l => l.visible && l.opacity > 0 && l.pointer && l.presses && l.animated)
                          ? qsTr("移动或点击预览画面，测试图层交互")
                          : studio.layers.some(l => l.visible && l.opacity > 0 && l.pointer)
                            ? qsTr("移动鼠标，体验当前画面的交互效果") : qsTr("修改只影响预览，应用后更新桌面")
                }
                RowLayout {
                    visible: !studio.shortView && (studio.previewOnly || !studio.compact || body.split > 205)
                    Button { text: preview.paused ? qsTr("继续") : qsTr("暂停"); onClicked: preview.paused = !preview.paused }
                    Button { text: qsTr("重播"); onClicked: studio.restart() }
                    Item { Layout.fillWidth: true }
                    CheckBox { id: details; text: qsTr("输入") }
                }
                Label {
                    visible: details.checked && !studio.shortView && (!studio.compact || studio.previewOnly)
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: visible ? "time  " + preview.time.toFixed(2) + " s     daytime  " + preview.daytime.toFixed(4)
                         + "     " + preview.resolution.x.toFixed(0) + " × " + preview.resolution.y.toFixed(0)
                         + "\npointer  " + preview.pointer.x.toFixed(3) + ", " + preview.pointer.y.toFixed(3)
                         + "     pointerActive  " + !!preview.pointerActive : ""
                }
            }
        }
    }
}
