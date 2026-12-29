// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusmaintenanceclient.h"

#include <array>
#include <utility>
#include <QStringList>

namespace {
// The board needs about 11 s after reset. A silent network permits
// attempts at 0, 4, 8 and 12 s without extending the per-attempt timeout.
constexpr int StartupWindowMs = 15000;
constexpr int StartupRetryMs = 1000;
constexpr int ConnectTimeoutMs = 3000;
constexpr int ReadTimeoutMs = 1500;
// Alternate board and telemetry reads, giving each a one-second cycle.
constexpr int PollIntervalMs = 500;
constexpr std::array RetryDelayMs = {1000, 2000, 4000, 8000, 10000};
namespace Tags = ModbusReadTags;
constexpr Tags::Block DetectorBlock{DetectorTelemetry::Address, DetectorTelemetry::RegisterCount};
constexpr int MaxResponseSize = 9 + DetectorTelemetry::PayloadBytes;
constexpr quint16 SnapshotValid = 0x8000u;
constexpr quint8 UnitId = 1;

quint8 octet(const QByteArray &bytes, int index)
{
    return static_cast<quint8>(bytes.at(index));
}

quint16 word(const QByteArray &bytes, int index)
{
    return (quint16(octet(bytes, index)) << 8) | octet(bytes, index + 1);
}

quint32 dword(const QByteArray &bytes, int index)
{
    return (quint32(word(bytes, index)) << 16) | word(bytes, index + 2);
}
QString formatApplicationVersion(quint16 raw)
{
    return QStringLiteral("%1.%2.%3")
        .arg(raw / 10000u)
        .arg((raw / 100u) % 100u)
        .arg(raw % 100u);
}
QString summary(quint16 flags, std::initializer_list<QString> labels, const QString &empty)
{
    QStringList items;
    quint16 mask = 1;
    for (const auto &label : labels) {
        if (flags & mask)
            items << label;
        mask <<= 1;
    }
    return items.isEmpty() ? empty : items.join(QStringLiteral("、"));
}
}

ModbusMaintenanceClient::ModbusMaintenanceClient(QHostAddress address, quint16 port)
    : m_fixedAddress(address), m_port(port)
{
    m_socket.setReadBufferSize(MaxResponseSize + 1);
    m_pollTimer.setTimerType(Qt::PreciseTimer);
    m_pollTimer.setInterval(PollIntervalMs);
    m_deadline.setSingleShot(true);
    m_startupDeadline.setSingleShot(true);
    m_startupDeadline.setTimerType(Qt::PreciseTimer);
    connect(&m_startupDeadline, &QTimer::timeout, this, [this] {
        QString detail = m_startupFailure;
        if (m_connectionState == ConnectionState::Connecting)
            detail = tr("尚未建立 TCP 连接");
        else if (m_connectionState == ConnectionState::Connected)
            detail = tr("TCP 已连接，未收到有效的首次读数");
        stopConnection(tr("连接超时，请重试"), tr("等待板卡上线超时（%1 秒）。%2，请检查设备和网络后手动重试")
                           .arg(StartupWindowMs / 1000).arg(detail));
    });
    m_retryTimer.setSingleShot(true);
    m_retryTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_retryTimer, &QTimer::timeout, this, [this] {
        if (m_connectionState == ConnectionState::RetryWait)
            connectSocket();
    });

    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        if (m_connectionState != ConnectionState::Connecting)
            return;
        m_connectionState = ConnectionState::Connected;
        // A new TCP socket may point at a replacement behind the same IP.
        // No detector identity is exposed by the v1 payload.
        emit resetDetectorCache();
        m_hadConnection = true;
        m_uptimeOnly = false;
        m_telemetryUnsupported = m_detectorNext = false;
        m_deadline.stop();
        setConnectionStatus(tr("读取中"), tr("已连接，等待读取"));
        m_pollTimer.start();
        sendRead(Read::Uptime);
    });
    connect(&m_socket, &QTcpSocket::disconnected, this, [this] {
        if (m_connectionState == ConnectionState::Connected)
            handleConnectionLoss(tr("连接中断"));
    });
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    connect(&m_socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
#else
    connect(&m_socket, QOverload<QAbstractSocket::SocketError>::of(&QTcpSocket::error), this, [this](QAbstractSocket::SocketError) {
#endif
        if (m_connectionState == ConnectionState::Connecting)
            handleConnectionLoss(tr("连接失败：%1").arg(m_socket.errorString()));
        else if (m_connectionState == ConnectionState::Connected)
            handleConnectionLoss(tr("连接中断：%1").arg(m_socket.errorString()));
    });
    connect(&m_socket, &QTcpSocket::readyRead, this, [this] {
        if (m_config && !m_config->begin) {
            // The callback may finish and release the exchange during this call.
            const auto receive=m_config->receive;
            receive();
            return;
        }
        receiveRead();
        beginConfigIfIdle();
    });
    connect(&m_pollTimer, &QTimer::timeout, this, [this] { sendRead(m_detectorNext && !m_telemetryUnsupported ? Read::Detectors : Read::Uptime); });
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        if (m_pending == Read::Restart) {
            stopConnection(tr("重启未确认，请重连"), tr("未收到重启应答，请重连确认设备状态"));
            return;
        }
        if (m_pending == Read::FactoryRestore) {
            stopConnection(tr("恢复未确认，请重连"), tr("未收到恢复出厂固件应答，请重连确认设备状态"));
            return;
        }
        if (m_connectionState == ConnectionState::Connecting)
            handleConnectionLoss(tr("连接超时"));
        else if (m_connectionState == ConnectionState::Connected && m_pending != Read::None)
            handleConnectionLoss(tr("读取超时"));
    });
}

