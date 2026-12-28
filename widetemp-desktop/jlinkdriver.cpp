// SPDX-License-Identifier: GPL-3.0-or-later
#include "jlinkdriver.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLibrary>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>
#include <cstddef>
#include <cstring>

namespace {

constexpr int kJLinkHostIfUsb = 1;
constexpr int kJLinkTifSwd = 1;
constexpr int kMinVtrefMv = 1800;
constexpr quint32 kReadChunkBytes = 16u * 1024u;

struct JLinkEmuConnectInfo {
    quint32 serialNumber;
    quint32 connection;
    quint32 usbAddr;
    quint8 ipAddr[16];
    qint32 time;
    quint64 timeUs;
    quint32 hwVersion;
    quint8 macAddr[6];
    char product[32];
    char nickName[32];
    char fwString[112];
    char isDhcpAssignedIp;
    char isDhcpAssignedIpIsValid;
    char numIpConnectionsIsValid;
    quint8 padding[34];
};
static_assert(sizeof(JLinkEmuConnectInfo) == 264, "JLinkEmuConnectInfo ABI mismatch");
static_assert(offsetof(JLinkEmuConnectInfo, product) == 50, "JLinkEmuConnectInfo::product offset mismatch");
static_assert(offsetof(JLinkEmuConnectInfo, nickName) == 82, "JLinkEmuConnectInfo::nickName offset mismatch");
static_assert(offsetof(JLinkEmuConnectInfo, fwString) == 114, "JLinkEmuConnectInfo::fwString offset mismatch");

struct JLinkHwStatus {
    quint16 vTarget;
    quint8 tck;
    quint8 tdi;
    quint8 tdo;
    quint8 tms;
    quint8 tres;
    quint8 trst;
};
static_assert(sizeof(JLinkHwStatus) == 8, "JLinkHwStatus ABI mismatch");

using JLinkLogHandlerFn = void (*)(const char *);
using JLinkFlashProgressFn = void (*)(const char *, const char *, int);

QMutex gCallbackMutex;
std::function<void(const QString &, const QString &)> gActiveLogFn;
std::function<void(int, const QString &)> gActiveProgressFn;

void jlinkLogTrampoline(const char *msg)
{
    if (!msg || !*msg)
        return;
    std::function<void(const QString &, const QString &)> cb;
    {
        QMutexLocker lock(&gCallbackMutex);
        cb = gActiveLogFn;
    }
    if (!cb)
        return;
    const QString text = QString::fromUtf8(msg).trimmed();
    if (!text.isEmpty())
        cb(QStringLiteral("SWD"), text);
}

void jlinkWarnTrampoline(const char *msg)
{
    if (!msg || !*msg)
        return;
    std::function<void(const QString &, const QString &)> cb;
    {
        QMutexLocker lock(&gCallbackMutex);
        cb = gActiveLogFn;
    }
    if (!cb)
        return;
    const QString text = QString::fromUtf8(msg).trimmed();
    if (!text.isEmpty())
        cb(QStringLiteral("WARN"), text);
}

void jlinkErrTrampoline(const char *msg)
{
    if (!msg || !*msg)
        return;
    std::function<void(const QString &, const QString &)> cb;
    {
        QMutexLocker lock(&gCallbackMutex);
        cb = gActiveLogFn;
    }
    if (!cb)
        return;
    const QString text = QString::fromUtf8(msg).trimmed();
    if (!text.isEmpty())
        cb(QStringLiteral("ERR"), text);
}

void jlinkProgressTrampoline(const char *action, const char *progString, int pct)
{
    std::function<void(int, const QString &)> cb;
    {
        QMutexLocker lock(&gCallbackMutex);
        cb = gActiveProgressFn;
    }
    if (!cb)
        return;
    QString detail;
    if (action && *action)
        detail = QString::fromUtf8(action).trimmed();
    if (progString && *progString) {
        const QString s = QString::fromUtf8(progString).trimmed();
        detail = detail.isEmpty() ? s : (detail + QStringLiteral(" · ") + s);
    }
    cb(qBound(0, pct, 100), detail);
}

QString formatDllVersion(quint32 v)
{
    const quint32 major = v / 10000u;
    const quint32 minor = (v / 100u) % 100u;
    const quint32 rev = v % 100u;
    QString out = QStringLiteral("V%1.%2").arg(major).arg(minor, 2, 10, QLatin1Char('0'));
    if (rev > 0 && rev <= 26)
        out.append(QChar('a' + static_cast<int>(rev - 1)));
    else if (rev > 26)
        out.append(QStringLiteral(".%1").arg(rev));
    return out;
}

class RealJLinkDriver final : public JLinkDriver {
public:
    RealJLinkDriver() = default;
    ~RealJLinkDriver() override
    {
        disconnectTarget();
        clearCallbacks();
        if (m_lib.isLoaded())
            m_lib.unload();
    }

    void setLogCallback(LogFn cb) override { m_log = std::move(cb); }

    QString discoverDefaultDllPath() const override
    {
        const QStringList all = discoverAvailableDllPaths();
        return all.isEmpty() ? QString() : all.first();
    }

    QStringList discoverAvailableDllPaths() const override
    {
#ifdef Q_OS_WIN
        QStringList out;
        const auto addUnique = [&out](const QString &raw) {
            if (raw.isEmpty() || !QFileInfo::exists(raw))
                return;
            const QString canon = QFileInfo(raw).canonicalFilePath();
            const QString norm = QDir::toNativeSeparators(canon.isEmpty() ? QFileInfo(raw).absoluteFilePath() : canon);
            for (const QString &existing : out) {
                if (existing.compare(norm, Qt::CaseInsensitive) == 0)
                    return;
            }
            out.append(norm);
        };

        addUnique(discoverJLinkDllInAppDir(QCoreApplication::applicationDirPath()));

        const QString envDll = qEnvironmentVariable("WIDETEMP_JLINK_DLL").trimmed();
        if (!envDll.isEmpty())
            addUnique(envDll);

        const QString envTool = qEnvironmentVariable("WIDETEMP_JLINK").trimmed();
        if (!envTool.isEmpty())
            addUnique(QFileInfo(envTool).dir().filePath(QStringLiteral("JLink_x64.dll")));

        QStringList seggerRoots;
        for (const QString &root : {
                 qEnvironmentVariable("ProgramFiles"),
                 qEnvironmentVariable("ProgramFiles(x86)"),
             }) {
            if (!root.isEmpty())
                seggerRoots.append(root + QStringLiteral("/SEGGER"));
        }
        for (const QString &p : discoverAllJLinkDllsInSeggerRoots(seggerRoots))
            addUnique(p);
        return out;
#else
        return {};
#endif
    }

    bool loadLibrary(const QString &customPath,
                     QString *resolvedPath,
                     QString *dllVersion,
                     bool *isCustom,
                     QString *error) override
    {
        const QString trimmedCustom = customPath.trimmed();
        const bool custom = !trimmedCustom.isEmpty();
        const QString targetPath = custom ? trimmedCustom : discoverDefaultDllPath();
        if (isCustom)
            *isCustom = custom;
        if (resolvedPath)
            *resolvedPath = targetPath;

        if (targetPath.isEmpty() || !QFileInfo::exists(targetPath)) {
            disconnectTarget();
            if (m_lib.isLoaded())
                m_lib.unload();
            m_loadedPath.clear();
            m_version.clear();
            resetSymbols();
            if (dllVersion)
                dllVersion->clear();
            if (error) {
                *error = custom
                    ? QObject::tr("指定的 J-Link 动态库不存在：%1").arg(targetPath)
                    : QObject::tr("未找到 JLink_x64.dll。请安装 SEGGER J-Link 驱动，或点击“配置路径…”手动指定。");
            }
            return false;
        }

        const QString normTarget = QDir::cleanPath(QFileInfo(targetPath).absoluteFilePath());
        if (m_lib.isLoaded() && m_loadedPath == normTarget && m_symbolsReady) {
            if (dllVersion)
                *dllVersion = m_version;
            return true;
        }

        disconnectTarget();
        if (m_lib.isLoaded())
            m_lib.unload();
        resetSymbols();

        m_lib.setFileName(targetPath);
        if (!m_lib.load()) {
            m_loadedPath.clear();
            m_version.clear();
            if (error) {
                *error = QObject::tr("无法加载 %1：%2").arg(targetPath, m_lib.errorString());
            }
            return false;
        }

        if (!resolveAll(error)) {
            m_lib.unload();
            resetSymbols();
            m_loadedPath.clear();
            m_version.clear();
            return false;
        }

        m_loadedPath = normTarget;
        m_version = formatDllVersion(m_getDllVersion());
        if (dllVersion)
            *dllVersion = m_version;
        emitLog(QStringLiteral("DLL"),
                QStringLiteral("已加载 %1（%2）").arg(QDir::toNativeSeparators(targetPath), m_version));
        return true;
    }

    bool enumerateProbes(QVector<JLinkProbeInfo> *probes, QString *error) override
    {
        if (probes)
            probes->clear();
        if (!m_symbolsReady) {
            if (error)
                *error = QObject::tr("J-Link 动态库尚未加载。");
            return false;
        }
        JLinkEmuConnectInfo buf[16]{};
        const int count = m_emuGetList(kJLinkHostIfUsb, buf, 16);
        if (count < 0) {
            if (error)
                *error = QObject::tr("枚举 J-Link USB 探头失败（错误码 %1）。").arg(count);
            return false;
        }
        const int safeCount = qMin(count, 16);
        if (probes) {
            for (int i = 0; i < safeCount; ++i) {
                JLinkProbeInfo info;
                info.serialNumber = buf[i].serialNumber;
                info.product = QString::fromLatin1(buf[i].product,
                                                   static_cast<qsizetype>(qstrnlen(buf[i].product, sizeof(buf[i].product)))).trimmed();
                if (info.product.isEmpty())
                    info.product = QStringLiteral("J-Link");
                info.nickname = QString::fromLatin1(buf[i].nickName,
                                                    static_cast<qsizetype>(qstrnlen(buf[i].nickName, sizeof(buf[i].nickName)))).trimmed();
                info.connection = QStringLiteral("USB");
                probes->append(info);
            }
        }
        emitLog(QStringLiteral("DLL"), QStringLiteral("JLINK_EMU_GetList() -> %1 probe(s)").arg(safeCount));
        return true;
    }

