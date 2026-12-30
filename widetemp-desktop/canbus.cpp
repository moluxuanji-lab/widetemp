#include "canbus.h"
#include <QCoreApplication>
#include <QLibrary>
#include <QTimer>
#include <limits>
#include <cstring>

namespace {
// ZLG zlgcan.h / canframe.h, Windows x64 classic CAN ABI.
constexpr quint32 extended = 0x80000000u;
struct Frame {
    quint32 id;
    quint8 dlc, padding[3], data[8];
};
struct Tx { Frame frame; quint32 type; };
struct Rx { Frame frame; quint64 timestamp; };
struct Config {
    quint32 type, code, mask, reserved;
    quint8 filter, timing0, timing1, mode;
    quint32 unionPadding[3];
};
static_assert(sizeof(Config)==32 && sizeof(Tx)==20 && sizeof(Rx)==24);
using Handle = void *;
using U = quint32;
class ZlgDriver final : public CanDriver {
    QLibrary lib{QCoreApplication::applicationDirPath()+QStringLiteral("/zlgcan.dll")};
    Handle device = nullptr;
    Handle channels[2]{};
    Handle (*openDevice)(U,U,U) = nullptr;
    U (*closeDevice)(Handle) = nullptr;
    U (*setValue)(Handle,const char *,const void *) = nullptr;
    Handle (*init)(Handle,U,Config *) = nullptr;
    U (*start)(Handle) = nullptr;
    U (*reset)(Handle) = nullptr;
    U (*checkOnline)(Handle) = nullptr;
    U (*readFrames)(Handle,Rx *,U,int) = nullptr;
    U (*writeFrames)(Handle,Tx *,U) = nullptr;
    int polls = 0;
    template<class F> bool bind(F &f,const char *symbol) {
        f = reinterpret_cast<F>(lib.resolve(symbol));
        return f != nullptr;
    }
public:
    QString connectDevice(int index) override {
        if ((!lib.isLoaded() && !lib.load()) || !bind(openDevice,"ZCAN_OpenDevice") || !bind(closeDevice,"ZCAN_CloseDevice")
            || !bind(setValue,"ZCAN_SetValue") || !bind(init,"ZCAN_InitCAN") || !bind(start,"ZCAN_StartCAN")
            || !bind(reset,"ZCAN_ResetCAN") || !bind(checkOnline,"ZCAN_IsDeviceOnLine")
            || !bind(readFrames,"ZCAN_Receive") || !bind(writeFrames,"ZCAN_Transmit"))
            return QObject::tr("无法加载周立功 x64 SDK，请检查 zlgcan.dll 和 kerneldlls。");
        device = openDevice(21, index, 0); // ZCAN_USBCAN_2E_U
        if (!device) return QObject::tr("无法打开设备，请检查 USB 连接、驱动、设备索引及设备占用。");
        return {};
    }
    QString openChannel(const CanSettings &cfg) override {
        const auto path = QByteArray::number(cfg.channel)+"/baud_rate";
        if (setValue(device,path.constData(),QByteArray::number(cfg.kbps*1000).constData())!=1)
            return QObject::tr("波特率设置失败，请检查通道和驱动。");
        Config config{};
        config.mask = 0xffffffffu;
        config.filter = 1;
        config.mode = cfg.listenOnly ? 1 : 0;
        auto &channel=channels[cfg.channel];
        channel = init(device,cfg.channel,&config);
        if (!channel || start(channel)!=1)
            return QObject::tr("CAN 通道启动失败，请检查通道配置。");
        polls = 0;
        return {};
    }
    void closeChannel(int ch) override {
        auto &channel=channels[ch];
        // ZCANPro calls ResetCAN and discards the status before releasing its
        // local channel record. Match that close and rollback behavior.
        if (channel) reset(channel);
        channel=nullptr;
    }
    void close() override {
        closeChannel(0);
        closeChannel(1);
        // ZCANPro likewise closes the device handle without branching on the
        // returned status, even when an earlier channel reset failed.
        if (device) closeDevice(device);
        device = nullptr;
    }
    bool online() override {
        const U state=checkOnline(device);
        // Official ZLG SDK zlgcan.h defines STATUS_ONLINE = 2.
        return state==2;
    }
    bool receive(int ch,QList<QByteArray> &payloads) override {
        if (++polls%50==0 && !online()) return false;
        Rx batch[256];
        const U n = readFrames(channels[ch],batch,256,0);
        if (n>256) return false;
        for (U i=0;i<n;++i) {
            const auto &f=batch[i].frame;
            // Exact flags reject standard, remote and error frames.
            if (f.id==(extended|0x18ff301du) && f.dlc==8)
                payloads.append(QByteArray(reinterpret_cast<const char *>(f.data),8));
        }
        return true;
    }
    bool transmit(int ch,U id,const QByteArray &data) override {
        Tx tx{};
        if (data.size() > 8) return false;
        tx.frame.id = id > 0x7ff ? extended | id : id;
        tx.frame.dlc = static_cast<quint8>(data.size());
        std::memcpy(tx.frame.data,data.constData(),data.size());
        return writeFrames(channels[ch],&tx,1)==1;
    }
};
}