ModbusMaintenanceClient::~ModbusMaintenanceClient()
{
    m_sessionReady = false;
    emit configurationReady(false);
    cancelConfig();
    disconnect(&m_socket, nullptr, this, nullptr);
    m_socket.abort();
}

void ModbusMaintenanceClient::requestRestart(quint64 id)
{
    if (m_config || m_connectionState != ConnectionState::Connected || !m_capable ||
        m_socket.state() != QAbstractSocket::ConnectedState || !restartTargetMatches() ||
        m_factoryRestoreRequestId != 0 || m_pending == Read::FactoryRestore) {
        emit restartFinished(id);
        refreshMaintenanceTarget();
        return;
    }
    m_restartRequestId = id;
    refreshMaintenanceTarget();
    if (m_pending == Read::None)
        sendRead(Read::Restart);
}

void ModbusMaintenanceClient::requestFactoryRestore(quint64 id)
{
    if (m_config || m_connectionState != ConnectionState::Connected || !m_factoryCapable ||
        m_socket.state() != QAbstractSocket::ConnectedState || !restartTargetMatches() ||
        m_restartRequestId != 0 || m_pending == Read::Restart) {
        emit factoryRestoreFinished(id);
        refreshMaintenanceTarget();
        return;
    }
    m_factoryRestoreRequestId = id;
    refreshMaintenanceTarget();
    if (m_pending == Read::None)
        sendRead(Read::FactoryRestore);
}

bool ModbusMaintenanceClient::canConfigure() const
{
    return m_sessionReady && restartTargetMatches() && m_connectionState==ConnectionState::Connected
        && m_socket.state()==QAbstractSocket::ConnectedState && !m_config
        && !m_restartRequestId && !m_factoryRestoreRequestId
        && m_pending!=Read::Restart && m_pending!=Read::FactoryRestore;
}

void ModbusMaintenanceClient::submitConfig(QObject *context, ModbusConfigExchange exchange)
{
    Q_ASSERT(!m_config);
    m_config=std::move(exchange);
    m_configDestroyed=connect(context,&QObject::destroyed,this,[this] {
        finishConfig(bool(m_config->begin)); // No request in flight if still queued.
    });
    m_pollTimer.stop();
    refreshMaintenanceTarget();
    beginConfigIfIdle();
}

void ModbusMaintenanceClient::beginConfigIfIdle()
{
    if (m_pending!=Read::None || !m_config || !m_config->begin) return;
    m_beforeConfig=m_status;
    setConnectionStatus(tr("配置中"), tr("配置通信中，监控轮询已暂停"));
    auto begin=std::exchange(m_config->begin,{});
    begin();
}