    bool connectTarget(quint32 serialNumber,
                       int speedKhz,
                       JLinkTargetInfo *info,
                       QString *error) override
    {
        if (!m_symbolsReady) {
            if (error)
                *error = QObject::tr("J-Link 动态库尚未加载。");
            return false;
        }
        disconnectTarget();
        installLogCallbacks();

        if (serialNumber != 0) {
            const int rc = m_selectByUsbSn(serialNumber);
            emitLog(QStringLiteral("DLL"),
                    QStringLiteral("JLINK_EMU_SelectByUSBSN(%1) -> %2").arg(serialNumber).arg(rc));
            if (rc < 0) {
                clearCallbacks();
                if (error)
                    *error = QObject::tr("选择 J-Link 探头 S/N %1 失败（错误码 %2）。")
                                 .arg(serialNumber).arg(rc);
                return false;
            }
        }

        // SEGGER requires SuppressGUI to be issued BEFORE JLINK_Open/OpenEx.
        char errBuf[256]{};
        const int suppressRc = execCmd("SuppressGUI = 1", errBuf, sizeof(errBuf));
        emitLog(QStringLiteral("DLL"),
                QStringLiteral("JLINK_ExecCommand(\"SuppressGUI = 1\") -> %1").arg(suppressRc));
        if (suppressRc < 0 || errBuf[0] != '\0') {
            emitLog(QStringLiteral("WARN"),
                    QStringLiteral("打开前设置 SuppressGUI 返回警告：%1").arg(QString::fromUtf8(errBuf).trimmed()));
        }

        const char *openErr = m_openEx(jlinkLogTrampoline, jlinkErrTrampoline);
        if (openErr && *openErr) {
            const QString msg = QString::fromUtf8(openErr).trimmed();
            emitLog(QStringLiteral("ERR"), QStringLiteral("JLINK_OpenEx() failed: %1").arg(msg));
            clearCallbacks();
            if (error)
                *error = QObject::tr("打开 J-Link 失败：%1").arg(msg);
            return false;
        }
        if (m_setWarnOutHandler)
            m_setWarnOutHandler(jlinkWarnTrampoline);
        if (m_setErrorOutHandler)
            m_setErrorOutHandler(jlinkErrTrampoline);

        errBuf[0] = '\0';
        const int disableInfoRc = execCmd("DisableInfoWinFlashDL", errBuf, sizeof(errBuf));
        if (disableInfoRc < 0 || errBuf[0] != '\0') {
            emitLog(QStringLiteral("WARN"),
                    QStringLiteral("设置 DisableInfoWinFlashDL 返回警告：%1").arg(QString::fromUtf8(errBuf).trimmed()));
        }

        errBuf[0] = '\0';
        const int devRc = execCmd("Device = STM32F407ZE", errBuf, sizeof(errBuf));
        emitLog(QStringLiteral("DLL"), QStringLiteral("JLINK_ExecCommand(\"Device = STM32F407ZE\") -> %1").arg(devRc));
        if (devRc < 0) {
            disconnectTarget();
            if (error)
                *error = QObject::tr("设置芯片型号 STM32F407ZE 失败：%1")
                             .arg(QString::fromUtf8(errBuf).trimmed());
            return false;
        }

        const int tifRc = m_tifSelect(kJLinkTifSwd);
        emitLog(QStringLiteral("SWD"), QStringLiteral("JLINK_TIF_Select(SWD=1) -> %1").arg(tifRc));
        if (tifRc < 0) {
            disconnectTarget();
            if (error)
                *error = QObject::tr("选择 SWD 接口失败（错误码 %1）。").arg(tifRc);
            return false;
        }

        const int clampedSpeed = speedKhz > 0 ? speedKhz : 4000;
        m_setSpeed(static_cast<quint32>(clampedSpeed));
        emitLog(QStringLiteral("SWD"), QStringLiteral("JLINK_SetSpeed(%1 kHz)").arg(clampedSpeed));

        const int connRc = m_connect();
        if (connRc < 0) {
            JLinkHwStatus hw{};
            const int hwRc = m_getHwStatus(&hw);
            disconnectTarget();
            if (hwRc == 0 && hw.vTarget < kMinVtrefMv) {
                if (error) {
                    *error = QObject::tr("目标板未供电或电压过低（VTref = %1 V）。请给 STM32F407ZE 上电后重试。")
                                 .arg(QString::number(hw.vTarget / 1000.0, 'f', 2));
                }
            } else if (error) {
                *error = QObject::tr("连接 STM32F407ZE 目标失败（错误码 %1），请检查 SWD 接线与供电。").arg(connRc);
            }
            return false;
        }

        JLinkHwStatus hw{};
        if (m_getHwStatus(&hw) == 0 && hw.vTarget < kMinVtrefMv) {
            const double volts = hw.vTarget / 1000.0;
            disconnectTarget();
            if (error) {
                *error = QObject::tr("目标板未供电或电压过低（VTref = %1 V）。请给 STM32F407ZE 上电后重试。")
                             .arg(QString::number(volts, 'f', 2));
            }
            return false;
        }

        m_connected = true;
        m_serialNumber = serialNumber;
        m_speedKhz = clampedSpeed;
        if (info) {
            fillTargetInfo(info);
            emitLog(QStringLiteral("OK"),
                    QStringLiteral("已连接目标 STM32F407ZE（DPID %1，VTref %2 V，SWD %3 kHz）")
                        .arg(FirmwareImage::formatHexAddress(info->dpid),
                             QString::number(info->vtrefMv / 1000.0, 'f', 2))
                        .arg(clampedSpeed));
        }
        return true;
    }

    void disconnectTarget() override
    {
        if (m_symbolsReady && m_isOpen && m_isOpen()) {
            clearCallbacks();
            if (m_setFlashProgProgressCallback)
                m_setFlashProgProgressCallback(nullptr);
            m_close();
            emitLog(QStringLiteral("DLL"), QStringLiteral("JLINK_Close() -> session closed"));
        } else {
            clearCallbacks();
        }
        m_connected = false;
    }

    bool isConnected() const override
    {
        if (!m_connected || !m_symbolsReady)
            return false;
        if (m_isOpen && !m_isOpen())
            return false;
        if (m_isConnected && !m_isConnected())
            return false;
        return true;
    }

    bool resetAndGo(JLinkTargetInfo *info, QString *error) override
    {
        if (!isConnected()) {
            if (error)
                *error = QObject::tr("尚未连接目标芯片。");
            return false;
        }
        const int rstRc = m_reset();
        if (rstRc < 0) {
            if (error)
                *error = QObject::tr("JLINK_Reset() 失败（错误码 %1）。").arg(rstRc);
            return false;
        }
        m_go();
        emitLog(QStringLiteral("DLL"), QStringLiteral("JLINK_Reset() -> 0; JLINK_Go() -> running"));
        if (info)
            fillTargetInfo(info);
        return true;
    }

    bool resetTarget(JLinkTargetInfo *info, QString *error) override
    {
        if (!isConnected()) {
            if (error)
                *error = QObject::tr("尚未连接目标芯片。");
            return false;
        }
        const int rstRc = m_reset();
        if (rstRc < 0) {
            if (error)
                *error = QObject::tr("JLINK_Reset() 失败（错误码 %1）。").arg(rstRc);
            return false;
        }
        emitLog(QStringLiteral("DLL"), QStringLiteral("JLINK_Reset() -> 0 (halted)"));
        if (info)
            fillTargetInfo(info);
        return true;
    }

    bool goTarget(JLinkTargetInfo *info, QString *error) override
    {
        if (!isConnected()) {
            if (error)
                *error = QObject::tr("尚未连接目标芯片。");
            return false;
        }
        m_go();
        emitLog(QStringLiteral("DLL"), QStringLiteral("JLINK_Go() -> running"));
        if (info)
            fillTargetInfo(info);
        return true;
    }

    bool haltCore(JLinkTargetInfo *info, QString *error) override
    {
        if (!isConnected()) {
            if (error)
                *error = QObject::tr("尚未连接目标芯片。");
            return false;
        }
        const char rc = m_halt();
        emitLog(QStringLiteral("DLL"), QStringLiteral("JLINK_Halt() -> %1").arg(static_cast<int>(rc)));
        if (rc != 0) {
            if (error)
                *error = QObject::tr("暂停内核失败（错误码 %1）。").arg(static_cast<int>(rc));
            return false;
        }
        if (info)
            fillTargetInfo(info);
        return true;
    }

    bool eraseChip(const std::atomic_bool &cancel,
                   bool *targetModified,
                   QString *error) override
    {
        if (targetModified)
            *targetModified = false;
        if (!isConnected()) {
            if (error)
                *error = QObject::tr("尚未连接目标芯片。");
            return false;
        }
        if (cancel.load()) {
            if (error)
                *error = QStringLiteral("__CANCELLED__");
            return false;
        }
        const char hrc = m_halt();
        emitLog(QStringLiteral("DLL"), QStringLiteral("JLINK_Halt() -> %1").arg(static_cast<int>(hrc)));
        if (hrc != 0) {
            if (error)
                *error = QObject::tr("整片擦除前暂停内核失败（错误码 %1）。").arg(static_cast<int>(hrc));
            return false;
        }
        if (cancel.load()) {
            if (error)
                *error = QStringLiteral("__CANCELLED__");
            return false;
        }
        emitLog(QStringLiteral("DLL"), QStringLiteral("JLINK_EraseChip() -> erasing all 512 KiB internal Flash"));
        if (targetModified)
            *targetModified = true;
        const int rc = m_eraseChip();
        if (rc < 0) {
            if (error)
                *error = QObject::tr("整片擦除失败（错误码 %1），目标片内 Flash 可能已被部分修改。").arg(rc);
            return false;
        }
        emitLog(QStringLiteral("OK"), QStringLiteral("JLINK_EraseChip() -> 0 (OK)"));
        return true;
    }

