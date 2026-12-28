// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "firmwareimage.h"

#include <QByteArray>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QThread>
#include <QVector>
#include <atomic>
#include <functional>
#include <memory>

struct JLinkProbeInfo {
    quint32 serialNumber = 0;
    QString product;
    QString nickname;
    QString connection;

    QString displayText() const;
};

struct JLinkTargetInfo {
    QString dllPath;
    QString dllVersion;
    QStringList availableDlls;
    bool dllCustom = false;
    bool dllLoaded = false;
    QString firmwareString;
    quint32 serialNumber = 0;
    quint32 dpid = 0;
    int vtrefMv = 0;
    int speedKhz = 4000;
    bool connected = false;
    bool halted = false;
};

struct JLinkVerifyResult {
    bool ok = false;
    bool hasMismatch = false;
    FirmwareImage::Slot slot = FirmwareImage::Slot::Application;
    quint32 mismatchAddr = 0;
    quint8 expected = 0;
    quint8 actual = 0;
    QString error;
};

struct JLinkFlashOptions {
    bool eraseSectors = true;
    bool verifyAfterProgram = true;
    bool resetAndGo = true;
    bool chipErase = false;
};

struct JLinkFlashTask {
    FirmwareImage::Slot slot = FirmwareImage::Slot::Application;
    quint32 base = 0;
    quint32 partitionSize = 0;
    QByteArray data;
    QString crc32Hex;
};

enum class JLinkFlashRegion {
    Bootloader,
    Application,
    FullChip,
};

QString jlinkFlashRegionKey(JLinkFlashRegion region);
QString discoverJLinkDllInAppDir(const QString &appDir);
QStringList discoverAllJLinkDllsInSeggerRoots(const QStringList &seggerRoots);
QString discoverJLinkDllInSeggerRoots(const QStringList &seggerRoots);

Q_DECLARE_METATYPE(JLinkFlashRegion)
Q_DECLARE_METATYPE(JLinkProbeInfo)
Q_DECLARE_METATYPE(QVector<JLinkProbeInfo>)
Q_DECLARE_METATYPE(JLinkTargetInfo)
Q_DECLARE_METATYPE(JLinkVerifyResult)
Q_DECLARE_METATYPE(JLinkFlashOptions)
Q_DECLARE_METATYPE(JLinkFlashTask)
Q_DECLARE_METATYPE(QVector<JLinkFlashTask>)
Q_DECLARE_METATYPE(FirmwareImage::Slot)

// All JLinkDriver calls, including destruction, execute on the service worker thread.
class JLinkDriver {
public:
    using LogFn = std::function<void(const QString &level, const QString &message)>;
    using ProgressFn = std::function<void(int percent, const QString &detail)>;

    virtual ~JLinkDriver() = default;
    virtual void setLogCallback(LogFn cb) = 0;
    virtual QString discoverDefaultDllPath() const = 0;
    virtual QStringList discoverAvailableDllPaths() const
    {
        const QString p = discoverDefaultDllPath();
        return p.isEmpty() ? QStringList{} : QStringList{p};
    }
    virtual bool loadLibrary(const QString &customPath,
                             QString *resolvedPath,
                             QString *dllVersion,
                             bool *isCustom,
                             QString *error) = 0;
    virtual bool enumerateProbes(QVector<JLinkProbeInfo> *probes, QString *error) = 0;
    virtual bool connectTarget(quint32 serialNumber,
                               int speedKhz,
                               JLinkTargetInfo *info,
                               QString *error) = 0;
    virtual void disconnectTarget() = 0;
    virtual bool isConnected() const = 0;
    virtual bool resetAndGo(JLinkTargetInfo *info, QString *error) = 0;
    virtual bool resetTarget(JLinkTargetInfo *info, QString *error) = 0;
    virtual bool goTarget(JLinkTargetInfo *info, QString *error) = 0;
    virtual bool haltCore(JLinkTargetInfo *info, QString *error) = 0;
    virtual bool eraseChip(const std::atomic_bool &cancel,
                           bool *targetModified,
                           QString *error) = 0;
    virtual bool eraseRange(quint32 base,
                            quint32 length,
                            const std::atomic_bool &cancel,
                            bool *targetModified,
                            QString *error) = 0;
    virtual bool programMemory(quint32 base,
                               const QByteArray &data,
                               const std::atomic_bool &cancel,
                               ProgressFn progress,
                               bool *targetModified,
                               QString *error) = 0;
    virtual bool readMemory(quint32 base,
                            quint32 length,
                            QByteArray *out,
                            const std::atomic_bool &cancel,
                            std::function<void(int percent)> progress,
                            QString *error) = 0;
    virtual void refreshTargetState(JLinkTargetInfo *info) = 0;
};

std::unique_ptr<JLinkDriver> createRealJLinkDriver();

class JLinkFlasherService final : public QObject {
    Q_OBJECT
public:
    enum class Operation {
        None = 0,
        Refresh,
        Connect,
        Disconnect,
        Reset,
        Go,
        Halt,
        Flash,
        Verify,
        BlankCheck,
        Erase,
        Readback,
    };

    explicit JLinkFlasherService(QObject *parent = nullptr,
                                 std::unique_ptr<JLinkDriver> driver = {});
    ~JLinkFlasherService() override;

    bool isBusy() const { return m_busy.load(); }
    bool isFlashRunning() const { return m_activeOp.load() == static_cast<int>(Operation::Flash); }
    void cancelOperation();

    void refreshEnvironment(const QString &customDllPath);
    void connectTarget(const QString &customDllPath, quint32 serialNumber, int speedKhz);
    void disconnectTarget();
    void resetAndGo();
    void resetTarget();
    void goTarget();
    void haltCore();
    void runFlash(const QString &customDllPath,
                  quint32 serialNumber,
                  int speedKhz,
                  const QVector<JLinkFlashTask> &tasks,
                  const JLinkFlashOptions &options);
    void runVerify(const QString &customDllPath,
                   quint32 serialNumber,
                   int speedKhz,
                   const QVector<JLinkFlashTask> &tasks);
    void runBlankCheck(const QString &customDllPath,
                       quint32 serialNumber,
                       int speedKhz,
                       const QVector<FirmwareImage::Slot> &slotsToCheck);
    void runErase(const QString &customDllPath,
                  quint32 serialNumber,
                  int speedKhz,
                  JLinkFlashRegion region);
    void runReadback(const QString &customDllPath,
                     quint32 serialNumber,
                     int speedKhz,
                     JLinkFlashRegion region);

signals:
    void logEmitted(const QString &level, const QString &message);
    void environmentUpdated(const JLinkTargetInfo &info,
                            const QVector<JLinkProbeInfo> &probes,
                            const QString &error);
    void targetUpdated(const JLinkTargetInfo &info);
    void busyChanged(bool busy);
    void stepChanged(const QString &step, const QString &state);
    void progressChanged(int percent, const QString &phase, const QString &stats);
    void operationFinished(const QString &op,
                           bool ok,
                           bool cancelled,
                           const QString &summary,
                           const QString &tone);
    void verifyFinished(const JLinkVerifyResult &result);
    void readbackReady(const QString &mode,
                       const QString &label,
                       quint32 base,
                       const QByteArray &data,
                       const QString &crc32Hex);
    void slotStatusChanged(FirmwareImage::Slot slot, const QString &status);

private:
    class Worker;
    Worker *m_worker = nullptr;
    QThread m_thread;
    std::atomic_bool m_cancel{false};
    std::atomic_bool m_busy{false};
    std::atomic_int m_activeOp{0};

    void beginBusy(Operation op);
    void endBusy();
};
