#pragma once
#include "canbus.h"
#include <atomic>
#include <chrono>
#include <QMutex>

class FakeDriver final : public CanDriver {
public:
    std::atomic<bool> disconnected{false}, failTx{false}, failOpen{false}, failChannel{false};
    std::atomic<int> channelAttempts{0}, failChannelIndex{-1}, closeMask{0};
    QMutex mutex;
    QList<std::chrono::steady_clock::time_point> sentAt;
    QList<QByteArray> incoming;
    QList<QPair<quint32,QByteArray>> outgoing;
    QString connectDevice(int) override { return failOpen ? QStringLiteral("设备占用") : QString{}; }
    QString openChannel(const CanSettings &cfg) override {
        ++channelAttempts;
        return failChannel || cfg.channel == failChannelIndex
            ? QStringLiteral("通道启动失败") : QString{};
    }
    bool online() override { return !disconnected; }
    void closeChannel(int channel) override { closeMask.fetch_or(1 << channel); }
    void close() override {}
    bool receive(int,QList<QByteArray> &data) override {
        QMutexLocker lock(&mutex);
        data.swap(incoming);
        return !disconnected;
    }
    bool transmit(int,quint32 id,const QByteArray &payload) override {
        QMutexLocker lock(&mutex);
        sentAt.append(std::chrono::steady_clock::now());
        outgoing.append({id,payload});
        return !failTx;
    }
};
