# Steam Link OSC 协议要点（逆向所得）

> **重要声明**：Valve **没有公开** Steam Link 的这套 OSC 协议。本文与代码里的
> 映射全部逆向自社区 VRCFT 模块 [ykeara/LinkFT](https://github.com/ykeara/LinkFT)
> （C#/MIT，registry 名 “SteamLink VRCFT Module”，DLL `SteamLinkVRCFTModule.dll`）
> 及其附带的[非官方规格笔记](https://github.com/ykeara/LinkFT/blob/main/docs/SteamLinkSpec.md)。
> 该上游自己也标注 “EXPERIMENTAL and may change without notice”。
> 所有「已确认」仅指**与上游接收/解析代码一致**，头显固件或 Steam Link 版本更新
> 都可能改变格式，**必须真机复核**（见 docs/verification.md）。

## 传输

- OSC 1.0 over **UDP 9015**（Steam Link 设置中的 “OSC Output Port”，上游默认 9015）。
  【已确认：上游 `OSCHandler` 以 `DEFAULT_PORT = 9015` 绑定 `127.0.0.1`】
- 发送方是**本机**的 Steam Link PC 客户端：头显的眼动/面捕数据经串流通道回到 PC，
  由 PC 端转成 OSC 发到 9015。因此不需要路由器/防火墙放行，但同机只能有一个接收者。
  【已确认：上游只绑 127.0.0.1；本模块绑 INADDR_ANY:9015，兼容远程发送端】
- **bundle 拆分**：一次面捕/眼动的参数会被按网络状况拆成**多个 bundle、多个数据报**
  （上游规格笔记原文：“Bundles appear to be somewhat fluid based on Network Conditions”，
  其示例即把同一组 `/sl/xrfb/facew/*` 拆成 3 个 BUNDLE）。每个数据报自身是完整可解析的
  OSC 包（`#bundle` 或单消息）；「重组」= 跨数据报按地址累积最新值，而不是字节级拼接。
  【已确认：上游逐数据报独立解析、写入同一份状态表】

## 地址与语义

### 眼动（头显里开启 “Share eye tracking data”）

| 地址 | 值 | 语义与用法 | 状态 |
|---|---|---|---|
| `/sl/eyeTrackedGazePoint` | 3 × float | **注视点是 3D 点**（上游规格：3 floats，representing a 3d point in space the user is looking at），不是 2D。本模块按上游用法把它当作**头部局部、-Z 前**的方向向量归一化后写 gaze 方向 | 【已确认】（3D/float×3 与上游一致）；坐标系假定头部局部（上游 `atan2(x, -z)` 的用法隐含），**绝对坐标系与单位（米？射线？）未确认** |
| `/sl/xrfb/facew/EyesClosedL` / `EyesClosedR` | 1 × float | 闭眼度，`[0,1]`（1=全闭）。睁眼度 `1 - clamp(closed + closed*squint)`，squint 取 `LidTightenerL/R` | 【已确认：上游特判写入 eyelids[] 并同公式】 |
| `/avatar/parameters/LeftEyeX/Y`、`RightEyeX/Y` | 1 × float | VRC 头像旧参数（眼球偏转）。与注视点重复，值域未核对 | 【未确认；本模块忽略并计数】 |
| `/avatar/parameters/*EyeLid*`、`*SqueezeToggle`、`*WidenToggle` | float/int | VRC 头像眼睑参数/开关 | 【未确认；忽略】 |
| `/tracking/eye/CenterVecFull` | float × 3? | 疑似注视中心向量 | 【未确认：上游未使用；忽略】 |
| `/tracking/eye/EyesClosedAmount` | 1 × float | 疑似合并闭眼度 | 【未确认：上游未使用；忽略】 |

**没有 2D 屏幕注视点**。上游协议里不存在逐眼 2D 坐标，因此本模块从不置
`FGB_ATTR_LEFT/RIGHT_POINT`，也**绝不**置 `FGB_ATTR_POINT_VIEWPORT`（ADR-0033 的
「已标定到该眼显示视口」条件无从确认）。方向来自 3D 注视射线，属真实眼动数据；
当注视消息缺失、参数不足 3 个、含 NaN/Inf、为零向量，或**距上次有效注视超过
500ms** 时，本模块**不置任何方向位**，绝不伪造 `(0,0,-1)`、也不沿用旧方向。
500ms 是为了在头显关闭「分享眼动数据」而面捕仍在发送时及时失效。

### 坐标系：仍未真机确认（0.1.2 起有闸门）

`/sl/eyeTrackedGazePoint` 只是「用户正在看的那个空间点」，**Valve 没有说清这个点在
哪个空间里、原点在哪、单位是什么**。本模块沿用上游 `atan2(x, -z)` 的写法，把它当成
「头部局部、-Z 向前、原点在眼睛附近」的点，归一化后直接当方向用。这个假设只在
**视线落在该坐标系原点附近发出的射线上**时成立：

| 真实情况 | 归一化后的结果 | 下游看到的症状 |
|---|---|---|
| 头部局部、-Z 前、原点在眼（假设成立） | 方向正确，偏航/俯仰随眼动平滑变化 | 正常 |
| 头部局部但 **+Z 朝前** | 直视前方 ≈ ±180°，左右顾盼时在 ±180° 两侧翻面 | 只有 0 和 1，来回跳 |
| **原点在房间/地面**（世界坐标） | 眼高 1.6 m 会变成约 +40°~+70° 的俯仰 | 方向常年贴满 1 |

0.1.2 起加了闸门：反推的 |yaw| 或 |pitch| 超过 **60°**（人眼在头内转不到的角度）
就整帧丢弃、不置方向位，并把原始注视点与角度写进日志（每 5 秒最多一条）：

```
WARN native: Steam Link 注视方向超出人眼范围，已丢弃 N 帧：原始注视点 (x, y, z)，
按「头部局部、-Z 向前」算得 yaw=…° pitch=…°。若长期如此，说明 /sl/eyeTrackedGazePoint
的坐标系与本模块假设不符
```

这条日志就是修坐标系的钥匙：拿到一两行原始值（配合「直视前方 / 看左 / 看右 / 看天花板」
的动作）就能判定是上表哪一行，再决定是翻 z 轴还是减去头部原点。**在真机取值确认前，
不要把这些坐标硬编码成「某个方向就是对的」。**

### 取值用的诊断行（0.1.3 加入，0.1.4 起由 `gaze_diag` 控制）

闸门只能抓住「明显离谱」的那一档；2026-12-05 的第二次真机测试里闸门一次都没触发，
说明方向落在「像人眼但常年 ≥30°」的灰色地带——照样会被 30° 满量程夹成 1。所以 0.1.3
每 5 秒打两行诊断（ASCII，各自约 82 字节，避开宿主 192 字节的日志缓冲）。**结论：**
这两行证明模块侧没有问题——`|p|≈1.00`、`p.z<0`（-Z 朝前）、`LX = yaw/45` 严格成立；
真正的毛病在宿主侧（blob 与 `/tracking/eye/*` 双驱动，见 FaceGaze-Bridge 的 ADR-0043 §4）。
0.1.4 起默认关闭，`config.ini` 写 `gaze_diag = 1` 才输出。

```
INFO native: Steam Link: [gaze] 450/450 p=(0.021,-0.004,2.145) |p|=2.145 -Z:yaw=179.4,pitch=-0.1 +Z:yaw=0.6
INFO native: Steam Link: [gaze] alt cv3=(0.020,0.000,1.000) dot=0.021 LX=0.210 LY=-0.030 RX=0.220 RY=-0.040
```

- 第一行 `450/450` = 本周期写帧数 / 其中真正发出方向位的帧数。后者长期为 0 说明是
  「没收到注视消息」或「全被闸门拦了」，不是坐标系算错。
- `-Z:yaw` 是当前实现的口径，`+Z:yaw` 是翻过 z 的另一读法；两者相差 180°。哪个跟着
  眼动平滑变化，哪个就是对的。
- `|p|` 是注视点离原点的距离。头部局部时它等于注视距离（0.3~10 m）；若它随头部位置
  漂移、且 `p` 的 y 分量常年停在 1.5 附近，原点就在房间地面。
- `cv3=(…)` 是 `/tracking/eye/CenterVecFull`，`dot` 是它与 normalize(注视点) 的点积。
  **dot≈1 说明两者是同一条射线**（坐标系一致，问题只在 +Z/-Z 或原点平移）；
  差得远说明注视点根本不是头部局部的东西。
- 第二行的 `LX/LY/RX/RY` 是 Valve 自己算好的归一化眼球偏转。它平滑而注视点算出的角度
  常年 >30°，基本就锁定「原点不在头部」。

这三条凑齐，坐标系不用猜也能定下来。确认后这行日志改成 `debug` 开关或删掉。

### 面捕（头显里开启 “Share Face tracking data”）

`/sl/xrfb/facew/<名>`，1 × float，权重语义为 **Meta Quest 面捕（XR Faceblend，
`facew` ≈ FaceBlend weights）** 的系数名，上游按 `[0,1]` 直接使用（`EyesLook*`
按 faceblend 文档是 `[-1,1]`，本模块不使用）。【系数命名已确认；值域除 `EyesLook*`
外未逐一核对，真机需要确认是否出现 >1 或负值】

`/sl/xrfb/facec/LowerFace`、`UpperFace`：疑似分区域置信度/开关（facec ≈ confidence?），
上游未使用。【未确认；忽略并计数】

## facew → Unified Expressions 映射

目标名全部使用 FGB 的 Unified Expressions 88 形状（`shape_names.hpp` 口径），
与上游 VRCFT 的 `UnifiedExpressions` 枚举一一对应【已确认：逐条取自上游
`mapOSCDirectXRFBUnifiedExpressions` 字典】：

| 来源（/sl/xrfb/facew/） | 目标形状 |
|---|---|
| UpperLidRaiserL/R | EyeWideLeft/Right |
| LidTightenerL/R | EyeSquintLeft/Right |
| InnerBrowRaiserL/R | BrowInnerUpLeft/Right |
| OuterBrowRaiserL/R | BrowOuterUpLeft/Right |
| BrowLowererL/R | BrowPinchLeft/Right + BrowLowererLeft/Right |
| JawDrop / JawSidewaysLeft / JawSidewaysRight / JawThrust | JawOpen / JawLeft / JawRight / JawForward |
| MouthLeft / MouthRight | MouthLower+MouthUpper（同侧两份） |
| ChinRaiserT / ChinRaiserB | MouthRaiserUpper / MouthRaiserLower |
| DimplerL/R | MouthDimpleLeft/Right |
| LipsToward | MouthClosed |
| LipCornerPullerL/R | MouthCornerPull + MouthCornerSlant（同侧两份） |
| LipCornerDepressorL/R | MouthFrownLeft/Right |
| LowerLipDepressorL/R | MouthLowerDownLeft/Right |
| UpperLipRaiserL/R | MouthUpperUpLeft/Right（上游标注 “something odd here”，真机复核） |
| LipTightenerL/R | MouthTightenerLeft/Right |
| LipPressorL/R | MouthPressLeft/Right |
| LipStretcherL/R | MouthStretchLeft/Right |
| LipPuckerL/R | LipPuckerUpper+LipPuckerLower（同侧两份） |
| LipFunnelerLB/LT/RB/RT | LipFunnelLower/Upper × 左右 |
| LipSuckLB/LT/RB/RT | LipSuckLower/Upper × 左右 |
| CheekPuffL/R | CheekPuffLeft/Right |
| CheekSuckL/R | CheekSuckLeft/Right |
| CheekRaiserL/R | CheekSquintLeft/Right |
| NoseWrinklerL/R | NoseSneerLeft/Right |
| TongueRetreat / TongueTipAlveolar / TongueOut | TongueBendDown / TongueCurlUp / TongueOut |
| ToungeTipInterdental / TongueTipInterdental | **不映射**（UE 88 形状里没有对应项），两种拼写都按已知地址接受 |
| EyesLookDown/Left/Right/Up × L/R | **不使用**（注视以 `/sl/eyeTrackedGazePoint` 为准），忽略并计数 |

真机日志确认 Valve 把 `Tongue` 拼成了 `Tounge`，并且**不止一条**：2026-12-05 的诊断包
里 `/sl/xrfb/facew/ToungeTipAlveolar` 每帧都来（`ToungeTipInterdental` 也在）。0.1.2 起
在查表前统一把 `Tounge` 改回 `Tongue`，所以两张表、文档都只写正确拼写；`TongueTipAlveolar`
因此能正常驱动 `TongueCurlUp`，`TongueTipInterdental` 在 Unified Expressions 里没有对应
形状，只接收不驱动。

`FrontDorsalPalate`、`MidDorsalPalate`、`BackDorsalVelar`（上游注释掉、未映射到 UE）
真机确认 **Valve 确实在发**：0.1.2 上线后未知地址就从 `ToungeTipAlveolar` 换成了
`FrontDorsalPalate`，约 200 条/秒。它们同样是「已知地址、无形状」，收下并计入
`known_ignored`，不再刷未知地址告警。

上游模块还有两处自标 “?? fix some weird ft things need to check” 的后处理：
`MouthUpperDeepen* = max(0, MouthUpperUp* − NoseSneer*)` 与
`LipSuckUpper* = min(1 − MouthUpper*^(1/6), LipSuckUpper*)`。本模块**未移植**这两处
启发式（上游自己不确定），真机验收时若发现上唇内翻/上提失真再考虑加入。

## 语义与置信度

- 注视射线是**融合后的单一 3D 点**，无逐眼方向、也无从推vergence：
  左右眼与合并通道共用同一条归一化射线。逐眼 `gaze_confidence = 0.8`、
  合并 `0.9`（设备级眼动，高于摄像头估计；「融合射线冒充逐眼」的折价见上）。
- 睁眼度 `openness_confidence = 1.0`（上游同样直接采信）。
- 不提供瞳孔（协议中无此数据）、头姿（协议中无此地址）、2D 注视点。

## 能力声明依据

- `expression`：facew 映射为已确认的数据通路。
- `eyes`：`EyesClosedL/R` + `LidTightener*` 给出逐眼睁眼度（属性级声明，无瞳孔）。
- `gaze`：`/sl/eyeTrackedGazePoint` 是真实眼动的注视射线（3D），可写方向；
  没有 2D 点，所以不声明任何视口标定。

## 冲突

同一端口只能有一个接收者。VRCFT（其 SteamLink 模块）、其它 OSC 中继都可能占
9015；绑定失败时模块卡片会给出端口与原因。改端口：在模块目录写 `config.ini`：

```ini
port = 9016
```

并在 Steam Link 设置里同步改 “OSC Output Port”。