struct CanBus::Worker : QObject {
    std::unique_ptr<CanDriver> driver;
    QTimer *timer = new QTimer(this);
    void stop() { timer->stop(); if (driver) driver->close(); }
};

CanBus::CanBus(QObject *parent,std::unique_ptr<CanDriver> driver)
    : QObject(parent), worker(new Worker)
{
    worker->driver = std::move(driver);
    worker->moveToThread(&thread);
    connect(&thread,&QThread::finished,worker,&QObject::deleteLater);
    thread.start();
}

CanBus::~CanBus()
{
    cancelPending();
    QMetaObject::invokeMethod(worker,&Worker::stop,Qt::BlockingQueuedConnection);
    thread.quit();
    thread.wait();
}

QString CanBus::source() const
{
    return tr("设备 %1 · CAN%2").arg(deviceIndex).arg(current.channel);
}

void CanBus::openDevice(int index)
{
    if (changing || deviceOpen() || index<0 || index>7) return;
    const auto session=++generation;
    changing=true;
    error.clear();
    emit changed();
    QMetaObject::invokeMethod(worker,[this,index,session] {
        if (!worker->driver) worker->driver=std::make_unique<ZlgDriver>();
        const auto failure=worker->driver->connectDevice(index);
        if (failure.isEmpty()) poll(session,0,0);
        else worker->stop();
        QMetaObject::invokeMethod(this,[this,index,failure,session] {
            if (session!=generation) return;
            changing=false;
            error=failure;
            if (error.isEmpty()) deviceIndex=index;
            emit changed();
        });
    });
}

void CanBus::openChannel(CanSettings cfg)
{
    if (cfg.channel<0 || cfg.channel>1) return;
    configure(1<<cfg.channel,0,cfg);
}

void CanBus::startAll(CanSettings cfg) { configure(3,0,cfg); }
void CanBus::stopChannels(int mask) { configure(0,mask,{}); }

void CanBus::clearRoute()
{
    cancelPending();
    abortAll(false);
    active = false;
    message.clear();
}

void CanBus::setRoute(int ch)
{
    active=true;
    current=configs[ch];
    message=tr("%1 · %2 kbit/s · %3").arg(source()).arg(current.kbps)
            .arg(current.listenOnly ? tr("只听") : tr("正常"));
}

void CanBus::selectChannel(int ch)
{
    if (changing || ch<0 || ch>1 || !(running & (1<<ch)) || ch==selected()) return;
    clearRoute();
    stopCause=StopCause::RouteSwitch;
    changing=true;
    emit changed();
    const auto session=++generation;
    QMetaObject::invokeMethod(worker,[this,session,ch,mask=running] {
        poll(session,mask,ch);
        QMetaObject::invokeMethod(this,[this,ch,session] {
            if (generation!=session) return;
            stopCause=StopCause::None;
            setRoute(ch);
            changing=false;
            emit changed();
        });
    });
}

