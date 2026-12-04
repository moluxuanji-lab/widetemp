# 历史记录

历史页只读，不发送 Modbus 或 TFTP 请求，也不会清空已有记录。

## 本机历史

本机数据库 `history-v1.sqlite` 位于 Qt 的 AppLocalDataLocation。时间使用
主机收到有效样本时的 UTC；温度（°C）、烟雾（mg/m³）、CO（ppm）分别允许缺测，缺测在表格和 CSV
中留空，不以 0 表示。设备实际返回的 0 保留。状态码与状态说明必须成对；
未取得真实状态时，两列留空。本页显示最近 1000 行，本机 CSV 导出不截断历史。
此草稿没有删除或过期策略，也不执行清除。

**探测器卡片接入依赖**：当前 main 没有卡片采样信号，本草稿未连接旧 UDP、
在线标志或 Modbus 运行时间。接入探测器卡片后，在 Qt GUI 线程为实际有效的
探测器调用 `HistoryWidget::appendLocalSample`。用卡片校验逻辑按字段判断
有效性；掉线、屏蔽、样本未更新以及传感器故障值不能写入。不要把网络断线
或页面状态代填为设备状态码。未接入时本页可以读取已存在记录，不自动生成记录。

接入计划：订阅 `ModbusUptimeWidget::detectorSnapshotReceived`，
用 `DetectorTelemetry::Reading::value(Temperature/Smoke/Co/Fault)`
取得已通过相应有效性判定的字段，使用 `Snapshot::receivedUtc`；
只有真实故障码存在才填状态码及其对应说明，且 0 是有效的无故障码。

## MCU 日志

按需用现有传输页下载文件，再选择本地的 `data.log` 或
`data_0.log`–`data_94.log`。格式来自固件 `applications/logstore.c`：
无头 CSV，MCU 本地时钟、8 组探测器温度/烟雾原值、BMS 温度原值。
文件未存时区、CO 或状态，导入不推定、不补列。保留来源文件名和行号；
没有完整换行的最后一行、错误日期、超范围或缺列行会被跳过并计数。
一次最多选择 96 个文件；每文件最多 2 MiB，总读取不超过 16 MiB、可显示
记录不超过 50,000 行。达到总上限时请分批选择；不自动扫描目录或拉取设备。

MCU CSV 和本机 CSV 分开导出，不合并时间或字段，不修改源日志。两种导出
均使用 UTF-8 BOM、带引号的 CSV，并采用原子文件替换；不能导出到非 CSV
路径。若本机缺少 Qt SQLite 插件，MCU 导入仍可用，本机写入会明确不可用。