    bool eraseRange(quint32 base,
                    quint32 length,
                    const std::atomic_bool &cancel,
                    bool *targetModified,
                    QString *error) override
    {
        if (targetModified)
            *targetModified = false;
        if (!isConnected()) {
            if (error)
                *error = QObject::tr("尚未连接目标芯片。");
            return false;
        }
        if (cancel.load()) {
            if (error)
                *error = QStringLiteral("__CANCELLED__");
            return false;
        }
        const char hrc = m_halt();
        emitLog(QStringLiteral("DLL"), QStringLiteral("JLINK_Halt() -> %1").arg(static_cast<int>(hrc)));
        if (hrc != 0) {
            if (error)
                *error = QObject::tr("擦除前暂停内核失败（错误码 %1）。").arg(static_cast<int>(hrc));
            return false;
        }

        QString cmdErr;
        if (!execCheckedCmd("EnableFlashDL", &cmdErr)) {
            if (error)
                *error = QObject::tr("启用 Flash 下载模式失败（EnableFlashDL）：%1").arg(cmdErr);
            return false;
        }
        if (!execCheckedCmd("SetDisableSkipBlankDataOnProg = 1", &cmdErr)) {
            if (error)
                *error = QObject::tr("禁用跳过空白数据设置失败（SetDisableSkipBlankDataOnProg = 1）：%1").arg(cmdErr);
            return false;
        }
        struct RestoreBlankSkip {
            RealJLinkDriver *self;
            ~RestoreBlankSkip()
            {
                if (!self->isConnected())
                    return;
                char buf[128]{};
                self->execCmd("SetDisableSkipBlankDataOnProg = 0", buf, sizeof(buf));
            }
        } guard{this};

        if (cancel.load()) {
            if (error)
                *error = QStringLiteral("__CANCELLED__");
            return false;
        }

        emitLog(QStringLiteral("SWD"),
                QStringLiteral("Erase range %1 (%2)")
                    .arg(FirmwareImage::formatHexAddress(base),
                         FirmwareImage::formatByteSize(length)));

        QByteArray ff(static_cast<qsizetype>(length), '\xFF');
        m_beginDownload(0);
        if (targetModified)
            *targetModified = true;
        const int wrc = m_writeMem(base, length, ff.constData());
        if (wrc != static_cast<int>(length)) {
            emitLog(QStringLiteral("ERR"),
                    QStringLiteral("擦除写入字节数不匹配：请求 %1 B，实际返回 %2").arg(length).arg(wrc));
            disconnectTarget();
            if (error) {
                *error = QObject::tr("擦除区间 %1 写入不完整（请求 %2 B，实际返回 %3），目标片内 Flash 可能已被部分修改。")
                             .arg(FirmwareImage::formatHexAddress(base)).arg(length).arg(wrc);
            }
            return false;
        }
        if (cancel.load()) {
            emitLog(QStringLiteral("WARN"),
                    QStringLiteral("WriteMem 已发送，断开会话；目标片内 Flash 可能已被部分修改。"));
            disconnectTarget();
            if (error)
                *error = QStringLiteral("__CANCELLED__");
            return false;
        }
        const int erc = m_endDownload();
        if (erc < 0) {
            if (error) {
                *error = QObject::tr("擦除区间 %1 提交失败（end=%2），目标片内 Flash 可能已被部分修改。")
                             .arg(FirmwareImage::formatHexAddress(base)).arg(erc);
            }
            return false;
        }
        emitLog(QStringLiteral("OK"),
                QStringLiteral("区间擦除完成：%1 (%2 KiB)")
                    .arg(FirmwareImage::formatHexAddress(base)).arg(length / 1024u));
        return true;
    }

    bool programMemory(quint32 base,
                       const QByteArray &data,
                       const std::atomic_bool &cancel,
                       ProgressFn progress,
                       bool *targetModified,
                       QString *error) override
    {
        if (targetModified)
            *targetModified = false;
        if (!isConnected()) {
            if (error)
                *error = QObject::tr("尚未连接目标芯片。");
            return false;
        }
        if (data.isEmpty()) {
            if (error)
                *error = QObject::tr("待烧录镜像为空。");
            return false;
        }
        if (cancel.load()) {
            if (error)
                *error = QStringLiteral("__CANCELLED__");
            return false;
        }

        const char hrc = m_halt();
        emitLog(QStringLiteral("DLL"), QStringLiteral("JLINK_Halt() -> %1").arg(static_cast<int>(hrc)));
        if (hrc != 0) {
            if (error)
                *error = QObject::tr("烧录前暂停内核失败（错误码 %1）。").arg(static_cast<int>(hrc));
            return false;
        }

        QString cmdErr;
        if (!execCheckedCmd("EnableFlashDL", &cmdErr)) {
            if (error)
                *error = QObject::tr("启用 Flash 下载模式失败（EnableFlashDL）：%1").arg(cmdErr);
            return false;
        }
        if (!execCheckedCmd("SetDisableSkipBlankDataOnProg = 0", &cmdErr)) {
            if (error)
                *error = QObject::tr("恢复空白跳过设置失败（SetDisableSkipBlankDataOnProg = 0）：%1").arg(cmdErr);
            return false;
        }

        if (cancel.load()) {
            if (error)
                *error = QStringLiteral("__CANCELLED__");
            return false;
        }

        {
            QMutexLocker lock(&gCallbackMutex);
            gActiveProgressFn = std::move(progress);
        }
        if (m_setFlashProgProgressCallback)
            m_setFlashProgProgressCallback(jlinkProgressTrampoline);
        struct ClearProgress {
            RealJLinkDriver *self;
            ~ClearProgress()
            {
                if (self->m_setFlashProgProgressCallback)
                    self->m_setFlashProgProgressCallback(nullptr);
                QMutexLocker lock(&gCallbackMutex);
                gActiveProgressFn = nullptr;
            }
        } guard{this};

        emitLog(QStringLiteral("DLL"),
                QStringLiteral("JLINK_BeginDownload(0) -> %1 (%2 B)")
                    .arg(FirmwareImage::formatHexAddress(base)).arg(data.size()));
        m_beginDownload(0);
        if (targetModified)
            *targetModified = true;
        const int expected = static_cast<int>(data.size());
        const int wrc = m_writeMem(base, static_cast<quint32>(data.size()), data.constData());
        if (wrc != expected) {
            emitLog(QStringLiteral("ERR"),
                    QStringLiteral("JLINK_WriteMem 短写/失败：请求 %1 B，实际返回 %2").arg(expected).arg(wrc));
            disconnectTarget();
            if (error) {
                *error = QObject::tr("烧录写入不完整（%1，请求 %2 B，实际返回 %3），目标片内 Flash 可能已被部分修改。")
                             .arg(FirmwareImage::formatHexAddress(base)).arg(expected).arg(wrc);
            }
            return false;
        }
        if (cancel.load()) {
            emitLog(QStringLiteral("WARN"),
                    QStringLiteral("WriteMem 已发送，断开会话；目标片内 Flash 可能已被部分修改。"));
            disconnectTarget();
            if (error)
                *error = QStringLiteral("__CANCELLED__");
            return false;
        }
        const int erc = m_endDownload();
        emitLog(QStringLiteral("DLL"),
                QStringLiteral("JLINK_WriteMem=%1, JLINK_EndDownload=%2").arg(wrc).arg(erc));
        if (erc < 0) {
            if (error) {
                *error = QObject::tr("烧录提交失败（%1, end=%2），目标片内 Flash 可能已被部分修改。")
                             .arg(FirmwareImage::formatHexAddress(base)).arg(erc);
            }
            return false;
        }
        return true;
    }

    bool readMemory(quint32 base,
                    quint32 length,
                    QByteArray *out,
                    const std::atomic_bool &cancel,
                    std::function<void(int percent)> progress,
                    QString *error) override
    {
        if (!isConnected()) {
            if (error)
                *error = QObject::tr("尚未连接目标芯片。");
            return false;
        }
        if (!out)
            return false;

        // Ensure Flash reads bypass stale host cache.
        if (m_enableFlashCache)
            m_enableFlashCache(0);

        out->resize(static_cast<qsizetype>(length));
        quint32 offset = 0;
        while (offset < length) {
            if (cancel.load()) {
                out->clear();
                if (error)
                    *error = QStringLiteral("__CANCELLED__");
                return false;
            }
            const quint32 chunk = qMin(kReadChunkBytes, length - offset);
            const int rc = m_readMem(base + offset, chunk, out->data() + offset);
            if (rc != 0) {
                out->clear();
                if (error) {
                    *error = QObject::tr("读取 Flash 地址 %1 失败（状态码 %2）。")
                                 .arg(FirmwareImage::formatHexAddress(base + offset)).arg(rc);
                }
                return false;
            }
            offset += chunk;
            if (progress && length > 0)
                progress(static_cast<int>((quint64(offset) * 100u) / length));
        }
        return true;
    }

    void refreshTargetState(JLinkTargetInfo *info) override
    {
        if (info)
            fillTargetInfo(info);
    }

private:
    QLibrary m_lib;
    QString m_loadedPath;
    QString m_version;
    LogFn m_log;
    bool m_symbolsReady = false;
    bool m_connected = false;
    quint32 m_serialNumber = 0;
    int m_speedKhz = 4000;