void CanBus::configure(int startMask,int stopMask,CanSettings cfg)
{
    startMask &= ~running;
    stopMask &= running;
    if (changing || !deviceOpen() || !(startMask|stopMask) || !rates().contains(cfg.kbps)) return;
    const auto session=++generation;
    const int keep=running & ~stopMask;
    const int route=selected();
    if (stopMask & (1<<route)) {
        clearRoute();
        stopCause=StopCause::UserStop;
    } else {
        stopCause=StopCause::None;
    }
    changing=true;
    error.clear();
    emit changed();
    QMetaObject::invokeMethod(worker,[this,cfg,session,keep,route,startMask,stopMask] {
        worker->timer->stop();
        QString failure;
        for (int ch=0;ch<2;++ch) {
            if (stopMask & (1<<ch)) worker->driver->closeChannel(ch);
            if (!(startMask & (1<<ch))) continue;
            failure=worker->driver->openChannel({ch,cfg.kbps,cfg.listenOnly});
            if (!failure.isEmpty()) {
                failure=tr("CAN%1：%2").arg(ch).arg(failure);
                // Roll back only channels from this attempt.
                for (int i=0;i<=ch;++i)
                    if (startMask & (1<<i)) worker->driver->closeChannel(i);
                break;
            }
        }
        const int started=failure.isEmpty() ? startMask : 0;
        const int mask=keep|started;
        const int next=(keep & (1<<route)) ? route : ((mask & 1) ? 0 : 1);
        poll(session,mask,next);
        QMetaObject::invokeMethod(this,[this,cfg,failure,session,started,mask,next] {
            if (session!=generation) return;
            changing=false;
            stopCause=StopCause::None;
            error=failure;
            running=mask;
            for (int ch=0;ch<2;++ch)
                if (started & (1<<ch)) configs[ch]={ch,cfg.kbps,cfg.listenOnly};
            if (mask) setRoute(next);
            emit changed();
        });
    });
}

// Runs on the driver thread. Keep detecting unplug events even with no channel.
void CanBus::poll(quint64 session,int mask,int selected)
{
    auto *timer=worker->timer;
    timer->disconnect();
    connect(timer,&QTimer::timeout,worker,[this,session,mask,selected] {
        QList<QByteArray> data;
        bool ok=mask || worker->driver->online();
        for (int ch=0;ch<2 && ok;++ch) {
            if (!(mask & (1<<ch))) continue;
            QList<QByteArray> discard;
            ok=worker->driver->receive(ch,ch==selected ? data : discard);
        }
        if (!ok) {
            worker->timer->stop();
            QMetaObject::invokeMethod(this,[this,session] {
                if (generation==session) shutdown(tr("设备断开或接收失败，请重新打开设备。"));
            });
        } else if (!data.isEmpty()) {
            QMetaObject::invokeMethod(this,[this,session,data] {
                if (session==generation && active)
                    for (const auto &payload:data) emit received(payload);
            });
        }
    });
    timer->start(mask ? 10 : 500);
}

void CanBus::close() { if (deviceOpen() && !changing) shutdown({}); }

void CanBus::shutdown(QString reason)
{
    clearRoute();
    stopCause=reason.isEmpty() ? StopCause::UserStop : StopCause::Fault;
    running=0;
    ++generation;
    changing=true;
    deviceIndex=-1;
    message.clear();
    error.clear();
    emit changed();
    QMetaObject::invokeMethod(worker,[this,reason] {
        worker->stop();
        QMetaObject::invokeMethod(this,[this,reason] {
            changing=false;
            stopCause=StopCause::None;
            error=reason;
            emit changed();
        });
    });
}

// Drops every queued frame and reports each affected submission as a failed
// transmission. Used when the route closes or the user stops a channel; the
// encoding page also calls this to abort its own script mid-way.
void CanBus::cancelPending()
{
    abortAll(true);
}

bool CanBus::send(quint32 id,const QByteArray &payload)
{
    if (!writable() || payload.size()!=8 || (id!=0x10fe0000 && id!=0x10ff0000)) return false;
    return enqueue({{id, payload}}, TxKind::Heartbeat);
}

