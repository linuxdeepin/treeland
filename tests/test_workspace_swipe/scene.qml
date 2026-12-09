// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
import QtQuick

Window {
    id: root
    width: 1000
    height: 300
    visible: true
    property QtObject workspace: testWorkspace
    property QtObject controller: testWorkspace.animationController
    property alias handler: workspaceWheelHandler
    property alias flickable: grid
    property alias thumbnailHovered: thumbnailHover.hovered
    property int thumbnailTaps: 0
    property QtObject multitaskview: QtObject {
        property int status: 1
        property QtObject desktop: QtObject {
            property QtObject workspace: testWorkspace
        }
    }
    Flickable {
        id: grid
        x: 500
        width: 500
        height: 300
        contentWidth: width
        contentHeight: 1500
    }
    Item {
        width: 500
        height: 300
        Item {
            anchors.fill: parent
            HoverHandler { id: thumbnailHover }
            TapHandler { onTapped: root.thumbnailTaps++ }
        }
        // WORKSPACE_WHEEL_HANDLER
    }
}
