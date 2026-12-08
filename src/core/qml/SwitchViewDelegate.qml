// Copyright (C) 2024 lbwtw <xiaoyaobing@uniontech.com>.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import QtQuick.Shapes
import Waylib.Server
import Treeland
import QtQuick.Layouts
import org.deepin.dtk 1.0 as D

Item {
    id: windowItem
    required property SurfaceWrapper surface

    property real ratio: surface.width / surface.height
    property ListView sourceView: ListView.view
    property real contanReftWidth: Math.round((sourceView.fullheight - sourceView.titleheight - sourceView.vMargin) * ratio) + 2 * (sourceView.vSpacing + sourceView.borderMargin)
    property bool widthLimit: contanReftWidth > sourceView.delegateMaxWidth
    readonly property real cardRadius: (sourceView && sourceView.enableDelegateRadius
                                        && GraphicsInfo.api !== GraphicsInfo.Software)
                                       ? surface.radius : 0
    height: sourceView.fullheight
    width: Math.round(Math.max(sourceView.delegateMinWidth,
                               Math.min(sourceView.delegateMaxWidth, contanReftWidth)))

    Item {
        id: contentItem
        anchors.centerIn: parent
        height: sourceView.thumbnailheight
        width: parent.width - 2 * (sourceView.vSpacing + sourceView.borderMargin)

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            Item {
                Layout.preferredHeight: sourceView.titleheight
                Layout.fillWidth: true

                Rectangle {
                    anchors.fill: parent
                    opacity: 0.8
                    topLeftRadius: windowItem.cardRadius
                    topRightRadius: windowItem.cardRadius
                    bottomLeftRadius: 0
                    bottomRightRadius: 0
                }

                RowLayout {
                    spacing: 8
                    anchors {
                        fill: parent
                        leftMargin: sourceView.titleHMargin
                        rightMargin: sourceView.titleHMargin
                    }
                    visible: parent.width > 2 * sourceView.iconSize.width

                    Loader {
                        id: appIconLoader
                        readonly property var iconBuffer: windowItem.surface?.appIcon ?? null
                        active: !!iconBuffer
                        visible: active
                        Layout.preferredWidth: sourceView.iconSize.width
                        Layout.preferredHeight: sourceView.iconSize.height
                        Layout.alignment: Qt.AlignVCenter
                        sourceComponent: Component {
                            BufferItem {
                                id: appIconItem
                                implicitWidth: windowItem.sourceView?.iconSize.width ?? 0
                                implicitHeight: windowItem.sourceView?.iconSize.height ?? 0
                                smooth: true

                                Binding {
                                    target: appIconItem
                                    property: "buffer"
                                    value: appIconLoader.iconBuffer
                                    when: !!appIconLoader.iconBuffer
                                    restoreMode: Binding.RestoreNone
                                }
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignVCenter
                        text: {
                            const wrapper = windowItem.surface
                            const xdg = wrapper.shellSurface
                            const title = xdg ? xdg.title : ""
                            return title && title.length > 0 ? title : wrapper.appId
                        }
                        elide: Qt.ElideRight
                        font.family: windowItem.surface.desktop.config.font
                        font.pointSize: windowItem.surface.desktop.config.fontSize / 10
                    }
                }

                Rectangle {
                    color: "red"
                    opacity: 0.05
                    anchors {
                        top: parent.bottom
                        left: parent.left
                        right: parent.right
                    }
                    height: sourceView.separatorHeight
                }
            }

            Item {
                id: previewContainer
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true

                Item {
                    id: previewContent
                    anchors.fill: parent
                    layer.enabled: windowItem.cardRadius > 0
                    layer.smooth: windowItem.cardRadius > 0
                    opacity: windowItem.cardRadius > 0 ? 0 : 1

                    SurfaceProxy {
                        id: proxy
                        live: true
                        anchors.centerIn: parent
                        surface: windowItem.surface
                        maxSize: Qt.size(parent.width, parent.height)
                        radius: 0
                    }
                }

                Loader {
                    anchors.fill: parent
                    active: windowItem.cardRadius > 0
                    sourceComponent: Shape {
                        preferredRendererType: Shape.CurveRenderer
                        ShapePath {
                            strokeWidth: 0
                            fillItem: previewContent
                            PathRectangle {
                                width: previewContent.width
                                height: previewContent.height
                                topLeftRadius: 0
                                topRightRadius: 0
                                bottomLeftRadius: windowItem.cardRadius
                                bottomRightRadius: windowItem.cardRadius
                            }
                        }
                    }
                }
            }
        }

        Rectangle {
            visible: sourceView.enableDelegateBorders
            anchors.fill: parent
            color: "transparent"
            opacity: 0.1
            antialiasing: true
            radius: windowItem.cardRadius
            border {
                color: "#000000"
                width: 1
            }
        }
    }
}