    quint32 (*m_getDllVersion)() = nullptr;
    int (*m_emuGetList)(int, JLinkEmuConnectInfo *, int) = nullptr;
    int (*m_selectByUsbSn)(quint32) = nullptr;
    const char *(*m_openEx)(JLinkLogHandlerFn, JLinkLogHandlerFn) = nullptr;
    void (*m_close)() = nullptr;
    char (*m_isOpen)() = nullptr;
    int (*m_execCommand)(const char *, char *, int) = nullptr;
    int (*m_tifSelect)(int) = nullptr;
    void (*m_setSpeed)(quint32) = nullptr;
    int (*m_connect)() = nullptr;
    char (*m_isConnected)() = nullptr;
    int (*m_getHwStatus)(JLinkHwStatus *) = nullptr;
    quint32 (*m_getId)() = nullptr;
    void (*m_getFirmwareString)(char *, int) = nullptr;
    char (*m_isHalted)() = nullptr;
    char (*m_halt)() = nullptr;
    int (*m_reset)() = nullptr;
    void (*m_go)() = nullptr;
    int (*m_readMem)(quint32, quint32, void *) = nullptr;
    void (*m_beginDownload)(quint32) = nullptr;
    int (*m_writeMem)(quint32, quint32, const void *) = nullptr;
    int (*m_endDownload)() = nullptr;
    int (*m_eraseChip)() = nullptr;

    // Optional symbols
    void (*m_enableFlashCache)(char) = nullptr;
    void (*m_setFlashProgProgressCallback)(JLinkFlashProgressFn) = nullptr;
    void (*m_setWarnOutHandler)(JLinkLogHandlerFn) = nullptr;
    void (*m_setErrorOutHandler)(JLinkLogHandlerFn) = nullptr;

    template <class Fn>
    bool bindRequired(Fn &fn, const char *symbol, QString *error)
    {
        fn = reinterpret_cast<Fn>(m_lib.resolve(symbol));
        if (!fn) {
            if (error)
                *error = QObject::tr("J-Link 动态库缺少必要导出符号：%1").arg(QLatin1String(symbol));
            return false;
        }
        return true;
    }

    template <class Fn>
    void bindOptional(Fn &fn, const char *symbol)
    {
        fn = reinterpret_cast<Fn>(m_lib.resolve(symbol));
    }

    void resetSymbols()
    {
        m_symbolsReady = false;
        m_getDllVersion = nullptr;
        m_emuGetList = nullptr;
        m_selectByUsbSn = nullptr;
        m_openEx = nullptr;
        m_close = nullptr;
        m_isOpen = nullptr;
        m_execCommand = nullptr;
        m_tifSelect = nullptr;
        m_setSpeed = nullptr;
        m_connect = nullptr;
        m_isConnected = nullptr;
        m_getHwStatus = nullptr;
        m_getId = nullptr;
        m_getFirmwareString = nullptr;
        m_isHalted = nullptr;
        m_halt = nullptr;
        m_reset = nullptr;
        m_go = nullptr;
        m_readMem = nullptr;
        m_beginDownload = nullptr;
        m_writeMem = nullptr;
        m_endDownload = nullptr;
        m_eraseChip = nullptr;
        m_enableFlashCache = nullptr;
        m_setFlashProgProgressCallback = nullptr;
        m_setWarnOutHandler = nullptr;
        m_setErrorOutHandler = nullptr;
    }

    bool resolveAll(QString *error)
    {
        const bool ok =
            bindRequired(m_getDllVersion, "JLINK_GetDLLVersion", error)
            && bindRequired(m_emuGetList, "JLINK_EMU_GetList", error)
            && bindRequired(m_selectByUsbSn, "JLINK_EMU_SelectByUSBSN", error)
            && bindRequired(m_openEx, "JLINK_OpenEx", error)
            && bindRequired(m_close, "JLINK_Close", error)
            && bindRequired(m_isOpen, "JLINK_IsOpen", error)
            && bindRequired(m_execCommand, "JLINK_ExecCommand", error)
            && bindRequired(m_tifSelect, "JLINK_TIF_Select", error)
            && bindRequired(m_setSpeed, "JLINK_SetSpeed", error)
            && bindRequired(m_connect, "JLINK_Connect", error)
            && bindRequired(m_isConnected, "JLINK_IsConnected", error)
            && bindRequired(m_getHwStatus, "JLINK_GetHWStatus", error)
            && bindRequired(m_getId, "JLINK_GetId", error)
            && bindRequired(m_getFirmwareString, "JLINK_GetFirmwareString", error)
            && bindRequired(m_isHalted, "JLINK_IsHalted", error)
            && bindRequired(m_halt, "JLINK_Halt", error)
            && bindRequired(m_reset, "JLINK_Reset", error)
            && bindRequired(m_go, "JLINK_Go", error)
            && bindRequired(m_readMem, "JLINK_ReadMem", error)
            && bindRequired(m_beginDownload, "JLINK_BeginDownload", error)
            && bindRequired(m_writeMem, "JLINK_WriteMem", error)
            && bindRequired(m_endDownload, "JLINK_EndDownload", error)
            && bindRequired(m_eraseChip, "JLINK_EraseChip", error);
        if (!ok)
            return false;

        bindOptional(m_enableFlashCache, "JLINK_EnableFlashCache");
        bindOptional(m_setFlashProgProgressCallback, "JLINK_SetFlashProgProgressCallback");
        bindOptional(m_setWarnOutHandler, "JLINK_SetWarnOutHandler");
        bindOptional(m_setErrorOutHandler, "JLINK_SetErrorOutHandler");
        m_symbolsReady = true;
        return true;
    }

    int execCmd(const char *cmd, char *errBuf, int errBufSize)
    {
        if (errBuf && errBufSize > 0)
            errBuf[0] = '\0';
        return m_execCommand ? m_execCommand(cmd, errBuf, errBufSize) : -1;
    }

    bool execCheckedCmd(const char *cmd, QString *errOut)
    {
        char errBuf[256]{};
        const int rc = execCmd(cmd, errBuf, sizeof(errBuf));
        const QString msg = QString::fromUtf8(errBuf).trimmed();
        emitLog(rc < 0 || !msg.isEmpty() ? QStringLiteral("WARN") : QStringLiteral("DLL"),
                QStringLiteral("JLINK_ExecCommand(\"%1\") -> %2%3")
                    .arg(QLatin1String(cmd))
                    .arg(rc)
                    .arg(msg.isEmpty() ? QString() : (QStringLiteral(" · ") + msg)));
        if (rc < 0 || !msg.isEmpty()) {
            if (errOut) {
                *errOut = msg.isEmpty()
                    ? QObject::tr("错误码 %1").arg(rc)
                    : QObject::tr("错误码 %1：%2").arg(rc).arg(msg);
            }
            return false;
        }
        return true;
    }

    void fillTargetInfo(JLinkTargetInfo *info)
    {
        info->dllPath = QDir::toNativeSeparators(m_loadedPath);
        info->dllVersion = m_version;
        info->dllLoaded = true;
        info->serialNumber = m_serialNumber;
        info->speedKhz = m_speedKhz;
        info->connected = isConnected();
        if (info->connected) {
            JLinkHwStatus hw{};
            if (m_getHwStatus(&hw) == 0)
                info->vtrefMv = hw.vTarget;
            info->dpid = m_getId();
            char fw[256]{};
            m_getFirmwareString(fw, sizeof(fw));
            info->firmwareString = QString::fromUtf8(fw).trimmed();
            info->halted = (m_isHalted() != 0);
        } else {
            info->serialNumber = 0;
            info->vtrefMv = 0;
            info->dpid = 0;
            info->firmwareString.clear();
            info->halted = false;
        }
    }

    void emitLog(const QString &lvl, const QString &msg)
    {
        if (m_log)
            m_log(lvl, msg);
    }

    void installLogCallbacks()
    {
        QMutexLocker lock(&gCallbackMutex);
        gActiveLogFn = m_log;
    }

    void clearCallbacks()
    {
        QMutexLocker lock(&gCallbackMutex);
        gActiveLogFn = nullptr;
        gActiveProgressFn = nullptr;
    }
};

bool isRangeAllFF(const QByteArray &data)
{
    const auto *p = reinterpret_cast<const uchar *>(data.constData());
    for (qsizetype i = 0; i < data.size(); ++i) {
        if (p[i] != 0xFFu)
            return false;
    }
    return true;
}

QString formatStats(quint64 bytes, qint64 elapsedMs)
{
    const double sec = qMax(0.01, elapsedMs / 1000.0);
    const double kibPerSec = (bytes / 1024.0) / sec;
    return QStringLiteral("%1 KiB/s · %2 s")
        .arg(QString::number(kibPerSec, 'f', 1),
             QString::number(elapsedMs / 1000.0, 'f', 2));
}

} // namespace

QString jlinkFlashRegionKey(JLinkFlashRegion region)
{
    switch (region) {
    case JLinkFlashRegion::Bootloader: return QStringLiteral("bl");
    case JLinkFlashRegion::Application: return QStringLiteral("app");
    case JLinkFlashRegion::FullChip: return QStringLiteral("chip");
    }
    return QStringLiteral("app");
}

QString discoverJLinkDllInAppDir(const QString &appDir)
{
    if (appDir.trimmed().isEmpty())
        return {};
    const QDir dir(appDir);
    for (const QString &rel : {
             QStringLiteral("JLink_x64.dll"),
             QStringLiteral("jlink/JLink_x64.dll"),
         }) {
        const QString candidate = dir.filePath(rel);
        if (QFileInfo::exists(candidate)) {
            const QString canon = QFileInfo(candidate).canonicalFilePath();
            return QDir::toNativeSeparators(canon.isEmpty() ? QFileInfo(candidate).absoluteFilePath() : canon);
        }
    }
    return {};
}