void ModbusMaintenanceClient::finishConfig(bool synchronized)
{
    if (!m_config) return;
    disconnect(m_configDestroyed);
    const bool started=!m_config->begin;
    m_config.reset();
    if (!synchronized) {
        // A late response must never be consumed by the next monitor request.
        handleConnectionLoss(tr("配置通信中断"));
        return;
    }
    if (started) setConnectionStatus(m_beforeConfig);
    refreshMaintenanceTarget();
    m_pollTimer.start();
    emit configurationFinished();
}

void ModbusMaintenanceClient::cancelConfig()
{
    disconnect(m_configDestroyed);
    auto exchange=std::exchange(m_config,{});
    if (exchange) exchange->failed();
}

void ModbusMaintenanceClient::startConnection()
{
    if (m_connectionState != ConnectionState::Idle)
        return;
    const auto target = requestedAddress();
    if (!m_session.tryAcquire(target, m_port)) {
        setConnectionStatus(tr("维护口忙"), tr("维护口忙，未连接。请稍后重试。"));
        return;
    }
    // Reconnects keep their original target until the user disconnects.
    emit resetDetectorCache();
    m_sessionAddress = target;
    emit sessionStarted(m_sessionAddress.toString());
    m_hadConnection = false;
    // One budget per click, including retry waits and the first valid read.
    m_startupDeadline.start(StartupWindowMs);
    m_restartProbeRejected = false;
    m_factoryProbeRejected = false;
    m_factoryCapable = false;
    m_retryIndex = 0;
    emit activeChanged(true);
    connectSocket();
}

void ModbusMaintenanceClient::connectSocket()
{
    m_probeSupported = !m_restartProbeRejected;
    m_factoryProbeSupported = !m_factoryProbeRejected;
    m_connectionState = ConnectionState::Connecting;
    refreshMaintenanceTarget();
    setConnectionStatus(m_hadConnection ? tr("重连中") : tr("连接中"),
                        m_hadConnection ? tr("正在重连，数据失效")
                                        : tr("等待板卡上线（最多 %1 秒）").arg(StartupWindowMs / 1000));
    emit uptimeChanged(QStringLiteral("–"));
    m_deadline.start(ConnectTimeoutMs);
    m_socket.connectToHost(m_sessionAddress, m_port);
}

void ModbusMaintenanceClient::handleConnectionLoss(const QString &reason)
{
    if (m_pending == Read::Restart) {
        stopConnection(tr("重启未确认，请重连"), tr("重启结果未确认，请重新连接检查设备状态"));
        return;
    }
    if (m_pending == Read::FactoryRestore) {
        stopConnection(tr("恢复未确认，请重连"), tr("恢复出厂固件结果未确认，请重新连接检查设备状态"));
        return;
    }
    if (m_startupDeadline.isActive())
        m_startupFailure = reason;

    const int delayMs = m_hadConnection ? RetryDelayMs[m_retryIndex] : StartupRetryMs;
    if (m_hadConnection && m_retryIndex < static_cast<int>(RetryDelayMs.size()) - 1)
        ++m_retryIndex;
    m_connectionState = ConnectionState::RetryWait;
    resetSocket();
    emit uptimeChanged(QStringLiteral("–"));
    const auto cause = reason.section(QChar(0xff1a), 0, 0);
    const auto retry = m_hadConnection ? tr("%1 秒后重连") : tr("%1 秒后重试");
    setConnectionStatus(tr("%1，%2").arg(cause, retry.arg(delayMs / 1000)),
                        m_hadConnection ? tr("%1，数据失效").arg(reason) : reason);
    m_retryTimer.start(delayMs);
}

ModbusReadTags::Block ModbusMaintenanceClient::readBlock(Read read) const
{
    return read == Read::Detectors ? DetectorBlock : read == Read::Versions ? Tags::Versions
         : m_uptimeOnly ? Tags::LegacyUptime : Tags::Board;
}

