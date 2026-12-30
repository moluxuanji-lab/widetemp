// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"
#include "deviceconfigdraft.h"
#include "deviceconfigdraftwidget.h"
extern "C" {
#include "modbus_uptime_protocol.h"
#include "config_store.h"
}
#include <QApplication>
#include <QDir>
#include <QTemporaryDir>
#include <QFile>
#include <QComboBox>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QSpinBox>
#include <QSlider>
#include <QSettings>
#include <QTimer>
#include <QPointer>
#include <algorithm>
#include <functional>
#include <memory>

#undef NDEBUG
#include <cassert>

namespace {
ConfigStore full = config_store_default;
int fullWrites = 0;
ConfigStoreResult fullReadResult = CONFIG_STORE_OK;
ConfigStoreResult loadFull(ConfigStore *c) { *c = full; return fullReadResult; }
ConfigStoreResult fullWriteResult = CONFIG_STORE_OK;
ConfigStoreResult saveFull(const ConfigStore *c)
{
    ++fullWrites;
    if (fullWriteResult == CONFIG_STORE_OK)
        full = *c;
    return fullWriteResult;
}

/* Static QFileDialog reuses its last directory; on repeated opens in headless
 * runners selectFile() can leave selectedFiles() empty. Drive the filename edit
 * and let the picker timer wait until the selection resolves before accept(). */
void setFileDialogName(QFileDialog *dialog, const QString &path)
{
    if (auto *edit = dialog->findChild<QLineEdit *>(QStringLiteral("fileNameEdit")))
        edit->setText(path);
    else
        dialog->selectFile(path);
}

void respondToModal(int timeoutMs, std::function<bool(QMessageBox *)> handler)
{
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    auto *timer = new QTimer;
    QObject::connect(timer, &QTimer::timeout, timer, [timer, clock, timeoutMs, handler] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (box && handler(box)) {
            timer->stop();
            timer->deleteLater();
            return;
        }
        if (clock->elapsed() >= timeoutMs) {
            timer->stop();
            timer->deleteLater();
            qFatal("Expected modal response timed out");
        }
    });
    timer->start(5);
}
}

