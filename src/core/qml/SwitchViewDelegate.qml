// Copyright (C) 2024 lbwtw <xiaoyaobing@uniontech.com>.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import QtQuick.Shapes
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
    height: sourceView.fullheight
    width: contanReftWidth < sourceView.delegateMinWidth ? sourceView.delegateMinWidth
                                                         : (contanReftWidth > sourceView.delegateMaxWidth
                                                            ? sourceView.delegateMaxWidth : contanReftWidth)

    Item {
        id: contentItem
        layer.enabled: true
        layer.smooth: true
        smooth: true
        opacity: 0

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
                }

                RowLayout {
                    spacing: 8
                    anchors {
                        fill: parent
                        leftMargin: sourceView.titleHMargin
                        rightMargin: sourceView.titleHMargin
                    }
                    visible: parent.width > 2 * sourceView.iconSize.width ? true : false

                    /*
                    Rectangle {
                        Layout.preferredWidth: parent.width > sourceView.iconSize.width ? sourceView.iconSize.width : 0
                        Layout.preferredHeight: parent.height > sourceView.iconSize.height ? sourceView.iconSize.height : 0
                        Layout.alignment: Qt.AlignVCenter | Qt.AlignHCenter
                        color: "yellow"
                    }
                    */
                    Text {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignVCenter | Qt.AlignHCenter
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
                Layout.fillWidth: true
                Layout.fillHeight: true

                SurfaceProxy {
                    id: proxy
                    live: true
                    anchors.centerIn: parent
                    surface: windowItem.surface
                    maxSize: Qt.size(parent.width, parent.height)
                    radius: 0
                }
            }
        }
    }

    Shape {
        x: contentItem.x
        y: contentItem.y
        width: contentItem.width
        height: contentItem.height
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeWidth: 0
            fillItem: contentItem
            PathRectangle {
                width: contentItem.width
                height: contentItem.height
                radius: sourceView.enableDelegateRadius ? surface.radius : 0
            }
        }
    }

    Rectangle {
        visible: sourceView.enableDelegateBorders
        x: contentItem.x
        y: contentItem.y
        width: contentItem.width
        height: contentItem.height
        color: "transparent"
        opacity: 0.1
        antialiasing: true
        radius: sourceView.enableDelegateRadius ? surface.radius : 0
        border {
            color: "#000000"
            width: 1
        }
    }
}
