// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia

ApplicationWindow {
    id: root
    required property QtObject editor
    visible: true
    minimumWidth: 380
    minimumHeight: 320
    width: Math.min(Screen.desktopAvailableWidth, 1140)
    height: Math.min(Screen.desktopAvailableHeight, 740)
    title: editing ? studio.title + (studio.dirty ? " *" : "") + qsTr(" · 壁纸编辑器") : qsTr("设置壁纸")
    readonly property bool editing: modes.currentIndex === 2
    readonly property bool isVideo: modes.currentIndex === 1
    readonly property var screenInfo: Application.screens[screenPicker.currentIndex]
    readonly property real aspect: screenInfo ? screenInfo.width / screenInfo.height : 16 / 9
    property url photo: editor.defaultImage()
    property url movie
    readonly property url media: isVideo ? movie : photo
    property string message
    readonly property string statusText: editing && studio.message ? studio.message : message
    function clearMessage() {
        message = ""
        studio.message = ""
    }

    function applyWallpaper() {
        const output = screenPicker.currentText
        const scope = ["desktop", "lockscreen", "both"][role.currentIndex]
        const error = editing ? editor.apply(output, scope, studio.layers)
                              : editor.applyMedia(output, scope, media, isVideo)
        studio.message = ""
        message = error || qsTr("壁纸请求已发送至 %1").arg(output)
    }
    function loadCurrentWallpaper() {
        const current = editor.currentWallpaper(screenPicker.currentText)
        if (!current.source) {
            if (!studio.layers.length) studio.useTemplate(1)
            return
        }
        const source = current.source
        if (current.type === 0) {
            photo = source
            modes.currentIndex = 0
        } else if (current.type === 1) {
            movie = source
            modes.currentIndex = 1
        } else if (current.type === 2) {
            const layers = editor.openProject(source)
            modes.currentIndex = 2
            studio.replaceScene(layers, qsTr("当前壁纸"))
            if (!layers.length) studio.message = qsTr("当前壁纸包无法读取，请检查资源或权限。")
        }
    }
    Component.onCompleted: {
        loadCurrentWallpaper()
        if (!editing) studio.useTemplate(1)
    }
    onClosing: close => {
        if (studio.dirty) {
            close.accepted = false
            studio.confirmReplace(() => { studio.dirty = false; root.close() })
        }
    }
    header: TabBar {
        id: modes
        currentIndex: 2
        TabButton { text: qsTr("图片") }
        TabButton { text: qsTr("视频") }
        TabButton { text: qsTr("图层编辑器") }
        onCurrentIndexChanged: root.message = ""
    }
    component PlaybackOption: CheckBox {
        id: option
        required property string key
        enabled: root.editor.writable(key)
        checked: root.editor.setting(key)
        onToggled: root.editor.setSetting(key, checked)
        Connections {
            target: root.editor
            function onSettingChanged(key) {
                if (key === option.key) option.checked = root.editor.setting(key)
            }
        }
    }
    footer: Pane {
        padding: 10
        ColumnLayout {
            width: parent.width
            Label {
                textFormat: Text.PlainText
                text: root.statusText
                visible: text.length > 0
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
            }
            RowLayout {
                Layout.fillWidth: true
                Label { text: qsTr("桌面播放"); visible: root.width >= 500 }
                PlaybackOption { key: "wallpaperPlayback"; text: qsTr("一直播放") }
                PlaybackOption { key: "wallpaperPauseOnMaximized"; text: qsTr("应用最大化时自动暂停") }
                Label {
                    visible: root.width >= 670
                    opacity: 0.65
                    text: qsTr("立即生效，不影响锁屏")
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Label { text: qsTr("显示器"); visible: root.width >= 670 }
                ComboBox {
                    id: screenPicker
                    Layout.preferredWidth: 154
                    Layout.minimumWidth: 80
                    Layout.fillWidth: root.width < 670
                    model: Application.screens
                    textRole: "name"
                    Accessible.name: qsTr("显示器")
                    onActivated: {
                        root.clearMessage()
                        if (!studio.dirty) root.loadCurrentWallpaper()
                    }
                }
                Label { text: qsTr("应用范围"); visible: root.width >= 670; Layout.leftMargin: 12 }
                ComboBox {
                    id: role
                    Layout.preferredWidth: 148
                    Layout.minimumWidth: 105
                    Layout.fillWidth: root.width < 670
                    model: [qsTr("桌面"), qsTr("锁屏"), qsTr("桌面和锁屏")]
                    Accessible.name: qsTr("应用范围")
                    onActivated: root.clearMessage()
                }
                Item { Layout.fillWidth: true; visible: root.width >= 670 }
                Button {
                    text: qsTr("应用壁纸")
                    enabled: !!root.screenInfo && (root.editing
                        ? studio.ready
                        : root.isVideo ? film.hasVideo && !film.error
                                       : still.status === Image.Ready)
                    Accessible.name: qsTr("应用壁纸")
                    onClicked: root.applyWallpaper()
                }
            }
        }
    }

    LayerEditor {
        id: studio
        anchors.fill: parent
        visible: root.editing
        editor: root.editor
        photo: root.photo
        aspect: root.aspect
        onLayersChanged: root.message = ""
    }
    FileDialog {
        id: mediaPicker
        title: root.isVideo ? qsTr("选择视频壁纸") : qsTr("选择图片壁纸")
        nameFilters: [root.isVideo ? qsTr("视频 (*.mp4 *.webm *.mkv *.mov *.avi *.m4v *.ogv *.mpg *.mpeg)")
                                   : qsTr("图片 (*.png *.jpg *.jpeg *.webp *.bmp *.gif)"), qsTr("所有文件 (*)")]
        onAccepted: {
            if (root.isVideo) root.movie = selectedFile
            else root.photo = selectedFile
            root.message = ""
        }
    }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: root.width < 600 ? 10 : 20
        visible: !root.editing
        spacing: 10
        RowLayout {
            Label {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                text: root.media.toString() ? decodeURIComponent(root.media.toString().split("/").pop()) : qsTr("尚未选择文件")
            }
            Button {
                visible: root.isVideo && film.hasVideo
                text: film.playbackState === MediaPlayer.PlayingState ? qsTr("暂停") : qsTr("播放")
                onClicked: film.playbackState === MediaPlayer.PlayingState ? film.pause() : film.play()
            }
            Button {
                text: root.isVideo ? qsTr("选择视频…") : qsTr("选择图片…")
                onClicked: mediaPicker.open()
            }
        }
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 30
            clip: true
            AnimatedImage {
                id: still
                anchors.fill: parent
                visible: modes.currentIndex === 0
                source: visible ? root.photo : ""
                asynchronous: true
                fillMode: Image.PreserveAspectFit
            }
            Video {
                id: film
                anchors.fill: parent
                visible: root.isVideo && !!root.movie.toString()
                source: root.movie
                muted: true
                loops: MediaPlayer.Infinite
                autoPlay: true
                fillMode: VideoOutput.PreserveAspectFit
                onVisibleChanged: {
                    if (!visible) pause()
                    else if (hasVideo) play()
                }
            }
            Label {
                anchors.centerIn: parent
                width: parent.width - 20
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: !root.media.toString() ? qsTr("请先选择一个本地文件") : root.isVideo ? film.errorString
                      : still.status === Image.Error ? qsTr("图片无法读取") : ""
            }
        }
    }
}
