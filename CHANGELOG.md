# 更新日志

遵循 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/) 与语义化版本。

## [0.1.4] - 2026-12-05
### 变更
- `[gaze]` 诊断行默认关闭，改成 `config.ini` 的 `gaze_diag = 1` 才输出。坐标系的疑问
  2026-12-05 已经查清（注视点是单位向量、-Z 朝前，与 Valve 自己的 `LeftEyeX/Y`
  严格成比例，模块侧没问题），留着是为了协议再变时不必再发诊断版，但正常用户不需要
  这 2 行 / 5 秒的噪声。

## [0.1.3] - 未发布
### 新增
- 眼动诊断行（每 5 秒，`[gaze]` 开头，ASCII，约 82 字节）：把同一份眼动的三种编码
  并排打印——注视点原始值 + 按 -Z / +Z 两种朝向算出的偏航/俯仰、`CenterVecFull` 与
  注视点方向的点积、以及 Valve 自己算好的头像偏转 `LeftEyeX/Y`、`RightEyeX/Y`。
  第二次真机测试里 0.1.2 的闸门一次都没触发，说明方向落在「像人眼但常年 ≥30°」的
  灰色地带（照样会被 30° 满量程夹成 1），光看输出已经分不清是哪种坐标系错法，
  必须拿 Valve 自己的另一种编码当标尺。**临时诊断，坐标系确认后改 debug 开关或删掉。**
  （0.1.4 已按此落地：默认关闭，`config.ini` 的 `gaze_diag = 1` 打开。）

### 修复
- `FrontDorsalPalate`、`MidDorsalPalate`、`BackDorsalVelar` 按已知地址接受：真机确认
  Valve 确实在发（0.1.2 上线后未知地址就从 `ToungeTipAlveolar` 换成了它，约 200 条/秒）。

## [0.1.2] - 未发布
### 修复
- 注视方向加可信度闸门：反推出的俯仰/偏航超出 ±60°（人眼转不到的角度）时整帧丢弃、
  不置任何方向位，并把原始注视点与角度写进日志（每 5 秒最多一条）。
  对应真机反馈「眼动输出只有在 0 和 1 之间跳、没有中间值、方向基本都贴 1」：
  那是坐标系假设不成立时归一化出来的 ±90°~±180°，落到下游就是字节 0/255 来回翻。
  宁可这一帧没有眼动，也不把眼球常年顶在眼角；但根因（`/sl/eyeTrackedGazePoint`
  的原点与朝向）仍待真机取值确认，见 `docs/protocol.md`。
- 兼容 Valve 的 `Tounge` 拼写：`/sl/xrfb/facew/ToungeTipAlveolar`（真机每帧都在发）
  在查表前统一改回 `Tongue`。舌头上卷不再丢数据，也不再每 5 秒刷一条未知地址告警
  ——0.1.1 只给 `ToungeTipInterdental` 开了后门，漏了 Alveolar。

## [0.1.1] - 未发布
### 修复
- 兼容 Valve 的舌部地址拼写：`/sl/xrfb/facew/ToungeTipInterdental`（真机实际发送）与
  正确拼写 `/sl/xrfb/facew/TongueTipInterdental` 都按已知地址接受，不再计入未知地址。
  两者在 Unified Expressions 中没有对应形状，不驱动表情。
- 未知地址 / 参数异常告警改为每 5 秒最多一条累计日志，避免高频数据把 engine.log 撑爆。
- 断流检测取本帧时刻与最后收包时刻的较大值，修复「已 18446744073 秒没有数据」的
  无符号下溢，避免误报并避免丢弃刚收到的有效帧。
- 注视方向距上次有效消息超过 500ms 即失效，头显关闭眼动分享后不再沿用旧方向。

## [0.1.0] - 未发布
### 新增
- Steam Link OSC（本机 UDP 9015，`/sl/*`）→ 眼动注视方向、睁眼度与 Unified Expressions 面捕表情。
- bundle 跨包重组：Valve 按网络状况拆分的多个 `#bundle` 数据报按地址累积合并。
- 56 条 `/sl/xrfb/facew/*` → Unified Expressions 映射（与上游 VRCFT 模块同表）。
- 未知地址 / 参数缺失 / NaN / 越界全部计数并清洗，不静默污染帧。
- 注视点不可用时不置任何方向属性（绝不伪造 (0,0,-1)）。
- `config.ini` 支持覆盖端口。
- 协议单测 + bundle 单测 + 通过真实 ABI 的端到端冒烟测试。

### 已知限制
- Valve 未公开该协议，实现基于社区逆向（ykeara/LinkFT），未真机验证，状态为未验证。
- `/sl/eyeTrackedGazePoint` 的坐标系（是否头部局部、单位）未公开确认。
- 上游两处自标「需要再核对」的后处理（MouthUpperDeepen / LipSuckUpper）未移植。
