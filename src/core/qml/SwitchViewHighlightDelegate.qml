// Copyright (C) 2024 lbwtw <xiaoyaobing@uniontech.com>.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick


Item {
    id: root
    property ListView sourceView: ListView.view
    readonly property int aniDuration: 200
    readonly property bool customFollow: sourceView !== null && !sourceView.highlightFollowsCurrentItem

    visible: sourceView && sourceView.currentItem !== null

    states: State {
        name: "customFollow"
        when: root.customFollow && root.sourceView.currentItem !== null

        PropertyChanges {
            target: root
            restoreEntryValues: false
            x: root.sourceView && root.sourceView.currentItem ? root.sourceView.currentItem.x : 0
            y: root.sourceView && root.sourceView.currentItem ? root.sourceView.currentItem.y : 0
            width: root.sourceView && root.sourceView.currentItem ? root.sourceView.currentItem.width : 0
            height: root.sourceView && root.sourceView.currentItem ? root.sourceView.currentItem.height : 0
        }
    }

    Behavior on x {
        enabled: root.customFollow && root.width > 0
        NumberAnimation {
            duration: root.aniDuration
            easing.type: Easing.OutExpo
        }
    }

    Behavior on width {
        enabled: root.customFollow && root.width > 0
        NumberAnimation {
            duration: root.aniDuration
            easing.type: Easing.OutExpo
        }
    }

    Rectangle {
        anchors {
            fill: parent
            leftMargin: root.sourceView ? root.sourceView.thumbnailSpacing / 2 - root.sourceView.borderWidth : 0
            rightMargin: root.sourceView ? root.sourceView.thumbnailSpacing / 2 - root.sourceView.borderWidth : 0
            topMargin: root.sourceView ? root.sourceView.vMargin / 2 - root.sourceView.borderWidth : 0
            bottomMargin: root.sourceView ? root.sourceView.vMargin / 2 - root.sourceView.borderWidth : 0
        }
        color: "transparent"
        radius: root.sourceView ? root.sourceView.radius : 0
        border {
            width: root.sourceView ? root.sourceView.borderWidth : 0
            color: "#0081FF"
        }
    }
}