QStringList discoverAllJLinkDllsInSeggerRoots(const QStringList &seggerRoots)
{
    struct Candidate {
        bool hasVersion = false;
        int major = 0;
        int minor = 0;
        QString suffix;
        QString dirName;
        int rootIndex = 0;
        QString dllPath;
    };
    static const QRegularExpression re(
        QStringLiteral("^JLink(?:[_-]?V(\\d+)(?:\\.(\\d+))?([a-zA-Z]*))?$"),
        QRegularExpression::CaseInsensitiveOption);

    QVector<Candidate> found;
    for (int rootIdx = 0; rootIdx < seggerRoots.size(); ++rootIdx) {
        const QString &root = seggerRoots[rootIdx];
        if (root.isEmpty())
            continue;
        QDir segger(root);
        if (!segger.exists())
            continue;
        const QStringList dirs = segger.entryList(QStringList{QStringLiteral("JLink*")},
                                                  QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &dirName : dirs) {
            const QString candidate = segger.filePath(dirName + QStringLiteral("/JLink_x64.dll"));
            if (!QFileInfo::exists(candidate))
                continue;
            Candidate c;
            c.dirName = dirName;
            c.rootIndex = rootIdx;
            c.dllPath = QDir::toNativeSeparators(QFileInfo(candidate).canonicalFilePath());
            if (c.dllPath.isEmpty())
                c.dllPath = QDir::toNativeSeparators(QFileInfo(candidate).absoluteFilePath());
            const auto m = re.match(dirName);
            if (m.hasMatch() && !m.captured(1).isEmpty()) {
                c.hasVersion = true;
                if (!m.captured(2).isEmpty()) {
                    c.major = m.captured(1).toInt();
                    c.minor = m.captured(2).toInt();
                } else {
                    const int packed = m.captured(1).toInt();
                    c.major = packed / 100;
                    c.minor = packed % 100;
                }
                c.suffix = m.captured(3).toLower();
            }
            found.append(std::move(c));
        }
    }
    if (found.isEmpty())
        return {};
    std::sort(found.begin(), found.end(), [](const Candidate &a, const Candidate &b) {
        if (a.hasVersion != b.hasVersion) return a.hasVersion;
        if (a.major != b.major) return a.major > b.major;
        if (a.minor != b.minor) return a.minor > b.minor;
        if (a.suffix != b.suffix) return a.suffix > b.suffix;
        if (a.rootIndex != b.rootIndex) return a.rootIndex < b.rootIndex;
        return a.dirName.compare(b.dirName, Qt::CaseInsensitive) > 0;
    });
    QStringList result;
    result.reserve(found.size());
    for (const Candidate &c : found) {
        bool dup = false;
        for (const QString &existing : result) {
            if (existing.compare(c.dllPath, Qt::CaseInsensitive) == 0) {
                dup = true;
                break;
            }
        }
        if (!dup)
            result.append(c.dllPath);
    }
    return result;
}

QString discoverJLinkDllInSeggerRoots(const QStringList &seggerRoots)
{
    const QStringList all = discoverAllJLinkDllsInSeggerRoots(seggerRoots);
    return all.isEmpty() ? QString() : all.first();
}

QString JLinkProbeInfo::displayText() const
{
    QString text = product.isEmpty() ? QStringLiteral("J-Link") : product;
    if (!nickname.isEmpty())
        text += QStringLiteral(" (%1)").arg(nickname);
    text += QStringLiteral(" · S/N %1").arg(serialNumber);
    if (!connection.isEmpty() && connection.compare(QStringLiteral("USB"), Qt::CaseInsensitive) != 0)
        text += QStringLiteral(" · %1").arg(connection);
    return text;
}

std::unique_ptr<JLinkDriver> createRealJLinkDriver()
{
    return std::make_unique<RealJLinkDriver>();
}

class JLinkFlasherService::Worker final : public QObject {
public:
    JLinkFlasherService *owner = nullptr;
    std::unique_ptr<JLinkDriver> driver;
    JLinkTargetInfo target;

    void init()
    {
        driver->setLogCallback([this](const QString &lvl, const QString &msg) {
            emit owner->logEmitted(lvl, msg);
        });
    }

    void teardown()
    {
        if (driver) {
            driver->disconnectTarget();
            driver->setLogCallback({});
        }
        driver.reset();
    }

    void clearTargetConnectionState()
    {
        target.connected = false;
        target.halted = false;
        target.vtrefMv = 0;
        target.dpid = 0;
        target.serialNumber = 0;
        target.firmwareString.clear();
    }

    void syncTargetState()
    {
        driver->refreshTargetState(&target);
        emit owner->targetUpdated(target);
    }

    bool ensureEnv(const QString &customDllPath, QVector<JLinkProbeInfo> *probes, QString *error)
    {
        QString resolved, ver;
        bool isCustom = false;
        target.availableDlls = driver->discoverAvailableDllPaths();
        const bool ok = driver->loadLibrary(customDllPath, &resolved, &ver, &isCustom, error);
        target.dllPath = resolved;
        target.dllVersion = ver;
        target.dllCustom = isCustom;
        target.dllLoaded = ok;
        if (!ok || !driver->isConnected())
            clearTargetConnectionState();
        if (!ok)
            return false;
        return driver->enumerateProbes(probes, error);
    }

    bool ensureConnected(const QString &customDllPath, quint32 serialNumber, int speedKhz, QString *error)
    {
        if (driver->isConnected()
            && (serialNumber == 0 || target.serialNumber == serialNumber)
            && target.speedKhz == speedKhz) {
            return true;
        }
        QVector<JLinkProbeInfo> probes;
        if (!ensureEnv(customDllPath, &probes, error))
            return false;
        if (probes.isEmpty()) {
            *error = QObject::tr("未检测到 J-Link USB 探头，请检查连接线与驱动。");
            return false;
        }
        quint32 sn = serialNumber;
        if (sn == 0) {
            sn = probes.first().serialNumber;
        } else if (std::none_of(probes.cbegin(), probes.cend(),
                                [sn](const JLinkProbeInfo &p) { return p.serialNumber == sn; })) {
            driver->disconnectTarget();
            clearTargetConnectionState();
            emit owner->targetUpdated(target);
            *error = QObject::tr("未找到指定的 J-Link 探头（S/N %1），已拒绝切换到其他探头。")
                         .arg(sn);
            return false;
        }
        JLinkTargetInfo connectedInfo = target;
        const bool ok = driver->connectTarget(sn, speedKhz, &connectedInfo, error);
        target = connectedInfo;
        if (!ok)
            clearTargetConnectionState();
        emit owner->targetUpdated(target);
        return ok;
    }

    void doRefresh(const QString &customDllPath)
    {
        QVector<JLinkProbeInfo> probes;
        QString error;
        const bool ok = ensureEnv(customDllPath, &probes, &error);
        if (!ok && !error.isEmpty())
            emit owner->logEmitted(QStringLiteral("WARN"), error);
        owner->endBusy();
        emit owner->environmentUpdated(target, probes, ok ? QString() : error);
    }

    void doConnect(const QString &customDllPath, quint32 serialNumber, int speedKhz)
    {
        QString error;
        const bool ok = ensureConnected(customDllPath, serialNumber, speedKhz, &error);
        owner->endBusy();
        emit owner->targetUpdated(target);
        emit owner->operationFinished(
            QStringLiteral("connect"), ok, false,
            ok ? QObject::tr("已连接 STM32F407ZE（VTref %1 V，SWD %2 kHz）。")
                     .arg(QString::number(target.vtrefMv / 1000.0, 'f', 2))
                     .arg(target.speedKhz)
               : error,
            ok ? QStringLiteral("ok") : QStringLiteral("err"));
    }

    void doDisconnect()
    {
        driver->disconnectTarget();
        clearTargetConnectionState();
        owner->endBusy();
        emit owner->targetUpdated(target);
    }

    void doResetAndGo()
    {
        QString error;
        const bool ok = driver->resetAndGo(&target, &error);
        owner->endBusy();
        emit owner->targetUpdated(target);
        emit owner->operationFinished(
            QStringLiteral("reset"), ok, false,
            ok ? QObject::tr("芯片已复位并运行。") : error,
            ok ? QStringLiteral("ok") : QStringLiteral("err"));
    }

    void doReset()
    {
        QString error;
        const bool ok = driver->resetTarget(&target, &error);
        owner->endBusy();
        emit owner->targetUpdated(target);
        emit owner->operationFinished(
            QStringLiteral("reset"), ok, false,
            ok ? QObject::tr("芯片已复位。") : error,
            ok ? QStringLiteral("ok") : QStringLiteral("err"));
    }

    void doGo()
    {
        QString error;
        const bool ok = driver->goTarget(&target, &error);
        owner->endBusy();
        emit owner->targetUpdated(target);
        emit owner->operationFinished(
            QStringLiteral("go"), ok, false,
            ok ? QObject::tr("目标已启动运行。") : error,
            ok ? QStringLiteral("ok") : QStringLiteral("err"));
    }

    void doHalt()
    {
        QString error;
        const bool ok = driver->haltCore(&target, &error);
        owner->endBusy();
        emit owner->targetUpdated(target);
        emit owner->operationFinished(
            QStringLiteral("halt"), ok, false,
            ok ? QObject::tr("内核已暂停。") : error,
            ok ? QStringLiteral("ok") : QStringLiteral("err"));
    }

