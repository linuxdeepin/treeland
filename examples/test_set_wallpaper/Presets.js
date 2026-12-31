// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

.pragma library

const speed = [qsTr("速度"), 0.1, 3, 1, 1]
const effects = [
    { name: qsTr("水镜 · 涟漪"), file: "water", image: true, presses: true,
      sliders: [[qsTr("涟漪折射"), 0, 1.6, 0.85, 0], speed, [qsTr("尾波强度"), 0, 2, 1, 2]] },
    { name: qsTr("窗上细雨"), file: "rain", image: true,
      sliders: [[qsTr("折射"), 0.1, 1.6, 1, 0], speed, [qsTr("雨量"), 0.1, 0.85, 0.4, 2],
                [qsTr("雾气"), 0, 1, 0.58, 3]] },
    { name: qsTr("潮汐"), file: "tide",
      sliders: [[qsTr("晨昏暖度"), 0, 1, 0.6, 0], speed, [qsTr("波光"), 0, 1, 0.65, 2]] },
    { name: qsTr("江畔烟花"), file: "fireworks", presses: true,
      sliders: [[qsTr("绽放范围"), 0.08, 0.42, 0.23, 0], speed, [qsTr("自动烟花"), 0, 1, 0.72, 2]] }
]
const templates = [
    {name: effects[0].name, layers: ["image", "water"]},
    {name: effects[1].name, layers: ["image", "serif", "rain"]},
    {name: qsTr("潮汐时钟"), layers: ["tide", "rolling"]},
    {name: effects[3].name, layers: ["fireworks"]},
    {name: qsTr("雨中水镜"), layers: ["image", "dial", "rain", "water"]}
]
const clocks = ["rolling", "dial", "serif", "flip", "horizon"]
const clockNames = [qsTr("流光 · 滚动数字"), qsTr("星轨 · 指针"), qsTr("晚报 · 衬线"),
                    qsTr("刻影 · 悬浮翻页"), qsTr("日月 · 昼夜弧")]

function defaults(sliders) {
    const values = [0, 0, 0, 0]
    for (const s of sliders) values[s[4]] = s[3]
    return values
}

function layer(kind, photo) {
    const item = {visible: true, opacity: 1}
    if (kind === "image")
        return Object.assign(item, {type: kind, name: qsTr("背景图片"), source: photo})
    if (kind === "color")
        return Object.assign(item, {type: kind, name: qsTr("纯色背景"), color: "#1d3650"})
    if (clocks.includes(kind))
        return Object.assign(item, {type: "clock", name: qsTr("本地时钟"), opacity: 0.72,
                                    style: kind, x: 0.5, y: 0.115, scale: 1})
    const effect = effects.find(e => e.file === kind)
    return Object.assign(item, {type: "shader", name: effect.name, preset: kind,
        source: "qrc:/presets/" + kind + ".frag.qsb", textured: !!effect.image,
        pointer: true, animated: true, presses: !!effect.presses,
        parameters: defaults(effect.sliders), sliders: effect.sliders})
}

function describe(item) {
    if (item.type === "image") return qsTr("图片")
    if (item.type === "color") return item.color
    if (item.type === "clock") return clockNames[clocks.indexOf(item.style)].split(" · ")[0]
    return item.textured ? qsTr("特效") : qsTr("生成")
}
