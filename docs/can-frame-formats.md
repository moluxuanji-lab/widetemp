# 探测器与 BMS CAN 帧格式

本文记录 `lince_FireExitingGuisherController` 接收路径实际使用的 CAN 帧格式，供
现场抓包、上位机/工具解析和故障排查对照。控制板 CAN1/CAN2 默认 250 kbps
（`CAN_DEF_BAUD`），业务帧均使用 29 位扩展帧、数据帧（`RT_CAN_EXTID`、
`RT_CAN_DTR`）。协议没有在帧内区分总线类型；探测器应答过滤器注册在 CAN1/CAN2
两侧（支持冗余接收），BMS 上行过滤器仅注册在 CAN2（见下文）。

## 探测器（Detector）

ID 定义见 `applications/detector.h`：

- 控制器请求：`0x0000FE00 + detector_id`（`detector_id` 为 1..8）。
- 探测器应答：`0x1000FE00 + detector_id`。

### 请求（控制器 → 探测器）

- 固定 8 字节扩展数据帧（DLC = 8）。
- `data[0]`：探测器编号（1..8）。
- `data[1]`：`0xFF`。
- `data[2..7]`：`0x00`。

### 应答（探测器 → 控制器）

- 扩展数据帧，**允许 7 或 8 字节**（DLC = 7 或 8）。解析只使用
  `data[0..6]`，第 8 字节可省略或忽略。
- 探测器编号由 CAN ID 低 8 位给出，不在数据区内重复。
- `data[0]`：bit 3..7 为探头自报故障位（`(data[0] >> 3) & 0x1F`）。
- `data[3..6]` 为传感器读数位域：
  - 温度：`((data[3] << 3) | (data[4] >> 5)) & 0x7FF`，换算为
    `raw / 10 - 40` ℃。
  - CO：`((data[4] << 6) | (data[5] >> 2)) & 0x7FF`，单位 ppm。
  - 烟雾：`((data[5] << 7) | (data[6] >> 1)) & 0x1FF`，换算为
    `raw * 101 / 100` mg/m³。

## BMS（电池管理系统）

ID 定义见 `applications/bms.h`。`BMS_processRx()` 只接收下列两个 ID 的上行帧；
BMS 过滤器仅在 CAN2 注册（`BMS_registerCan()` 中 `port = CAN_PORT_2`），因此 CAN1
上的 BMS 帧不会进入 `BMS_processRx()`，也不会增加 `bms_drops`；控制器另有发往
BMS 的状态上传帧，同样通过 CAN2 发送。

### BMS 上行（BMS → 控制器）

以下两类帧均为**固定 8 字节扩展数据帧**（DLC = 8），`data[7]` 是前 7 字节
（`data[0..6]`）的 8 位累加和：`data[7] == (sum(data[0..6]) & 0xFF)`。

- `0x10FE0000`（温度）：
  - `data[1]`：厂家编号。
  - `data[2]`：软件版本原始值。
  - `data[3]`：温度原始值（0..240；实际温度 = 原始值 - 40 ℃）。校验正确但 `> 240` 的帧仍刷新通信存活时间，同时清除旧温度并停止待确认报警定时器；它不产生新报警，不改变已确认温度报警等级或已锁存的系统火警等级，下一帧仍须重新评估。
  - `data[6]`：保留字节，上位机沿用旧版默认值，固件忽略。
  - 其余字节保留或属于校验和。
- `0x10FF0000`（时间）：
  - `data[0..1]`：年份，高字节在前。
  - `data[2]`：月；`data[3]`：日；`data[4]`：时；`data[5]`：分；`data[6]`：秒。
  - `data[7]`：校验和。
  - 年份须为 1970～9999，并校验月日时分秒范围、`mktime` 可表示性及规范化后字段一致性。无效时间不覆盖上一份有效时间。

校验和错误的帧不会更新数据；首次出错会置位校验错误状态并记录
`checksum err:rx=... calc=...`，恢复后记录 `checksum err cleared`。

### 控制器状态上传（控制器 → BMS）

- ID `0x18FF301D`，固定 8 字节扩展数据帧（DLC = 8），按地址 1～8 循环发送。屏蔽槽（含安装范围之外的槽）在 `data[7]` 置 `detNoSample`（bit6），温度和 CO 占位字节为 0。消费方必须先检查该位，不能把占位字节解释为 -40 ℃ 或 0 ppm。该槽的传感器故障和离线位清零，不计入汇总；已锁存的火警仍由系统复位清除。重新启用后清除 `detNoSample` 并按通信状态报告离线，收到首个有效样本（包括 0 ℃、CO 0）后更新读数。
- `data[7]` 是状态标志位（bmsOffline / fltSmoke / fltCo / fltTemp /
  detOffline / detFire / detNoSample），不是累加和；bit7 保留。位域定义见
  `applications/bms_codec.c` 中 `bms_codec_pack_upload()`。

## 丢弃与可见日志

探测器与 BMS 接收路径在发布数据前校验帧类型与长度：

- 探测器：拒绝 `ide != RT_CAN_EXTID`、`rtr != RT_CAN_DTR`、`len < 7` 或
  `len > 8`，以及未知 CAN 端口；有效帧仍要求 `detector_id` 在 1..8。
- BMS：拒绝 `ide != RT_CAN_EXTID`、`rtr != RT_CAN_DTR` 或 `len != 8`；
  未知 ID 记录 `RX invalid ID 0x...`。

被丢弃的畸形帧使用 `LOG_W` 输出（发布固件的 `DBG_LVL=DBG_INFO` 可见），
包含端口、当前帧的 `len/ide/rtr` 和累计计数，例如：

```
CAN2 RX reject len=6 ide=0 rtr=0 type=1 length=0
CAN RX reject unknown port=255 len=8 ide=1 rtr=0 unknown=1
```

同一实例/端口最多每 10 秒输出一次，避免总线故障时刷屏；计数仍对所有丢弃帧
累加。主机回归用例见 `tests/firmware-reliability/can.c`。