bool CanBus::encodeDetector(int number)
{
    if (number < 1 || number > 254) return false;
    auto data = QByteArray::fromHex("0100030107000000");
    data[1] = static_cast<char>(number);
    // The detector briefly goes offline after 0x4ff. At 1000 ms the
    // write was ignored on the bench; 1200 ms leaves recovery margin.
    // The gaps are dead time between this script's own frames, not TX
    // ownership: heartbeat frames from the sender page interleave through
    // the same queue, so the 1.5 s BMS offline window is never starved.
    return enqueue({{0x50, QByteArray::fromHex("a55a1f"), 50},
                    {0x4ff, QByteArray::fromHex("5aff01"), 1200},
                    {0x1a0cf500, data}}, TxKind::Encode);
}

// Frame-level TX arbitration: each submission keeps its remaining frames and
// a ready time; the scheduler always sends the first ready submission's next
// frame. A gap (waitAfterMs) delays only that submission's own follow-up, so
// an encode waiting on the detector never blocks heartbeat frames, and a
// heartbeat in flight delays the encode by milliseconds at most.
bool CanBus::enqueue(Frames frames, TxKind kind)
{
    if (!writable() || busy()) return false;
    const auto submission = ++txSubmission;
    submissions.insert(submission, {kind, int(frames.size())});
    ++outstanding[int(kind)];
    order.append(submission);
    queued.insert(submission, frames);
    if (!txClock.isValid()) txClock.start();
    pump();
    return true;
}

void CanBus::pump()
{
    if (transmitting) return;
    const qint64 now = txClock.elapsed();
    quint32 pick = 0;
    qint64 earliest = -1;
    for (quint32 id : order) {
        const qint64 ready = readyAt.value(id, 0);
        if (ready <= now) { pick = id; break; }
        if (earliest < 0 || ready < earliest) earliest = ready;
    }
    if (!pick) {
        if (!order.isEmpty())
            schedulePump(int(qMin<qint64>(earliest - now, std::numeric_limits<int>::max())));
        return;
    }
    transmitting = true;
    const TxStep frame = queued[pick].takeFirst();
    --submissions[pick].frames;
    QMetaObject::invokeMethod(worker, [this, frame, pick, ch = selected()] {
        // A cancel drops only submissions not yet handed to the driver; the
        // in-flight frame still reports through transmitted() so no submitter
        // hangs waiting for a result that never comes.
        const bool ok = worker->driver->transmit(ch, frame.id, frame.data);
        QMetaObject::invokeMethod(this, [this, ok, gapMs = frame.waitAfterMs, pick] {
            transmitting = false;
            if (!submissions.contains(pick)) return; // aborted while in flight
            if (!ok) {
                settle(pick, false);
            } else if (submissions[pick].frames > 0) {
                // Keep receive polling active while the detector processes
                // each command; other submissions may run during the gap.
                readyAt[pick] = txClock.elapsed() + gapMs;
            } else {
                settle(pick, true);
            }
            // A settle frees the slot without arming a timer of its own; the
            // next ready submission (possibly woken up right now) must run.
            pump();
        });
    });
}

void CanBus::schedulePump(int delayMs)
{
    if (pumpScheduled) return;
    pumpScheduled = true;
    QTimer::singleShot(qMax(0, delayMs), Qt::PreciseTimer, this, [this] {
        pumpScheduled = false;
        pump();
    });
}

void CanBus::settle(quint32 submission, bool ok)
{
    const auto entry = submissions.take(submission);
    order.removeOne(submission);
    queued.remove(submission);
    readyAt.remove(submission);
    --outstanding[int(entry.kind)];
    emit transmitted(entry.kind, ok);
}

void CanBus::abortAll(bool notify)
{
    const auto ids = order;
    order.clear();
    queued.clear();
    readyAt.clear();
    for (quint32 id : ids) {
        const auto entry = submissions.take(id);
        --outstanding[int(entry.kind)];
        if (notify)
            emit transmitted(entry.kind, false);
    }
}
