#pragma once
#include <QObject>
#include <QThread>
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
    bool pending() const { return sending; }
    QString status() const { return message; }
    QString source() const;
    static QList<int> rates() { return {1000,800,500,250,125,100,50,20,10}; }
signals:
    void changed();
    void received(const QByteArray &payload);
    void transmitted(bool ok);
private:
    struct TxStep {
        quint32 id;
        QByteArray data;
        int waitAfterMs = 0;
    };
    using Frames = QList<TxStep>;
    bool enqueue(Frames frames);
    void sendNext(Frames frames, quint64 session);
    struct Worker;
    Worker *worker;
    QThread thread;
    CanSettings current;
    std::array<CanSettings,2> configs{};
    int running=0;
    quint64 txSession=0;
    void configure(int startMask,int stopMask,CanSettings cfg);
    void clearRoute();
    void setRoute(int ch);
    int deviceIndex = -1;
    QString message, error;
    enum class StopCause { None, RouteSwitch, UserStop, Fault };
    bool changing = false, active = false, sending = false;
    StopCause stopCause = StopCause::None;
    quint64 generation = 0;
    void poll(quint64 session, int mask, int selected);
    void shutdown(QString reason);
};