    bool verifyTasks(const QVector<JLinkFlashTask> &tasks,
                     QElapsedTimer &timer,
                     int basePct,
                     int spanPct,
                     QString *summary,
                     bool *cancelled)
    {
        quint64 totalBytes = 0;
        for (const auto &t : tasks)
            totalBytes += static_cast<quint64>(t.data.size());
        quint64 doneBytes = 0;

        for (const auto &task : tasks) {
            const auto spec = FirmwareImage::slotSpec(task.slot);
            emit owner->logEmitted(
                QStringLiteral("SWD"),
                QStringLiteral("校验 %1：%2 (%3)")
                    .arg(spec.label, FirmwareImage::formatHexAddress(task.base),
                         FirmwareImage::formatByteSize(static_cast<quint64>(task.data.size()))));

            QByteArray readback;
            QString error;
            const bool ok = driver->readMemory(
                task.base,
                static_cast<quint32>(task.data.size()),
                &readback,
                owner->m_cancel,
                [this, &timer, totalBytes, doneBytes, basePct, spanPct, &task, &spec](int pct) {
                    const quint64 cur = doneBytes + (static_cast<quint64>(task.data.size()) * pct) / 100u;
                    const int overall = basePct + (totalBytes > 0 ? static_cast<int>((cur * spanPct) / totalBytes) : 0);
                    emit owner->progressChanged(overall,
                                                QObject::tr("回读校验 %1 (%2%)…").arg(spec.label).arg(pct),
                                                formatStats(cur, timer.elapsed()));
                },
                &error);
            if (!ok) {
                if (error == QLatin1String("__CANCELLED__")) {
                    *cancelled = true;
                    return false;
                }
                *summary = error;
                emit owner->slotStatusChanged(task.slot, QStringLiteral("error"));
                JLinkVerifyResult vr;
                vr.ok = false;
                vr.slot = task.slot;
                vr.error = error;
                emit owner->verifyFinished(vr);
                return false;
            }

            const auto *exp = reinterpret_cast<const uchar *>(task.data.constData());
            const auto *act = reinterpret_cast<const uchar *>(readback.constData());
            for (qsizetype i = 0; i < task.data.size(); ++i) {
                if (exp[i] != act[i]) {
                    const quint32 failAddr = task.base + static_cast<quint32>(i);
                    JLinkVerifyResult vr;
                    vr.ok = false;
                    vr.hasMismatch = true;
                    vr.slot = task.slot;
                    vr.mismatchAddr = failAddr;
                    vr.expected = exp[i];
                    vr.actual = act[i];
                    vr.error = QObject::tr("回读校验失败：%1（期望 0x%2，实际 0x%3）。")
                                   .arg(FirmwareImage::formatHexAddress(failAddr),
                                        QStringLiteral("%1").arg(exp[i], 2, 16, QLatin1Char('0')).toUpper(),
                                        QStringLiteral("%1").arg(act[i], 2, 16, QLatin1Char('0')).toUpper());
                    *summary = vr.error;
                    emit owner->logEmitted(QStringLiteral("ERR"), vr.error);
                    emit owner->slotStatusChanged(task.slot, QStringLiteral("error"));
                    emit owner->verifyFinished(vr);
                    return false;
                }
            }
            doneBytes += static_cast<quint64>(task.data.size());
            emit owner->slotStatusChanged(task.slot, QStringLiteral("verified"));
            emit owner->logEmitted(QStringLiteral("OK"),
                                   QObject::tr("%1 校验通过（CRC-32 %2）").arg(spec.label, task.crc32Hex));
        }

        JLinkVerifyResult vr;
        vr.ok = true;
        emit owner->verifyFinished(vr);
        return true;
    }

    void doFlash(const QString &customDllPath,
                 quint32 serialNumber,
                 int speedKhz,
                 const QVector<JLinkFlashTask> &tasks,
                 const JLinkFlashOptions &options)
    {
        QElapsedTimer timer;
        timer.start();
        QString error;
        bool cancelled = false;
        bool targetModified = false;
        const auto finishCancelled = [&](int fromStepIdx) {
            static const char *const kSteps[5] = {"connect", "erase", "program", "verify", "reset"};
            for (int s = fromStepIdx; s < 5; ++s)
                emit owner->stepChanged(QLatin1String(kSteps[s]), QStringLiteral("skipped"));
            emit owner->progressChanged(0, QObject::tr("已取消"), formatStats(0, timer.elapsed()));
            syncTargetState();
            const QString msg = targetModified
                ? QObject::tr("操作已取消。目标片内 Flash 可能已被部分修改，请重新烧录或执行校验。")
                : QObject::tr("操作已取消，目标片内 Flash 未被修改。");
            owner->endBusy();
            emit owner->operationFinished(QStringLiteral("flash"), false, true, msg, QStringLiteral("warn"));
        };

        emit owner->stepChanged(QStringLiteral("connect"), QStringLiteral("active"));
        emit owner->progressChanged(5, QObject::tr("正在连接目标…"), QStringLiteral("0.0 KiB/s · 0.00 s"));
        if (!ensureConnected(customDllPath, serialNumber, speedKhz, &error)) {
            emit owner->stepChanged(QStringLiteral("connect"), QStringLiteral("error"));
            emit owner->progressChanged(0, QObject::tr("连接失败"), formatStats(0, timer.elapsed()));
            owner->endBusy();
            emit owner->operationFinished(QStringLiteral("flash"), false, false, error, QStringLiteral("err"));
            return;
        }
        emit owner->stepChanged(QStringLiteral("connect"), QStringLiteral("done"));
        if (owner->m_cancel.load()) {
            finishCancelled(1);
            return;
        }

        // Step 2: Erase
        const bool doErase = options.chipErase || options.eraseSectors;
        if (doErase) {
            emit owner->stepChanged(QStringLiteral("erase"), QStringLiteral("active"));
            if (options.chipErase) {
                emit owner->progressChanged(15, QObject::tr("整片擦除中（512 KiB）…"), formatStats(0, timer.elapsed()));
                bool stepModified = false;
                const bool erased = driver->eraseChip(owner->m_cancel, &stepModified, &error);
                if (stepModified)
                    targetModified = true;
                if (!erased) {
                    cancelled = (error == QLatin1String("__CANCELLED__"));
                    if (cancelled) {
                        finishCancelled(1);
                        return;
                    }
                    emit owner->stepChanged(QStringLiteral("erase"), QStringLiteral("error"));
                    syncTargetState();
                    owner->endBusy();
                    emit owner->operationFinished(QStringLiteral("flash"), false, false, error, QStringLiteral("err"));
                    return;
                }
                if (owner->m_cancel.load()) {
                    finishCancelled(2);
                    return;
                }
            } else {
                for (int i = 0; i < tasks.size(); ++i) {
                    if (owner->m_cancel.load()) {
                        finishCancelled(1);
                        return;
                    }
                    const auto &t = tasks[i];
                    const auto spec = FirmwareImage::slotSpec(t.slot);
                    emit owner->progressChanged(
                        12 + i * 8,
                        QObject::tr("擦除 %1 扇区 (%2)…").arg(spec.label, spec.sectors),
                        formatStats(0, timer.elapsed()));
                    bool stepModified = false;
                    const bool erased = driver->eraseRange(t.base, t.partitionSize, owner->m_cancel, &stepModified, &error);
                    if (stepModified)
                        targetModified = true;
                    if (!erased) {
                        cancelled = (error == QLatin1String("__CANCELLED__"));
                        if (cancelled) {
                            finishCancelled(1);
                            return;
                        }
                        emit owner->stepChanged(QStringLiteral("erase"), QStringLiteral("error"));
                        syncTargetState();
                        owner->endBusy();
                        emit owner->operationFinished(QStringLiteral("flash"), false, false, error, QStringLiteral("err"));
                        return;
                    }
                    if (owner->m_cancel.load()) {
                        finishCancelled(2);
                        return;
                    }
                }
            }
            emit owner->stepChanged(QStringLiteral("erase"), QStringLiteral("done"));
        } else {
            emit owner->stepChanged(QStringLiteral("erase"), QStringLiteral("skipped"));
            emit owner->logEmitted(QStringLiteral("WARN"), QObject::tr("已跳过擦除步骤"));
        }

        // Step 3: Program
        quint64 totalBytes = 0;
        for (const auto &t : tasks)
            totalBytes += static_cast<quint64>(t.data.size());
        quint64 doneBytes = 0;
        emit owner->stepChanged(QStringLiteral("program"), QStringLiteral("active"));
        for (const auto &t : tasks) {
            if (owner->m_cancel.load()) {
                finishCancelled(2);
                return;
            }
            const auto spec = FirmwareImage::slotSpec(t.slot);
            emit owner->slotStatusChanged(t.slot, QStringLiteral("flashing"));
            emit owner->progressChanged(
                28 + (totalBytes > 0 ? static_cast<int>((doneBytes * 44) / totalBytes) : 0),
                QObject::tr("编程 %1…").arg(spec.label),
                formatStats(doneBytes, timer.elapsed()));

            bool stepModified = false;
            const bool ok = driver->programMemory(
                t.base, t.data, owner->m_cancel,
                [this, &timer, totalBytes, doneBytes, &t, &spec](int pct, const QString &detail) {
                    const quint64 cur = doneBytes + (static_cast<quint64>(t.data.size()) * pct) / 100u;
                    const int overall = 28 + (totalBytes > 0 ? static_cast<int>((cur * 44) / totalBytes) : 0);
                    const QString phase = detail.isEmpty()
                        ? QObject::tr("编程 %1 (%2%)…").arg(spec.label).arg(pct)
                        : QObject::tr("编程 %1：%2").arg(spec.label, detail);
                    emit owner->progressChanged(overall, phase, formatStats(cur, timer.elapsed()));
                },
                &stepModified,
                &error);
            if (stepModified)
                targetModified = true;
            if (!ok) {
                cancelled = (error == QLatin1String("__CANCELLED__"));
                emit owner->slotStatusChanged(t.slot, QStringLiteral("error"));
                if (cancelled) {
                    finishCancelled(2);
                    return;
                }
                emit owner->stepChanged(QStringLiteral("program"), QStringLiteral("error"));
                syncTargetState();
                owner->endBusy();
                emit owner->operationFinished(QStringLiteral("flash"), false, false, error, QStringLiteral("err"));
                return;
            }
            doneBytes += static_cast<quint64>(t.data.size());
            emit owner->slotStatusChanged(t.slot, QStringLiteral("ready"));
            emit owner->logEmitted(QStringLiteral("OK"),
                                   QObject::tr("%1 编程完成（%2，CRC-32 %3）")
                                       .arg(spec.label,
                                            FirmwareImage::formatByteSize(static_cast<quint64>(t.data.size())),
                                            t.crc32Hex));
            if (owner->m_cancel.load()) {
                emit owner->stepChanged(QStringLiteral("program"), QStringLiteral("done"));
                finishCancelled(3);
                return;
            }
        }
        emit owner->stepChanged(QStringLiteral("program"), QStringLiteral("done"));

        // Step 4: Verify
        if (options.verifyAfterProgram) {
            emit owner->stepChanged(QStringLiteral("verify"), QStringLiteral("active"));
            if (!verifyTasks(tasks, timer, 72, 20, &error, &cancelled)) {
                if (cancelled) {
                    finishCancelled(3);
                    return;
                }
                emit owner->stepChanged(QStringLiteral("verify"), QStringLiteral("error"));
                emit owner->stepChanged(QStringLiteral("reset"), QStringLiteral("skipped"));
                emit owner->progressChanged(100, QObject::tr("校验失败"),
                                            formatStats(totalBytes, timer.elapsed()));
                syncTargetState();
                owner->endBusy();
                emit owner->operationFinished(QStringLiteral("flash"), false, false, error, QStringLiteral("err"));
                return;
            }
            emit owner->stepChanged(QStringLiteral("verify"), QStringLiteral("done"));
        } else {
            emit owner->stepChanged(QStringLiteral("verify"), QStringLiteral("skipped"));
            emit owner->logEmitted(QStringLiteral("WARN"), QObject::tr("已跳过回读校验步骤"));
        }

        if (owner->m_cancel.load()) {
            finishCancelled(4);
            return;
        }

        // Step 5: Reset & Go
        if (options.resetAndGo) {
            emit owner->stepChanged(QStringLiteral("reset"), QStringLiteral("active"));
            emit owner->progressChanged(96, QObject::tr("复位并运行目标…"), formatStats(totalBytes, timer.elapsed()));
            if (!driver->resetAndGo(&target, &error)) {
                emit owner->stepChanged(QStringLiteral("reset"), QStringLiteral("error"));
                syncTargetState();
                owner->endBusy();
                emit owner->operationFinished(QStringLiteral("flash"), false, false, error, QStringLiteral("err"));
                return;
            }
            emit owner->targetUpdated(target);
            emit owner->stepChanged(QStringLiteral("reset"), QStringLiteral("done"));
        } else {
            syncTargetState();
            emit owner->stepChanged(QStringLiteral("reset"), QStringLiteral("skipped"));
        }

        QStringList names;
        for (const auto &t : tasks)
            names.append(FirmwareImage::slotSpec(t.slot).label);
        const QString stats = formatStats(totalBytes, timer.elapsed());
        emit owner->progressChanged(100, QObject::tr("烧录完成"), stats);
        QString summary = QObject::tr("烧录完成：%1，共 %2，耗时 %3 s")
                              .arg(names.join(QStringLiteral(" + ")),
                                   FirmwareImage::formatByteSize(totalBytes),
                                   QString::number(timer.elapsed() / 1000.0, 'f', 2));
        if (options.verifyAfterProgram)
            summary += QObject::tr("，回读校验一致");
        if (options.resetAndGo)
            summary += QObject::tr("，芯片已复位运行");
        summary += QObject::tr("。");
        owner->endBusy();
        emit owner->operationFinished(QStringLiteral("flash"), true, false, summary, QStringLiteral("ok"));
    }