void ModbusMaintenanceClient::sendRead(Read read)
{
    if ((m_config && !m_config->begin) || m_connectionState != ConnectionState::Connected || m_pending != Read::None || m_socket.state() != QAbstractSocket::ConnectedState)
        return;

    QByteArray request;
    if (read == Read::Uptime || read == Read::Detectors || read == Read::Versions) {
        const auto adu = Tags::request(readBlock(read), UnitId);
        request = QByteArray(adu.data(), static_cast<int>(adu.size()));
    }
    if (read == Read::Capability)
        request = QByteArray::fromHex("000000000006010303100001");
    else if (read == Read::FactoryCapability)
        request = QByteArray::fromHex("000000000006010303110001");
    else if (read == Read::Restart) {
        if (!restartTargetMatches()) {
            refreshMaintenanceTarget();
            return;
        }
        if (!m_capable || !m_restartRequestId)
            return;
        request = QByteArray::fromHex("000000000006010603100001");
        m_capable = false;
        emit restartAvailable(false);
    } else if (read == Read::FactoryRestore) {
        if (!restartTargetMatches()) {
            refreshMaintenanceTarget();
            return;
        }
        if (!m_factoryCapable || !m_factoryRestoreRequestId)
            return;
        request = QByteArray::fromHex("000000000006010603110001");
        m_factoryCapable = false;
        emit factoryRestoreAvailable(false);
    }
    if (request.isEmpty())
        return;
    nextTransaction();
    request[0] = static_cast<char>(m_transaction >> 8);
    request[1] = static_cast<char>(m_transaction);
    m_response.clear();
    m_pending = read;
    m_deadline.start(ReadTimeoutMs);
    if (m_socket.write(request) != request.size())
        handleConnectionLoss(tr("请求发送失败"));
}

