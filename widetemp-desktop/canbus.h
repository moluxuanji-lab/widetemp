#pragma once
#include <QObject>
#include <QThread>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <memory>
#include <array>

struct CanSettings {
    int channel = 0;
    int kbps = 250;
    bool listenOnly = false;
};

// All driver calls, including destruction, run on the CAN thread.
class CanDriver {
public:
    virtual ~CanDriver() = default;
    virtual QString connectDevice(int index) = 0;
    virtual QString openChannel(const CanSettings &) = 0;
    virtual void closeChannel(int channel) = 0;
    virtual bool online() = 0;
    virtual void close() = 0;
    virtual bool receive(int channel,QList<QByteArray> &payloads) = 0;
    virtual bool transmit(int channel,quint32 id, const QByteArray &payload) = 0;
};

class CanBus final : public QObject {
    Q_OBJECT
public:
    // Who submitted a transmission. Frames of all sources share one TX queue
    // and are serialized per frame, so a detector encode never blocks the
    // continuous temperature/time heartbeat for longer than one frame.
    enum class TxKind { Heartbeat, Encode };
    Q_ENUM(TxKind)
    explicit CanBus(QObject *parent = nullptr, std::unique_ptr<CanDriver> driver = {});
    ~CanBus() override;
    void openDevice(int index);
    void openChannel(CanSettings settings);
    void startAll(CanSettings settings);
    void stopChannels(int mask);
    void selectChannel(int channel);
    int runningMask() const { return running; }
    int selected() const { return current.channel; }
    CanSettings settings(int ch) const { return configs.at(ch); }
    bool deviceOpen() const { return deviceIndex>=0; }
    QString lastError() const { return error; }
    void close();
    void cancelPending();
    bool encodeDetector(int number);
    bool send(quint32 id, const QByteArray &payload);
    bool ready() const { return active; }
    bool busy() const { return changing; }
    bool routeSwitching() const { return stopCause == StopCause::RouteSwitch; }
    bool userStopped() const { return stopCause == StopCause::UserStop; }
    bool writable() const { return active && !current.listenOnly; }
    bool pending() const { return transmitting; }
    bool encodeActive() const { return outstanding[1] > 0; }
    QString status() const { return message; }
    QString source() const;
    static QList<int> rates() { return {1000,800,500,250,125,100,50,20,10}; }
signals:
    void changed();
    void received(const QByteArray &payload);
    // Emitted once per submission when its last frame settles, or once with
    // ok=false when the submission is dropped mid-way (failure or cancel).
    void transmitted(CanBus::TxKind kind, bool ok);
private:
    struct TxStep {
        quint32 id;
        QByteArray data;
        int waitAfterMs = 0;
    };
    struct PendingTx { TxKind kind; int frames; };
    using Frames = QList<TxStep>;
    bool enqueue(Frames frames, TxKind kind);
    void pump();
    void schedulePump(int delayMs);
    void settle(quint32 submission, bool ok);
    void abortAll(bool notify);
    struct Worker;
    Worker *worker;
    QThread thread;
    CanSettings current;
    std::array<CanSettings,2> configs{};
    int running=0;
    quint32 txSubmission=0;
    QList<quint32> order;                  // submission ids, FIFO by first frame
    QHash<quint32, Frames> queued;         // remaining frames per submission
    QHash<quint32, PendingTx> submissions; // kind + remaining count
    QHash<quint32, qint64> readyAt;        // earliest next send, ms on txClock
    QElapsedTimer txClock;
    int outstanding[2] = {0,0};
    bool transmitting = false;
    bool pumpScheduled = false;
    void configure(int startMask,int stopMask,CanSettings cfg);
    void clearRoute();
    void setRoute(int ch);
    int deviceIndex = -1;
    QString message, error;
    enum class StopCause { None, RouteSwitch, UserStop, Fault };
    bool changing = false, active = false;
    StopCause stopCause = StopCause::None;
    quint64 generation = 0;
    void poll(quint64 session, int mask, int selected);
    void shutdown(QString reason);
};

Q_DECLARE_METATYPE(CanBus::TxKind)