    void doVerify(const QString &customDllPath,
                  quint32 serialNumber,
                  int speedKhz,
                  const QVector<JLinkFlashTask> &tasks)
    {
        QElapsedTimer timer;
        timer.start();
        QString error;
        bool cancelled = false;
        emit owner->stepChanged(QStringLiteral("connect"), QStringLiteral("active"));
        if (!ensureConnected(customDllPath, serialNumber, speedKhz, &error)) {
            emit owner->stepChanged(QStringLiteral("connect"), QStringLiteral("error"));
            owner->endBusy();
            emit owner->operationFinished(QStringLiteral("verify"), false, false, error, QStringLiteral("err"));
            return;
        }
        emit owner->stepChanged(QStringLiteral("connect"), QStringLiteral("done"));
        emit owner->stepChanged(QStringLiteral("erase"), QStringLiteral("skipped"));
        emit owner->stepChanged(QStringLiteral("program"), QStringLiteral("skipped"));
        emit owner->stepChanged(QStringLiteral("verify"), QStringLiteral("active"));
        emit owner->stepChanged(QStringLiteral("reset"), QStringLiteral("skipped"));
        if (!verifyTasks(tasks, timer, 10, 88, &error, &cancelled)) {
            emit owner->stepChanged(QStringLiteral("verify"), cancelled ? QStringLiteral("skipped") : QStringLiteral("error"));
            emit owner->progressChanged(100, cancelled ? QObject::tr("已取消") : QObject::tr("校验失败"),
                                        formatStats(0, timer.elapsed()));
            syncTargetState();
            owner->endBusy();
            emit owner->operationFinished(
                QStringLiteral("verify"), false, cancelled,
                cancelled ? QObject::tr("操作已取消。") : error,
                cancelled ? QStringLiteral("warn") : QStringLiteral("err"));
            return;
        }
        QStringList names;
        quint64 totalBytes = 0;
        for (const auto &t : tasks) {
            names.append(FirmwareImage::slotSpec(t.slot).label);
            totalBytes += static_cast<quint64>(t.data.size());
        }
        emit owner->stepChanged(QStringLiteral("verify"), QStringLiteral("done"));
        emit owner->progressChanged(100, QObject::tr("校验一致"), formatStats(totalBytes, timer.elapsed()));
        syncTargetState();
        owner->endBusy();
        emit owner->operationFinished(
            QStringLiteral("verify"), true, false,
            QObject::tr("校验通过：%1 与片内 Flash 完全一致。").arg(names.join(QStringLiteral(" + "))),
            QStringLiteral("ok"));
    }

    void doBlankCheck(const QString &customDllPath,
                      quint32 serialNumber,
                      int speedKhz,
                      const QVector<FirmwareImage::Slot> &slotsToCheck)
    {
        QElapsedTimer timer;
        timer.start();
        QString error;
        if (!ensureConnected(customDllPath, serialNumber, speedKhz, &error)) {
            owner->endBusy();
            emit owner->operationFinished(QStringLiteral("blank"), false, false, error, QStringLiteral("err"));
            return;
        }
        QStringList reports;
        bool allBlank = true;
        quint64 totalBytes = 0;
        for (int i = 0; i < slotsToCheck.size(); ++i) {
            const auto spec = FirmwareImage::slotSpec(slotsToCheck[i]);
            QByteArray data;
            const bool ok = driver->readMemory(
                spec.base, spec.partitionSize, &data, owner->m_cancel,
                [this, &spec, i, &slotsToCheck, &timer](int pct) {
                    const int overall = (i * 100 + pct) / qMax(1, static_cast<int>(slotsToCheck.size()));
                    emit owner->progressChanged(overall,
                                                QObject::tr("查空 %1 (%2%)…").arg(spec.label).arg(pct),
                                                formatStats(0, timer.elapsed()));
                },
                &error);
            if (!ok) {
                const bool cancelled = (error == QLatin1String("__CANCELLED__"));
                syncTargetState();
                owner->endBusy();
                emit owner->operationFinished(
                    QStringLiteral("blank"), false, cancelled,
                    cancelled ? QObject::tr("操作已取消。") : error,
                    cancelled ? QStringLiteral("warn") : QStringLiteral("err"));
                return;
            }
            const bool blank = isRangeAllFF(data);
            allBlank &= blank;
            totalBytes += spec.partitionSize;
            emit owner->logEmitted(
                blank ? QStringLiteral("OK") : QStringLiteral("WARN"),
                QStringLiteral("查空 %1 (%2, %3 KiB): %4")
                    .arg(spec.label, FirmwareImage::formatHexAddress(spec.base))
                    .arg(spec.partitionSize / 1024u)
                    .arg(blank ? QObject::tr("BLANK（全 0xFF）") : QObject::tr("NOT BLANK")));
            reports.append(QObject::tr("%1：%2").arg(spec.label, blank ? QObject::tr("已擦空") : QObject::tr("非空")));
        }
        emit owner->progressChanged(100, allBlank ? QObject::tr("目标为空") : QObject::tr("存在数据"),
                                    formatStats(totalBytes, timer.elapsed()));
        syncTargetState();
        owner->endBusy();
        emit owner->operationFinished(
            QStringLiteral("blank"), true, false,
            QObject::tr("查空结果：%1").arg(reports.join(QStringLiteral(" · "))),
            allBlank ? QStringLiteral("ok") : QStringLiteral("info"));
    }

    void doErase(const QString &customDllPath,
                 quint32 serialNumber,
                 int speedKhz,
                 JLinkFlashRegion region)
    {
        QElapsedTimer timer;
        timer.start();
        QString error;
        if (!ensureConnected(customDllPath, serialNumber, speedKhz, &error)) {
            owner->endBusy();
            emit owner->operationFinished(QStringLiteral("erase"), false, false, error, QStringLiteral("err"));
            return;
        }
        if (owner->m_cancel.load()) {
            syncTargetState();
            owner->endBusy();
            emit owner->operationFinished(
                QStringLiteral("erase"), false, true,
                QObject::tr("操作已取消，目标片内 Flash 未被修改。"),
                QStringLiteral("warn"));
            return;
        }
        emit owner->progressChanged(35, QObject::tr("正在擦除片内 Flash…"), formatStats(0, timer.elapsed()));
        bool ok = false;
        bool targetModified = false;
        QString summary;
        if (region == JLinkFlashRegion::FullChip) {
            ok = driver->eraseChip(owner->m_cancel, &targetModified, &error);
            if (ok) {
                emit owner->slotStatusChanged(FirmwareImage::Slot::Bootloader, QStringLiteral("reset"));
                emit owner->slotStatusChanged(FirmwareImage::Slot::Application, QStringLiteral("reset"));
                summary = QObject::tr("整片擦除完成：S0–S7 共 512 KiB 已恢复为 0xFF。");
            }
        } else {
            const auto slot = region == JLinkFlashRegion::Bootloader
                ? FirmwareImage::Slot::Bootloader
                : FirmwareImage::Slot::Application;
            const auto spec = FirmwareImage::slotSpec(slot);
            ok = driver->eraseRange(spec.base, spec.partitionSize, owner->m_cancel, &targetModified, &error);
            if (ok) {
                emit owner->slotStatusChanged(slot, QStringLiteral("reset"));
                summary = QObject::tr("擦除完成：%1 %2 已恢复为 0xFF。").arg(spec.label, spec.sectors);
            }
        }
        const bool cancelled = (!ok && error == QLatin1String("__CANCELLED__")) || (ok && owner->m_cancel.load());
        if (cancelled) {
            summary = targetModified
                ? QObject::tr("操作已取消。目标片内 Flash 可能已被部分修改，请检查或重新烧录目标分区。")
                : QObject::tr("操作已取消，目标片内 Flash 未被修改。");
            ok = false;
        }
        emit owner->progressChanged(ok ? 100 : 0, ok ? QObject::tr("擦除完成") : (cancelled ? QObject::tr("已取消") : QObject::tr("擦除失败")),
                                    formatStats(0, timer.elapsed()));
        syncTargetState();
        owner->endBusy();
        emit owner->operationFinished(
            QStringLiteral("erase"), ok, cancelled,
            ok ? summary : (cancelled ? summary : error),
            ok ? QStringLiteral("ok") : (cancelled ? QStringLiteral("warn") : QStringLiteral("err")));
    }