int main(int argc, char **argv)
{
    /* Keep automated dialog handling deterministic on headless CI runners:
     * never let Windows choose a native file dialog while the test drives it. */
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QTemporaryDir settings;
    assert(settings.isValid());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    // Fail-safe: a modal dialog that is not answered by a test responder must
    // never block a headless CI runner indefinitely.
    QTimer modalWatchdog;
    QElapsedTimer modalAge;
    QPointer<QWidget> watchedModal;
    modalWatchdog.setInterval(100);
    QObject::connect(&modalWatchdog, &QTimer::timeout, &modalWatchdog, [&] {
        auto *modal = QApplication::activeModalWidget();
        if (modal != watchedModal) {
            watchedModal = modal;
            modalAge.start();
            return;
        }
        if (modal && modalAge.elapsed() > 15000) {
            qFatal("Unhandled modal dialog timed out");
        }
    });
    modalWatchdog.start();
    {
        using namespace DeviceConfigDraft;
        QTemporaryDir dir;
        assert(dir.isValid());
        const auto file = dir.filePath("group.wdcfg.json");
        const auto legacy = dir.filePath("legacy.wdcfg.json");
        FullConfig expected = Defaults, actual{};
        expected[Smoke] = 520;
        expected[TempWarn] = 41;
        expected[TempAlarm] = 152;
        expected[DetectorCount] = 3;
        expected[DetectorMask] = 131;
        expected[BmsMask] = 1;
        expected[Brightness] = 22;
        assert(setProjectName(expected, QStringLiteral("SiteA-01")));
        QString error;
        assert(saveFull(file, expected, error));
        assert(loadFull(file, actual, error) && expected == actual);
        assert(projectName(actual) == QStringLiteral("SiteA-01"));
        assert(!validProjectName(QString()));
        assert(!validProjectName(QStringLiteral("Bad Name")));
        assert(!validProjectName(QStringLiteral("1234567890123456")));
        QFile legacyDraft(legacy);
        assert(legacyDraft.open(QIODevice::WriteOnly));
        assert(legacyDraft.write(R"({"schema":"widetemp-device-draft","version":1,"businessEthernetPosition":"B"})") > 0);
        legacyDraft.close();
        assert(!loadFull(legacy, actual, error) && expected == actual);
        assert(legacyDraft.open(QIODevice::WriteOnly | QIODevice::Truncate));
        assert(legacyDraft.write(R"({"schema":"widetemp-device-configuration","version":1,"businessEthernetPosition":"B","cabinet":3,"smokeThreshold":520,"temperatureWarning":41,"temperatureAlarm":152,"detectorMask":131,"bmsMask":1,"brightness":22})") > 0);
        legacyDraft.close();
        assert(!loadFull(legacy, actual, error) && expected == actual);
        assert(legacyDraft.open(QIODevice::WriteOnly | QIODevice::Truncate));
        assert(legacyDraft.write(R"({"schema":"widetemp-device-configuration","version":2,"smokeThreshold":520,"temperatureWarning":41,"temperatureAlarm":152,"detectorMask":131,"bmsMask":1,"brightness":22})") > 0);
        legacyDraft.close();
        assert(!loadFull(legacy, actual, error) && expected == actual);
        auto invalid = expected;
        invalid[TempAlarm] = invalid[TempWarn];
        assert(!saveFull(file, invalid, error));
        assert(loadFull(file, actual, error) && expected == actual);
        QFile edited(file);
        assert(edited.open(QIODevice::ReadOnly));
        auto json = edited.readAll();
        assert(json.contains("\"version\": 4") && json.contains("\"projectName\": \"SiteA-01\""));
        assert(!json.contains("businessEthernetPosition") && !json.contains("cabinet"));
        const auto corrupted = json.replace(": 22", ": 22.5");
        edited.close();
        assert(edited.open(QIODevice::WriteOnly | QIODevice::Truncate));
        assert(edited.write(corrupted) == corrupted.size());
        edited.close();
        assert(!loadFull(file, actual, error) && expected == actual);
    }

    QTcpServer server;
    assert(server.listen(QHostAddress::LocalHost));
    bool fullSupport = false;
    int requests = 0;
    int wholeAckDelay = 0;
    bool holdReadReply = false;
    bool dropWholeAck = false;
    bool mismatch = false;
    int peerDisconnects = 0;

    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *peer = server.nextPendingConnection();
        assert(peer != nullptr);
        QObject::connect(peer, &QTcpSocket::disconnected, peer, [&, peer] {
            ++peerDisconnects;
            peer->deleteLater();
        });
        QObject::connect(peer, &QTcpSocket::readyRead, peer, [&, peer] {
            while (peer->bytesAvailable() >= 12) {
                auto prefix = peer->peek(7);
                const auto len = modbus_uptime_request_size(reinterpret_cast<const uint8_t *>(prefix.constData()));
                assert(len != 0);
                if (peer->bytesAvailable() < qint64(len))
                    return;
                auto pdu = peer->read(len);
                uint8_t response[CONFIG_STORE_REPLY_CAPACITY]{};
                const auto rx = reinterpret_cast<const uint8_t *>(pdu.constData());
                assert(pdu.at(7) == 3 || pdu.at(7) == 16);
                if (pdu.mid(8, 2) != QByteArray::fromHex("0110")) {
                    assert(pdu.at(7) == 3);
                    const bool board = pdu.mid(8, 2) == QByteArray::fromHex("0040");
                    peer->write(pdu.left(4) + QByteArray::fromHex(
                        board ? "000b0103080000000000000001" : "0003018302"));
                    continue;
                }
                ++requests;
                auto n = fullSupport ? config_store_reply(rx, pdu.size(), loadFull, saveFull, response) : 0;
                if (!fullSupport) {
                    assert(pdu.at(7) == 3);
                    const QByteArray unsupported = pdu.left(7) + QByteArray::fromHex("8302");
                    QByteArray reply = unsupported;
                    reply[4] = 0;
                    reply[5] = 3;
                    assert(peer->write(reply) == reply.size());
                    continue;
                }
                if (mismatch && pdu.at(7) == 3 && n == CONFIG_STORE_REPLY_CAPACITY)
                    response[22] ^= 1;
                assert(n >= 9);
                const QByteArray bytes(reinterpret_cast<const char *>(response), qsizetype(n));
                const bool wholeWrite = pdu.at(7) == 16;
                if (!wholeWrite && holdReadReply)
                    return;
                if (wholeWrite && dropWholeAck) {
                    peer->disconnectFromHost();
                    return;
                }
                const auto respond = [peer, bytes] {
                    assert(peer->write(bytes.left(5)) == 5);
                    QTimer::singleShot(10, peer, [peer, bytes] {
                        assert(peer->write(bytes.mid(5)) == bytes.size() - 5);
                    });
                };
                if (wholeWrite && wholeAckDelay > 0)
                    QTimer::singleShot(wholeAckDelay, Qt::PreciseTimer, peer, respond);
                else
                    respond();
            }
        });
    });

    ModbusUptimeWidget view(nullptr, QHostAddress::LocalHost, server.serverPort());
    int warning = 0, alarm = 0;
    QObject::connect(&view, &ModbusUptimeWidget::alarmThresholdsChanged, &view,
                     [&](int w, int a) { warning = w; alarm = a; });
    view.resize(640, 480);
    view.show();
    QCoreApplication::processEvents();
    auto *loadDraft = view.findChild<QPushButton *>("configLoadDraft");
    auto *saveDraft = view.findChild<QPushButton *>("configSaveDraft");
    assert(loadDraft && saveDraft && loadDraft->isEnabled() && !saveDraft->isEnabled());
    assert(loadDraft->size() == saveDraft->size());
    assert(loadDraft->geometry().top() == saveDraft->geometry().top());
    assert(requests == 0);
    auto *read = view.findChild<QPushButton *>("configReadDevice");
    auto *write = view.findChild<QPushButton *>("configWriteDevice");
    auto *restore = view.findChild<QPushButton *>("configRestoreDevice");
    auto *status = view.findChild<QLabel *>("configDeviceSnapshot");
    assert(read && write && restore && status);
    assert(view.findChild<QComboBox *>("configPosition") == nullptr);
    assert(view.findChild<QSpinBox *>("configField6") == nullptr);
    const auto done = [&] { return QTest::qWaitFor([&] { return read->isEnabled(); }, 2500); };
    assert(!read->isEnabled() && !write->isEnabled() && !restore->isEnabled());
    view.findChild<QPushButton *>("modbusUptimeConnect")->click();
    assert(done());
    bool handled = false;
    const auto select = [&](QMessageBox::StandardButton button) {
        handled = false;
        respondToModal(10000, [button, &handled](QMessageBox *box) {
            auto *target = box->button(button);
            if (!target)
                return false;
            handled = true;
            target->click();
            return true;
        });
    };

    read->click();
    assert(done() && requests == 1 && fullWrites == 0);
    assert(!write->isEnabled() && !restore->isEnabled());
    assert(status->text().contains(QStringLiteral("不支持整组配置")));
    fullSupport = true;
    fullReadResult = CONFIG_STORE_BUSY;
    read->click();
    assert(done() && !write->isEnabled() && !restore->isEnabled() && fullWrites == 0);
    assert(status->text().contains(QStringLiteral("设备忙，请稍后重新读取")));
    fullReadResult = CONFIG_STORE_IO_ERROR;
    read->click();
    assert(done() && !write->isEnabled() && !restore->isEnabled() && fullWrites == 0);
    assert(status->text().contains(QStringLiteral("设备配置存储失败")));
    fullReadResult = CONFIG_STORE_INVALID;
    read->click();
    assert(done() && !write->isEnabled() && !restore->isEnabled());
    assert(status->text().contains(QStringLiteral("原有配置缺失或无效")));
    fullReadResult = CONFIG_STORE_OK;
    read->click();
    assert(done() && write->isEnabled());
    assert(status->text() == QStringLiteral("已读取当前整组配置，尚未验证是否已保存。"));
    assert(warning == 80 && alarm == 120);
    auto *smoke = view.findChild<QSpinBox *>("configField0");
    auto *brightness = view.findChild<QSlider *>("configBrightness");
    assert(smoke && smoke->value() == 300 && smoke->parentWidget()->maximumWidth() <= 160);
    assert(brightness && brightness->value() == 7 && brightness->minimum() == 0 && brightness->maximum() == 100);
    for (int i = 0; i < 6; ++i) {
        auto *field = view.findChild<QSpinBox *>(QStringLiteral("configField%1").arg(i));
        assert(field);
        if (i >= 3) assert(field->isHidden());
        else assert(field->parentWidget()->maximumWidth() <= 160);
    }
    auto *mask = view.findChild<QSpinBox *>("configField3");
    auto *second = view.findChild<QCheckBox *>("maskDetector2");
    auto *eighth = view.findChild<QCheckBox *>("maskDetector8");
    auto *secondLabel = view.findChild<QLabel *>("maskDetectorLabel2");
    auto *bms = view.findChild<QCheckBox *>("maskBms");
    auto *installed = view.findChild<QSpinBox *>("configInstalledCount");
    assert(second && secondLabel && eighth && bms && installed);
    assert(secondLabel->text() == QStringLiteral("02") && second->text().isEmpty());
    assert(secondLabel->parentWidget() == second->parentWidget());
    assert(secondLabel->y() + secondLabel->height() <= second->y());
    assert(qAbs(secondLabel->geometry().center().x() - second->geometry().center().x()) <= 1);
    assert(second->width() == 23);
    auto *countEdit = view.findChild<QLineEdit *>("configInstalledCount");
    auto *countDecrease = view.findChild<QPushButton *>("configInstalledDecrease");
    auto *countIncrease = view.findChild<QPushButton *>("configInstalledIncrease");
    assert(countEdit && countDecrease && countIncrease);
    assert(countDecrease->geometry().right() < countEdit->geometry().left());
    assert(countEdit->geometry().right() < countIncrease->geometry().left());
    assert(countEdit->alignment().testFlag(Qt::AlignHCenter));
    const auto *firstCell = view.findChild<QWidget *>("maskDetectorCell1");
    assert(firstCell && firstCell->geometry().top() == secondLabel->parentWidget()->geometry().top());
    QRect previousCell = firstCell->geometry();
    for (int i = 2; i <= 8; ++i) {
        const auto *cell = view.findChild<QWidget *>(QStringLiteral("maskDetectorCell%1").arg(i));
        assert(cell && cell->geometry().top() == firstCell->geometry().top());
        assert(cell->geometry().left() > previousCell.right());
        previousCell = cell->geometry();
    }
    const auto labels = view.findChildren<QLabel *>();
    const auto hasText = [&](const QString &text) {
        return std::any_of(labels.cbegin(), labels.cend(), [&](QLabel *label) { return label->text() == text; });
    };
    assert(hasText(QStringLiteral("探测器数量")) && !hasText(QStringLiteral("安装探测器数量")));
    assert(!hasText(QStringLiteral("报警阈值与项目")) && !hasText(QStringLiteral("显示与探测器")));
    mask->setValue(128);
    assert(eighth->isChecked());
    installed->setValue(2);
    assert(!eighth->isEnabled() && second->isEnabled());
    second->click();
    assert(mask->value() == 130);
    bms->click();
    assert(view.findChild<QSpinBox *>("configField4")->value() == 1);
    bms->click();
    installed->setValue(8);
    mask->setValue(0);
    smoke->setValue(520);
    brightness->setValue(45);
    // Cancel write confirmation -> no FC16 sent.
    select(QMessageBox::Cancel);
    write->click();
    assert(handled);
    QTest::qWait(100);
    assert(fullWrites == 0);
    // Confirm write -> FC16 sent and read back.
    wholeAckDelay = 16000;
    select(QMessageBox::Yes);
    write->click();
    assert(QTest::qWaitFor([]{ return fullWrites == 1; }, 2500));
    assert(status->text().contains(QStringLiteral("等待设备确认")));
    assert(!read->isEnabled() && !write->isEnabled() && !restore->isEnabled());
    assert(QTest::qWaitFor([&]{ return read->isEnabled(); }, 21000));
    assert(fullWrites == 1 && full.detector_count == 8 && full.smoke == 520 && full.brightness == 45 &&
           strcmp(full.project_name, "WideTemp") == 0);
    wholeAckDelay = 0;
    assert(status->text().contains(QStringLiteral("整组配置已保存并读回确认")));
    select(QMessageBox::Cancel);
    restore->click();
    assert(handled);
    QTest::qWait(100);
    assert(fullWrites == 1);
    select(QMessageBox::Yes);
    restore->click();
    assert(done() && fullWrites == 2 && full.detector_count == 8 && full.smoke == 300 && full.brightness == 7 &&
           strcmp(full.project_name, "WideTemp") == 0);
    dropWholeAck = true;
    select(QMessageBox::Yes);
    write->click();
    assert(done() && fullWrites == 3 && !write->isEnabled() && !restore->isEnabled());
    assert(status->text().contains(QStringLiteral("写入结果未知")));
    assert(status->text().contains(QStringLiteral("请先读取设备")));
    dropWholeAck = false;
    read->click();
    assert(done() && fullWrites == 3 && write->isEnabled());
    mismatch = true;
    select(QMessageBox::Yes);
    write->click();
    assert(done() && fullWrites == 4 && !write->isEnabled());
    assert(!status->text().contains(QStringLiteral("已保存并读回确认")));
    mismatch = false;
    read->click();
    assert(done() && write->isEnabled());
    fullWriteResult = CONFIG_STORE_IO_ERROR;
    select(QMessageBox::Yes);
    write->click();
    assert(done() && fullWrites == 5 && !write->isEnabled());
    assert(status->text().contains(QStringLiteral("设备存储失败，写入未完成")));

    fullWriteResult=CONFIG_STORE_OK;
    read->click();
    assert(done() && write->isEnabled());
    fullReadResult = CONFIG_STORE_BUSY;
    select(QMessageBox::Yes);
    write->click();
    assert(done() && fullWrites == 6 && !write->isEnabled() && !restore->isEnabled());
    assert(status->text().contains(QStringLiteral("读回时设备忙")));
    assert(status->text().contains(QStringLiteral("勿直接重写")));
    assert(!saveDraft->isEnabled());

    // Draft overwrite confirmation: keeping draft preserves edits; accepting overwrites.
    fullReadResult = CONFIG_STORE_OK;
    full.smoke = 300;
    read->click();
    assert(done() && write->isEnabled() && saveDraft->isEnabled());
    smoke->setValue(410);
    full.smoke = 333;
    select(QMessageBox::Cancel); // 保留草稿
    read->click();
    assert(done() && handled && smoke->value() == 410);
    assert(status->text().contains(QStringLiteral("保留当前草稿")));
    {
        ModbusUptimeWidget reopened(nullptr, QHostAddress::LocalHost, server.serverPort());
        assert(reopened.findChild<QSpinBox *>("configField0")->value() == full.smoke);
    }
    select(QMessageBox::Yes); // 覆盖为设备值
    read->click();
    assert(done() && smoke->value() == 333);

    // P1-2: the network deadline/socket must be detached before the modal
    // overwrite confirmation, so a 3-second timeout or disconnect while the
    // modal is open cannot finish the transaction underneath it.
    full = config_store_default;
    assert(config_store_set_project_name(&full, "Site-B"));
    full.detector_count = 2;
    full.smoke = 350;
    read->click();
    assert(done() && write->isEnabled() && smoke->value() == 350);
    smoke->setValue(410);
    const int disconnectsBeforeModal = peerDisconnects;
    bool modalChecked = false;

    QElapsedTimer modalElapsed;
    QTimer modalHold;
    modalHold.setInterval(25);
    QObject::connect(&modalHold, &QTimer::timeout, &modalHold, [&] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!box)
            return;
        if (!modalChecked) {
            modalChecked = true;
            modalElapsed.start();
            auto *cancel = qobject_cast<QPushButton *>(box->button(QMessageBox::Cancel));
            assert(cancel != nullptr && cancel->text() == QStringLiteral("保留草稿"));
            assert(cancel->isDefault());
            assert(!status->text().contains(QStringLiteral("读取失败")));
        }
        assert(peerDisconnects == disconnectsBeforeModal);
        if (modalElapsed.elapsed() >= 3200) {
            modalHold.stop();
            box->button(QMessageBox::Cancel)->click();
        }
    });
    modalHold.start();
    read->click();
    assert(QTest::qWaitFor([&] {
        return modalChecked && modalElapsed.elapsed() >= 3200 && read->isEnabled();
    }, 6000));
    assert(modalChecked && modalElapsed.elapsed() >= 3200);
    assert(peerDisconnects == disconnectsBeforeModal);
    assert(done() && smoke->value() == 410 && write->isEnabled());
    assert(status->text().contains(QStringLiteral("保留当前草稿")));
    select(QMessageBox::Yes);
    read->click();
    assert(done() && smoke->value() == 350);

    // A target change inside the modal event loop invalidates the reply.
    smoke->setValue(409);
    auto *panel = view.findChild<DeviceConfigDraftWidget *>();
    assert(panel);
    respondToModal(10000, [panel](QMessageBox *box) {
        panel->setConnected(false);
        panel->setConnected(true);
        box->button(QMessageBox::Yes)->click();
        return true;
    });
    read->click();
    assert(done() && !write->isEnabled() && smoke->value() == 409);
    assert(status->text().contains(QStringLiteral("连接已变更")));
    select(QMessageBox::Yes);
    read->click();
    assert(done() && write->isEnabled() && smoke->value() == 350);
    auto *count = view.findChild<QSpinBox *>("configInstalledCount");
    auto *projEdit = view.findChild<QLineEdit *>("configProjectName");
    assert(count && count->value() == 2);
    assert(projEdit && projEdit->text() == QStringLiteral("Site-B"));
    count->setValue(4);
    projEdit->setText(QStringLiteral("Depot-1"));
    respondToModal(10000, [](QMessageBox *box) {
        assert(box->text() == QStringLiteral("请确认是否将当前设定值写入设备？"));
        box->button(QMessageBox::Yes)->click();
        return true;
    });
    bool targetChanged = false;
    const auto targetChange = QObject::connect(
        &view, &ModbusUptimeWidget::configurationFinished, &view, [&] {
            if (targetChanged)
                return;
            targetChanged = true;
            panel->setConnected(false);
            panel->setConnected(true);
        });
    write->click();
    assert(done() && targetChanged && !write->isEnabled());
    assert(full.detector_count == 4 && strcmp(full.project_name, "Depot-1") == 0);
    assert(status->text().contains(QStringLiteral("原目标已写入并读回确认")));
    QObject::disconnect(targetChange);
    read->click();
    assert(done() && write->isEnabled());
    assert(count->value() == 4 && full.detector_mask == 0);
    assert(strcmp(full.project_name, "Depot-1") == 0);
    count->setValue(2);
    respondToModal(10000, [](QMessageBox *box) {
        assert(box->text() == QStringLiteral("请确认是否将当前设定值写入设备？"));
        box->button(QMessageBox::Yes)->click();
        return true;
    });
    write->click();
    assert(done() && write->isEnabled() && full.detector_count == 2 && count->value() == 2);
    count->setValue(8);
    projEdit->setText(QStringLiteral("WideTemp"));
    select(QMessageBox::Yes);
    write->click();
    assert(done() && full.detector_count == 8 && count->value() == 8 &&
           strcmp(full.project_name, "WideTemp") == 0);

    // P2-7: a failed write hides the editor but must retain the dirty draft,
    // and a later conflicting read must still ask before overwriting it.
    full = config_store_default;
    full.smoke = 300;
    read->click();
    assert(done() && write->isEnabled());
    smoke->setValue(420);
    fullWriteResult = CONFIG_STORE_IO_ERROR;
    int beforeWrites = fullWrites;
    select(QMessageBox::Yes);
    write->click();
    assert(done() && fullWrites == beforeWrites + 1 && !write->isEnabled() && !restore->isEnabled());
    assert(!smoke->parentWidget()->isVisible());
    {
        // A failed write must not replace the last verified device response.
        ModbusUptimeWidget reopened(nullptr, QHostAddress::LocalHost, server.serverPort());
        assert(reopened.cachedDetectorCount() == 8);
        assert(reopened.findChild<QSpinBox *>("configField0")->value() == 300);
        assert(!reopened.findChild<QPushButton *>("configWriteDevice")->isEnabled());
        assert(!reopened.findChild<QPushButton *>("configRestoreDevice")->isEnabled());
        ModbusUptimeWidget other(nullptr, QHostAddress("127.0.0.2"), server.serverPort());
        assert(other.cachedDetectorCount() == 0);
        assert(!other.findChild<QPushButton *>("configSaveDraft")->isEnabled());
    }
    fullWriteResult = CONFIG_STORE_OK;
    full.smoke = 333;
    select(QMessageBox::Cancel);
    read->click();
    assert(done() && handled && smoke->value() == 420 && smoke->parentWidget()->isVisible());
    auto *smokeEdit = view.findChild<QLineEdit *>("configField0");
    assert(smokeEdit && smokeEdit->isVisible());
    assert(status->text().contains(QStringLiteral("保留当前草稿")));
    select(QMessageBox::Yes);
    read->click();
    assert(done() && smoke->value() == 333);

    // Detector count survives restore defaults while projectName resets to WideTemp.
    full = config_store_default;
    assert(config_store_set_project_name(&full, "Line-9"));
    full.detector_count = 2;
    full.smoke = 300;
    read->click();
    assert(done() && write->isEnabled());
    smoke->setValue(310);
    QString writePrompt;
    respondToModal(10000, [&](QMessageBox *box) {
        writePrompt = box->text();
        auto *confirmButton = box->button(QMessageBox::Yes);
        assert(confirmButton != nullptr && confirmButton->text() == QStringLiteral("确认写入"));
        assert(qobject_cast<QPushButton *>(box->button(QMessageBox::Cancel))->isDefault());
        confirmButton->click();
        return true;
    });
    beforeWrites = fullWrites;
    write->click();
    assert(QTest::qWaitFor([&] { return read->isEnabled(); }, 2500));
    assert(fullWrites == beforeWrites + 1);
    assert(strcmp(full.project_name, "Line-9") == 0 && full.detector_count == 2 && full.smoke == 310);
    assert(writePrompt == QStringLiteral("请确认是否将当前设定值写入设备？"));

    QString restorePrompt;
    respondToModal(10000, [&](QMessageBox *box) {
        restorePrompt = box->text();
        auto *cancel = qobject_cast<QPushButton *>(box->button(QMessageBox::Cancel));
        if (!cancel)
            return false;
        assert(cancel->isDefault());
        cancel->click();
        return true;
    });
    beforeWrites = fullWrites;
    restore->click();
    assert(fullWrites == beforeWrites && strcmp(full.project_name, "Line-9") == 0 && full.detector_count == 2);
    assert(restorePrompt == QStringLiteral("请确认是否将当前设备参数恢复为默认值？"));

    respondToModal(10000, [](QMessageBox *box) {
        auto *button = box->button(QMessageBox::Yes);
        if (!button)
            return false;
        button->click();
        return true;
    });
    restore->click();
    assert(QTest::qWaitFor([&] { return read->isEnabled(); }, 2500));
    assert(fullWrites == beforeWrites + 1);
    assert(strcmp(full.project_name, "WideTemp") == 0 && full.detector_count == 2 && full.smoke == 300);

    // Imported drafts only change the six editable parameters.
    QTemporaryDir draftDir;
    assert(draftDir.isValid());
    struct ScopedCwd {
        QString previous = QDir::currentPath();
        explicit ScopedCwd(const QString &path) { assert(QDir::setCurrent(path)); }
        ~ScopedCwd() { QDir::setCurrent(previous); }
    };
    const QString draftPath = draftDir.filePath("loaded.wdcfg.json");
    DeviceConfigDraft::FullConfig loadedDraft = DeviceConfigDraft::Defaults;
    loadedDraft[DeviceConfigDraft::Smoke] = 444;
    loadedDraft[DeviceConfigDraft::TempWarn] = 90;
    loadedDraft[DeviceConfigDraft::TempAlarm] = 130;
    loadedDraft[DeviceConfigDraft::DetectorCount] = 3;
    loadedDraft[DeviceConfigDraft::Brightness] = 12;
    assert(DeviceConfigDraft::setProjectName(loadedDraft, QStringLiteral("LoadedProj")));
    QString draftError;
    assert(DeviceConfigDraft::saveFull(draftPath, loadedDraft, draftError));
    auto *loadDraftButton = view.findChild<QPushButton *>("configLoadDraft");
    assert(loadDraftButton && loadDraftButton->isEnabled());
    const auto loadedPath = draftDir.filePath(QStringLiteral("loaded.wdcfg.json"));
    bool pickedDraft = false;
    bool reloaded = false;
    bool savedPicked = false;
    {
        // Keep non-native QFileDialog pointed at the tiny temp directory rather
        // than indexing the full build tree, and restore CWD before cleanup.
        ScopedCwd draftCwd(draftDir.path());
        QTimer picker;
        picker.setInterval(20);
        bool pickerPrepared = false;
        QObject::connect(&picker, &QTimer::timeout, &view, [&] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            pickedDraft = true;
            if (!pickerPrepared) {
                pickerPrepared = true;
                dialog->setDirectory(draftDir.path());
                setFileDialogName(dialog, loadedPath);
                return;
            }
            if (dialog->selectedFiles().isEmpty()) {
                setFileDialogName(dialog, loadedPath);
                return;
            }
            static_cast<QDialog *>(dialog)->accept();
        });
        picker.start();
        loadDraftButton->click();
        picker.stop();
        // Finish work posted by the non-native file dialog before opening the
        // write confirmation dialog, matching the cleanup below.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents(QEventLoop::AllEvents);
        assert(pickedDraft);
        assert(warning == 80 && alarm == 120); // A draft cannot change CAN presets.
        assert(smoke->value() == 444 && brightness->value() == 12);
        assert(write->isEnabled() && saveDraft->isEnabled());
        smoke->setValue(445);
        QString hiddenPrompt;
        respondToModal(10000, [&](QMessageBox *box) {
            hiddenPrompt = box->text();
            auto *button = box->button(QMessageBox::Yes);
            if (!button)
                return false;
            button->click();
            return true;
        });
        beforeWrites = fullWrites;
        write->click();
        assert(QTest::qWaitFor([&] { return read->isEnabled(); }, 2500));
        assert(fullWrites == beforeWrites + 1);
        assert(!hiddenPrompt.contains(QStringLiteral("业务以太网位置")));
        assert(!hiddenPrompt.contains(QStringLiteral("电池柜编号")));
        assert(hiddenPrompt == QStringLiteral("请确认是否将当前设定值写入设备？"));
        assert(warning == 90 && alarm == 130); // Verified write readback.
        assert(full.detector_count == 3 && full.smoke == 445 && full.brightness == 12 &&
               strcmp(full.project_name, "LoadedProj") == 0);

        // Saving a draft clears the dirty state, so a
        // later changed device read replaces fields without an overwrite prompt.
        auto *saveDraftButton = view.findChild<QPushButton *>("configSaveDraft");
        assert(saveDraftButton && saveDraftButton->isEnabled());
        const auto savedPath = draftDir.filePath("saved.wdcfg.json");
        QTimer savePicker;
        savePicker.setInterval(20);
        bool savePrepared = false;
        QObject::connect(&savePicker, &QTimer::timeout, &view, [&] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            savedPicked = true;
            if (!savePrepared) {
                savePrepared = true;
                dialog->setDirectory(draftDir.path());
                setFileDialogName(dialog, savedPath);
                return;
            }
            if (dialog->selectedFiles().isEmpty()) {
                setFileDialogName(dialog, savedPath);
                return;
            }
            static_cast<QDialog *>(dialog)->accept();
        });
        const auto loadDraftAgain = view.findChild<QPushButton *>("configLoadDraft");
        assert(loadDraftAgain);
        QTimer reloadPicker;
        reloadPicker.setInterval(20);
        bool reloadPrepared = false;
        QObject::connect(&reloadPicker, &QTimer::timeout, &view, [&] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            reloaded = true;
            if (!reloadPrepared) {
                reloadPrepared = true;
                dialog->setDirectory(draftDir.path());
                setFileDialogName(dialog, loadedPath);
                return;
            }
            if (dialog->selectedFiles().isEmpty()) {
                setFileDialogName(dialog, loadedPath);
                return;
            }
            static_cast<QDialog *>(dialog)->accept();
        });
        reloadPicker.start();
        loadDraftAgain->click();
        reloadPicker.stop();
        assert(reloaded && smoke->value() == 444 && brightness->value() == 12);
        savePicker.start();
        saveDraftButton->click();
        savePicker.stop();
        assert(savedPicked);
        DeviceConfigDraft::FullConfig savedValues{};
        assert(DeviceConfigDraft::loadFull(savedPath, savedValues, draftError));
        assert(savedValues[DeviceConfigDraft::Smoke] == 444 &&
               savedValues[DeviceConfigDraft::DetectorCount] == 3 &&
               savedValues[DeviceConfigDraft::Brightness] == 12 &&
               DeviceConfigDraft::projectName(savedValues) == QStringLiteral("LoadedProj"));
    }
    bool savedMessage = false;
    for (auto *label : view.findChildren<QLabel *>())
        savedMessage |= label->text().contains(QStringLiteral("配置已导出"));
    assert(savedMessage);
    full.smoke = 333;
    bool unexpectedModal = false;
    QTimer modalGuard;
    modalGuard.setInterval(10);
    QObject::connect(&modalGuard, &QTimer::timeout, &view, [&] {
        if (QApplication::activeModalWidget() != nullptr)
            unexpectedModal = true;
    });
    // Finish work posted by the previous file dialog before timing a new
    // configuration request. On Windows/offscreen the pending cleanup can
    // take several seconds; keep that phase distinct and bounded, without
    // relaxing the actual read deadline or hiding a busy/modal state.
    QElapsedTimer dialogCleanupClock;
    dialogCleanupClock.start();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    assert(dialogCleanupClock.elapsed() <= 10000 && !QApplication::activeModalWidget());
    assert(QTest::qWaitFor([&] { return read->isEnabled(); }, 2500));
    modalGuard.start();
    QElapsedTimer probeClock;
    probeClock.start();
    read->click();
    // Drive a real Qt event loop here after the modal file picker. The
    // offscreen Windows qWaitFor path can stall socket/timer dispatch.
    // Preserve the original 2500 ms bound and all result assertions.
    QEventLoop probeLoop;
    QTimer probeDeadline;
    probeDeadline.setSingleShot(true);
    probeDeadline.setTimerType(Qt::PreciseTimer);
    bool probeExpired = false;
    QObject::connect(&probeDeadline, &QTimer::timeout, &probeLoop, [&] { probeExpired = true; probeLoop.quit(); });
    QObject::connect(&modalGuard, &QTimer::timeout, &probeLoop, [&] { if (read->isEnabled()) probeLoop.quit(); });
    if (!read->isEnabled()) {
        probeDeadline.start(2500);
        probeLoop.exec();
        probeDeadline.stop();
    }
    assert(!probeExpired && read->isEnabled() && probeClock.elapsed() <= 2500 && smoke->value() == 333);
    modalGuard.stop();
    assert(!unexpectedModal);
    assert(status->text().contains(QStringLiteral("已读取当前整组配置")));

    holdReadReply = true;
    const int beforeRead = requests;
    QElapsedTimer readWait;
    readWait.start();
    read->click();
    assert(QTest::qWaitFor([&] { return read->isEnabled(); }, 6500));
    assert(requests == beforeRead + 1 && readWait.elapsed() >= 2700);
    assert(status->text().contains(QStringLiteral("读取失败")));
    assert(!write->isEnabled() && !restore->isEnabled());
    assert(warning == 80 && alarm == 120);
    holdReadReply = false;
    read->click();
    assert(done() && write->isEnabled() && smoke->value() == 333);
    assert(warning == full.warn && alarm == full.alarm);

    wholeAckDelay = 70000;
    const int writesBeforeTimeout = fullWrites;
    smoke->setValue(444);
    select(QMessageBox::Yes);
    write->click();
    assert(QTest::qWaitFor([&] { return fullWrites == writesBeforeTimeout + 1; }, 2500));
    assert(full.smoke == 444 && !read->isEnabled());
    QElapsedTimer writeWait;
    writeWait.start();
    assert(QTest::qWaitFor([&] { return read->isEnabled(); }, 66000));
    assert(writeWait.elapsed() >= 56000);
    assert(!write->isEnabled() && !restore->isEnabled());
    assert(status->text().contains(QStringLiteral("写入结果未知")));
    assert(status->text().contains(QStringLiteral("请先读取设备")));
    read->click();
    assert(done() && write->isEnabled() && smoke->value() == 444);
    assert(fullWrites == writesBeforeTimeout + 1);
}