void ModbusMaintenanceClient::receiveRead()
{
    if (m_connectionState != ConnectionState::Connected)
        return;
    if (m_pending == Read::None) {
        stopConnection(tr("响应异常"), tr("收到非预期响应，数据失效"));
        return;
    }

    if (m_pending == Read::Capability || m_pending == Read::Restart ||
        m_pending == Read::FactoryCapability || m_pending == Read::FactoryRestore) {
        receiveRestartOperation();
        return;
    }
    m_response += m_socket.read(MaxResponseSize + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const bool detector = m_pending == Read::Detectors;
    const bool versions = m_pending == Read::Versions;
    const auto block = readBlock(m_pending);
    const int dataBytes = block.payloadBytes();
    const int normalLength = 3 + dataBytes;
    const quint16 length = word(m_response, 4);
    if (word(m_response, 0) != m_transaction || word(m_response, 2) != 0 ||
        octet(m_response, 6) != UnitId || (length != normalLength && length != 3) ||
        m_response.size() > 6 + length) {
        stopConnection(tr("响应不匹配"), tr("Modbus 响应不匹配，数据失效"));
        return;
    }
    if (m_response.size() < 6 + length)
        return;

    if (versions) {
        m_pending = Read::None;
        m_deadline.stop();
        if (length == 3 && octet(m_response, 7) == 0x83 && octet(m_response, 8) == 2) {
            emit applicationVersionChanged(tr("固件未提供版本"));
            emit bootVersionChanged(tr("未报告"));
            return;
        }
        if (length != normalLength || octet(m_response, 7) != 3 || octet(m_response, 8) != dataBytes) {
            stopConnection(tr("版本响应异常"), tr("版本响应格式错误，数据失效"));
            return;
        }
        if (word(m_response, Tags::VersionFormat.responseIndex(block)) != 1) {
            emit applicationVersionChanged(tr("版本格式不支持"));
            emit bootVersionChanged(tr("未报告"));
            return;
        }
        emit applicationVersionChanged(formatApplicationVersion(word(m_response, Tags::ApplicationVersion.responseIndex(block))));
        if (word(m_response, Tags::VersionFlags.responseIndex(block)) & 1)
            emit bootVersionChanged(QStringLiteral("%1.%2.%3").arg(word(m_response, Tags::BootMajor.responseIndex(block)))
                                   .arg(word(m_response, Tags::BootMinor.responseIndex(block))).arg(word(m_response, Tags::BootPatch.responseIndex(block))));
        else
            emit bootVersionChanged(tr("未报告"));
        return;
    }

    if (length == 3 && octet(m_response, 7) == 0x83) {
        const quint8 code = octet(m_response, 8);
        if (detector) {
            m_telemetryUnsupported = code == 0x02;
            m_detectorNext = false;
            emit detectorsUnavailable(m_telemetryUnsupported ? tr("当前固件未提供探测器数据")
                                                       : tr("探测器读取失败（0x%1）").arg(code, 2, 16, QLatin1Char('0')));
            m_pending = Read::None;
            m_deadline.stop();
        } else if (!m_uptimeOnly && code == 2) {
            m_uptimeOnly = true;
            m_pending = Read::None;
            m_deadline.stop();
            clearBoardStatus();
            sendRead(Read::Uptime);
        } else {
            stopConnection(tr("Modbus 异常 0x%1").arg(code, 2, 16, QLatin1Char('0')));
        }
        return;
    }
    if (length != normalLength || octet(m_response, 7) != 3 || octet(m_response, 8) != dataBytes) {
        stopConnection(tr("数据格式错误"), tr("Modbus 数据格式错误，数据失效"));
        return;
    }

    if (detector) {
        m_detectorNext = false;
        const auto snapshot = DetectorTelemetry::decode(m_response.mid(Tags::ResponsePayloadIndex), QDateTime::currentDateTimeUtc());
        if (snapshot) {
            emit detectorsUpdated(*snapshot);
        } else {
            emit detectorsUnavailable(tr("探测器数据格式不匹配"), false);
        }
    } else {
        m_detectorNext = true;
        m_retryIndex = 0;
        const quint32 seconds = dword(m_response, Tags::UptimeSeconds.responseIndex(block));
        if (m_uptimeOnly) {
            emit boardStatusChanged(tr("旧版固件不支持"));
            emit boardFaultsChanged(tr("旧版固件不支持"));
        } else {
            const quint16 status = word(m_response, Tags::BoardStatus.responseIndex(block));
            const quint16 faults = word(m_response, Tags::BoardFaults.responseIndex(block));
            const auto indicator = [](quint16 flags, quint16 mask) {
                if (!(flags & SnapshotValid)) return Indicator::Unknown;
                return flags & mask ? Indicator::Alert : Indicator::Normal;
            };
            emit boardStatusChanged(status & SnapshotValid
                ? summary(status, {tr("一级报警"), tr("二级报警"), tr("阀门开启")}, tr("未报告报警或开阀"))
                : tr("未知（尚无快照）"), indicator(status, 0x07));
            emit boardFaultsChanged(faults & SnapshotValid
                ? summary(faults, {tr("总线开路"), tr("BMS 通信故障"), tr("压力故障"), tr("动作故障"),
                                  tr("反馈故障")}, tr("未报告故障"))
                : tr("未知（尚无快照）"), indicator(faults, 0x1f));
        }
        m_startupDeadline.stop();
        m_sessionReady = true;
        emit configurationReady(restartTargetMatches());
        emit uptimeChanged(QString::number(seconds));
        setConnectionStatus(tr("在线"));
    }
    m_pending = Read::None;
    m_deadline.stop();
    if (!detector && !m_versionRead) {
        m_versionRead = true;
        sendRead(Read::Versions);
        return;
    }
    if (m_config) return; // Hand the idle stream to the queued configuration request.
    if (m_restartRequestId && m_capable) {
        sendRead(Read::Restart);
        return;
    }
    if (m_factoryRestoreRequestId && m_factoryCapable) {
        sendRead(Read::FactoryRestore);
        return;
    }
    if (m_probeSupported) {
        m_probeSupported = false;
        sendRead(Read::Capability);
        return;
    }
    if (m_factoryProbeSupported) {
        m_factoryProbeSupported = false;
        sendRead(Read::FactoryCapability);
        return;
    }
}

void ModbusMaintenanceClient::resetSocket()
{
    m_sessionReady = false;
    emit configurationReady(false);
    cancelConfig();
    finishRestart();
    finishFactoryRestore();
    m_pending = Read::None;
    m_pollTimer.stop();
    m_deadline.stop();
    m_response.clear();
    clearBoardStatus();
    m_versionRead = false;
    emit applicationVersionChanged(QStringLiteral("–"));
    emit bootVersionChanged(QStringLiteral("–"));
    emit detectorsUnavailable(tr("连接已断开"),true);
    m_socket.abort();
}

void ModbusMaintenanceClient::setConnectionStatus(const QString &status, const QString &detail)
{
    m_status = status;
    emit statusChanged(status, detail);
}

void ModbusMaintenanceClient::stopConnection(const QString &status, const QString &detail)
{
    m_connectionState = ConnectionState::Idle;
    m_startupDeadline.stop();
    m_retryTimer.stop();
    emit activeChanged(false);
    resetSocket();
    m_session.release();
    emit uptimeChanged(QStringLiteral("–"));
    setConnectionStatus(status, detail);
    refreshMaintenanceTarget();
}

QHostAddress ModbusMaintenanceClient::requestedAddress() const
{
    return m_fixedAddress.isNull() ? WidetempMaintenance::savedAddress() : m_fixedAddress;
}

bool ModbusMaintenanceClient::restartTargetMatches() const
{
    return !m_sessionAddress.isNull() && m_sessionAddress==requestedAddress();
}

void ModbusMaintenanceClient::refreshMaintenanceTarget()
{
    const auto target=requestedAddress();
    const bool active=m_connectionState!=ConnectionState::Idle;
    if (!active && !m_sessionAddress.isNull() && m_sessionAddress!=target) {
        emit resetDetectorCache();
        m_sessionAddress.clear();
    }
    const bool matches=active && m_sessionAddress==target;
    emit configurationEndpoint(QStringLiteral("%1:%2").arg((active ? m_sessionAddress : target).toString()).arg(m_port));
    emit configurationReady(matches && m_sessionReady);
    if (active && !matches) {
        emit targetChanged(tr("%1（当前会话）。请断开后连接 %2，才能重启。")
                                   .arg(m_sessionAddress.toString(),target.toString()));
        emit restartAvailable(false);
        emit factoryRestoreAvailable(false);
        if (m_restartRequestId && m_pending!=Read::Restart) {
            const auto queued=m_restartRequestId;
            m_restartRequestId=0;
            emit restartFinished(queued);
        }
        if (m_factoryRestoreRequestId && m_pending!=Read::FactoryRestore) {
            const auto queued=m_factoryRestoreRequestId;
            m_factoryRestoreRequestId=0;
            emit factoryRestoreFinished(queued);
        }
    } else {
        emit targetChanged(active ? target.toString() : QStringLiteral("–"));
        emit restartAvailable(matches && !m_config && m_capable &&
                                             m_connectionState==ConnectionState::Connected &&
                                             m_factoryRestoreRequestId == 0 &&
                                             m_pending != Read::FactoryRestore);
        emit factoryRestoreAvailable(
            matches && !m_config && m_factoryCapable && m_connectionState==ConnectionState::Connected &&
            m_restartRequestId == 0 && m_pending != Read::Restart);
    }
}

void ModbusMaintenanceClient::clearBoardStatus()
{
    emit boardStatusChanged(QStringLiteral("–"));
    emit boardFaultsChanged(QStringLiteral("–"));
}

void ModbusMaintenanceClient::receiveRestartOperation()
{
    m_response += m_socket.read(MaxResponseSize + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const quint16 length = word(m_response, 4);
    const bool restart = m_pending == Read::Restart;
    const bool factoryRestore = m_pending == Read::FactoryRestore;
    const bool capability = m_pending == Read::Capability;
    const bool factoryCapability = m_pending == Read::FactoryCapability;
    const bool writeCommand = restart || factoryRestore;
    const quint8 function = writeCommand ? 6 : 3;
    if (word(m_response, 0) != m_transaction || word(m_response, 2) != 0 ||
        octet(m_response, 6) != UnitId || (length != 3 && length != (writeCommand ? 6 : 5)) ||
        m_response.size() > 6 + length) {
        stopConnection(tr("响应不匹配"), tr("Modbus 响应不匹配，数据失效"));
        return;
    }
    if (m_response.size() < 6 + length)
        return;

    if (length == 3 && octet(m_response, 7) == (function | 0x80)) {
        m_pending = Read::None;
        m_deadline.stop();
        if (restart) {
            finishRestart();
            refreshMaintenanceTarget();
            const auto code = octet(m_response, 8);
            setConnectionStatus(code == 6
                ? tr("设备忙，重启未受理")
                : code == 4 ? tr("设备故障，重启未受理")
                            : tr("重启被拒绝（%1）").arg(code));
            sendRead(Read::Capability);
        } else if (factoryRestore) {
            finishFactoryRestore();
            refreshMaintenanceTarget();
            const auto code = octet(m_response, 8);
            setConnectionStatus(code == 6
                ? tr("设备忙，恢复未受理")
                : tr("恢复被拒绝（%1）").arg(code));
            sendRead(Read::FactoryCapability);
        } else if (capability) {
            m_restartProbeRejected = true;
            if (m_config)
                return;
            if (m_factoryProbeSupported) {
                m_factoryProbeSupported = false;
                sendRead(Read::FactoryCapability);
            }
        } else if (factoryCapability) {
            m_factoryProbeRejected = true;
            m_factoryCapable = false;
            refreshMaintenanceTarget();
        }
        return;
    }
    if (restart && length == 6 && octet(m_response, 7) == 6 &&
        word(m_response, 8) == 0x0310 && word(m_response, 10) == 1) {
        stopConnection(tr("重启已受理，请重连"), tr("设备已接受重启请求，请重新连接确认"));
        return;
    }
    if (factoryRestore && length == 6 && octet(m_response, 7) == 6 &&
        word(m_response, 8) == 0x0311 && word(m_response, 10) == 1) {
        stopConnection(tr("恢复已受理，请重连"), tr("设备已接受恢复出厂固件请求，重启后由 Bootloader 恢复出厂固件；请重新连接确认"));
        return;
    }
    if (capability && length == 5 && octet(m_response, 7) == 3 &&
        octet(m_response, 8) == 2) {
        m_pending = Read::None;
        m_deadline.stop();
        const auto availability = word(m_response, 9);
        m_capable = availability == 1;
        m_restartProbeRejected = availability > 1;
        if (!m_capable)
            finishRestart();
        refreshMaintenanceTarget();
        if (m_config)
            return;
        if (m_restartRequestId && m_capable)
            sendRead(Read::Restart);
        else if (m_factoryProbeSupported) {
            m_factoryProbeSupported = false;
            sendRead(Read::FactoryCapability);
        }
        return;
    }
    if (factoryCapability && length == 5 && octet(m_response, 7) == 3 &&
        octet(m_response, 8) == 2) {
        m_pending = Read::None;
        m_deadline.stop();
        const auto availability = word(m_response, 9);
        m_factoryCapable = availability == 1;
        m_factoryProbeRejected = availability > 1;
        if (!m_factoryCapable)
            finishFactoryRestore();
        refreshMaintenanceTarget();
        if (m_config)
            return;
        if (m_factoryRestoreRequestId && m_factoryCapable)
            sendRead(Read::FactoryRestore);
        else if (m_restartRequestId && m_capable)
            sendRead(Read::Restart);
        return;
    }
    stopConnection(tr("数据格式错误"), tr("Modbus 数据格式错误，数据失效"));
}

void ModbusMaintenanceClient::finishRestart()
{
    m_capable = false;
    emit restartAvailable(false);
    if (m_restartRequestId)
        emit restartFinished(m_restartRequestId);
    m_restartRequestId = 0;
}

void ModbusMaintenanceClient::finishFactoryRestore()
{
    m_factoryCapable = false;
    emit factoryRestoreAvailable(false);
    if (m_factoryRestoreRequestId)
        emit factoryRestoreFinished(m_factoryRestoreRequestId);
    m_factoryRestoreRequestId = 0;
}