    void doReadback(const QString &customDllPath,
                    quint32 serialNumber,
                    int speedKhz,
                    JLinkFlashRegion region)
    {
        QElapsedTimer timer;
        timer.start();
        QString error;
        if (!ensureConnected(customDllPath, serialNumber, speedKhz, &error)) {
            owner->endBusy();
            emit owner->operationFinished(QStringLiteral("readback"), false, false, error, QStringLiteral("err"));
            return;
        }
        quint32 base = FirmwareImage::FlashBase;
        quint32 length = FirmwareImage::FlashTotalSize;
        QString label = QObject::tr("整片 Flash");
        if (region == JLinkFlashRegion::Bootloader) {
            base = FirmwareImage::BootBase;
            length = FirmwareImage::BootPartitionSize;
            label = QObject::tr("Bootloader");
        } else if (region == JLinkFlashRegion::Application) {
            base = FirmwareImage::AppBase;
            length = FirmwareImage::AppPartitionSize;
            label = QObject::tr("应用固件");
        }
        QByteArray data;
        const bool ok = driver->readMemory(
            base, length, &data, owner->m_cancel,
            [this, &label, length, &timer](int pct) {
                const quint64 cur = (static_cast<quint64>(length) * pct) / 100u;
                emit owner->progressChanged(pct, QObject::tr("回读 %1 (%2%)…").arg(label).arg(pct),
                                            formatStats(cur, timer.elapsed()));
            },
            &error);
        if (!ok) {
            const bool cancelled = (error == QLatin1String("__CANCELLED__"));
            syncTargetState();
            owner->endBusy();
            emit owner->operationFinished(
                QStringLiteral("readback"), false, cancelled,
                cancelled ? QObject::tr("操作已取消。") : error,
                cancelled ? QStringLiteral("warn") : QStringLiteral("err"));
            return;
        }
        if (owner->m_cancel.load()) {
            syncTargetState();
            owner->endBusy();
            emit owner->operationFinished(
                QStringLiteral("readback"), false, true,
                QObject::tr("操作已取消。"),
                QStringLiteral("warn"));
            return;
        }
        const QString crc = FirmwareImage::formatCrc32(FirmwareImage::ieeeCrc32(data));
        emit owner->logEmitted(
            QStringLiteral("OK"),
            QStringLiteral("回读 %1 完成（%2，CRC-32 %3）")
                .arg(label, FirmwareImage::formatHexAddress(base), crc));
        emit owner->readbackReady(jlinkFlashRegionKey(region), label, base, data, crc);
        emit owner->progressChanged(100, QObject::tr("回读完成"), formatStats(length, timer.elapsed()));
        syncTargetState();
        owner->endBusy();
        emit owner->operationFinished(
            QStringLiteral("readback"), true, false,
            QObject::tr("回读完成：%1，CRC-32 %2。").arg(label, crc),
            QStringLiteral("ok"));
    }
};

JLinkFlasherService::JLinkFlasherService(QObject *parent, std::unique_ptr<JLinkDriver> driver)
    : QObject(parent), m_worker(new Worker)
{
    qRegisterMetaType<JLinkFlashRegion>();
    qRegisterMetaType<JLinkProbeInfo>();
    qRegisterMetaType<QVector<JLinkProbeInfo>>();
    qRegisterMetaType<JLinkTargetInfo>();
    qRegisterMetaType<JLinkVerifyResult>();
    qRegisterMetaType<JLinkFlashOptions>();
    qRegisterMetaType<JLinkFlashTask>();
    qRegisterMetaType<QVector<JLinkFlashTask>>();
    qRegisterMetaType<FirmwareImage::Slot>();

    m_worker->owner = this;
    m_worker->driver = driver ? std::move(driver) : createRealJLinkDriver();
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, [w = m_worker] {
        w->teardown();
        delete w;
    });
    m_thread.start();
    QMetaObject::invokeMethod(m_worker, [w = m_worker] { w->init(); }, Qt::QueuedConnection);
}

JLinkFlasherService::~JLinkFlasherService()
{
    m_cancel.store(true);
    m_thread.quit();
    m_thread.wait();
}

void JLinkFlasherService::cancelOperation()
{
    m_cancel.store(true);
}

void JLinkFlasherService::beginBusy(Operation op)
{
    m_cancel.store(false);
    m_activeOp.store(static_cast<int>(op));
    m_busy.store(true);
    emit busyChanged(true);
}

void JLinkFlasherService::endBusy()
{
    m_activeOp.store(static_cast<int>(Operation::None));
    m_busy.store(false);
    emit busyChanged(false);
}

void JLinkFlasherService::refreshEnvironment(const QString &customDllPath)
{
    if (m_busy.load())
        return;
    beginBusy(Operation::Refresh);
    QMetaObject::invokeMethod(m_worker, [w = m_worker, customDllPath] {
        w->doRefresh(customDllPath);
    }, Qt::QueuedConnection);
}

void JLinkFlasherService::connectTarget(const QString &customDllPath, quint32 serialNumber, int speedKhz)
{
    if (m_busy.load())
        return;
    beginBusy(Operation::Connect);
    QMetaObject::invokeMethod(m_worker, [w = m_worker, customDllPath, serialNumber, speedKhz] {
        w->doConnect(customDllPath, serialNumber, speedKhz);
    }, Qt::QueuedConnection);
}

void JLinkFlasherService::disconnectTarget()
{
    if (m_busy.load())
        return;
    beginBusy(Operation::Disconnect);
    QMetaObject::invokeMethod(m_worker, [w = m_worker] {
        w->doDisconnect();
    }, Qt::QueuedConnection);
}

void JLinkFlasherService::resetAndGo()
{
    if (m_busy.load())
        return;
    beginBusy(Operation::Reset);
    QMetaObject::invokeMethod(m_worker, [w = m_worker] {
        w->doResetAndGo();
    }, Qt::QueuedConnection);
}

void JLinkFlasherService::resetTarget()
{
    if (m_busy.load())
        return;
    beginBusy(Operation::Reset);
    QMetaObject::invokeMethod(m_worker, [w = m_worker] {
        w->doReset();
    }, Qt::QueuedConnection);
}

void JLinkFlasherService::goTarget()
{
    if (m_busy.load())
        return;
    beginBusy(Operation::Go);
    QMetaObject::invokeMethod(m_worker, [w = m_worker] {
        w->doGo();
    }, Qt::QueuedConnection);
}

void JLinkFlasherService::haltCore()
{
    if (m_busy.load())
        return;
    beginBusy(Operation::Halt);
    QMetaObject::invokeMethod(m_worker, [w = m_worker] {
        w->doHalt();
    }, Qt::QueuedConnection);
}

void JLinkFlasherService::runFlash(const QString &customDllPath,
                                   quint32 serialNumber,
                                   int speedKhz,
                                   const QVector<JLinkFlashTask> &tasks,
                                   const JLinkFlashOptions &options)
{
    if (m_busy.load() || tasks.isEmpty())
        return;
    beginBusy(Operation::Flash);
    QMetaObject::invokeMethod(m_worker, [w = m_worker, customDllPath, serialNumber, speedKhz, tasks, options] {
        w->doFlash(customDllPath, serialNumber, speedKhz, tasks, options);
    }, Qt::QueuedConnection);
}

void JLinkFlasherService::runVerify(const QString &customDllPath,
                                    quint32 serialNumber,
                                    int speedKhz,
                                    const QVector<JLinkFlashTask> &tasks)
{
    if (m_busy.load() || tasks.isEmpty())
        return;
    beginBusy(Operation::Verify);
    QMetaObject::invokeMethod(m_worker, [w = m_worker, customDllPath, serialNumber, speedKhz, tasks] {
        w->doVerify(customDllPath, serialNumber, speedKhz, tasks);
    }, Qt::QueuedConnection);
}

void JLinkFlasherService::runBlankCheck(const QString &customDllPath,
                                        quint32 serialNumber,
                                        int speedKhz,
                                        const QVector<FirmwareImage::Slot> &slotsToCheck)
{
    if (m_busy.load() || slotsToCheck.isEmpty())
        return;
    beginBusy(Operation::BlankCheck);
    QMetaObject::invokeMethod(m_worker, [w = m_worker, customDllPath, serialNumber, speedKhz, slotsToCheck] {
        w->doBlankCheck(customDllPath, serialNumber, speedKhz, slotsToCheck);
    }, Qt::QueuedConnection);
}

void JLinkFlasherService::runErase(const QString &customDllPath,
                                   quint32 serialNumber,
                                   int speedKhz,
                                   JLinkFlashRegion region)
{
    if (m_busy.load())
        return;
    beginBusy(Operation::Erase);
    QMetaObject::invokeMethod(m_worker, [w = m_worker, customDllPath, serialNumber, speedKhz, region] {
        w->doErase(customDllPath, serialNumber, speedKhz, region);
    }, Qt::QueuedConnection);
}

void JLinkFlasherService::runReadback(const QString &customDllPath,
                                      quint32 serialNumber,
                                      int speedKhz,
                                      JLinkFlashRegion region)
{
    if (m_busy.load())
        return;
    beginBusy(Operation::Readback);
    QMetaObject::invokeMethod(m_worker, [w = m_worker, customDllPath, serialNumber, speedKhz, region] {
        w->doReadback(customDllPath, serialNumber, speedKhz, region);
    }, Qt::QueuedConnection);
}
